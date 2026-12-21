// Dynamic EQ Pro: the VST3 face of the shared core in src/dsp/dynamic_eq_core.h.
// Thin wrapper: host buses, sample-accurate parameter changes, state and tail reporting. All sound comes
// from the core; the parameter schema lives in params.h. Class IDs, parameter IDs and the state format are
// unchanged from 0.0.1, so Sets saved with that build open with this one.
#include "params.h"
#include "Editor.h"
#include "../faces/vst3/meter_controller.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ustring.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <mutex>

using namespace Steinberg;
using namespace Steinberg::Vst;
namespace dq = easypants::dynamic_eq;
using Core = dq::Core;
using Values = std::array<double, dq::kParams>;

#ifndef DYNAMIC_EQ_PRO_VERSION
#define DYNAMIC_EQ_PRO_VERSION "0.0.4"
#endif

static const FUID kProcessorID(0xA1E5D0B4, 0x9C104A48, 0x8B16C7E2, 0x3F0A9021);
static const FUID kControllerID(0xE4832D10, 0xC7824B71, 0xA90E36F2, 0x59D0B418);

static bool readState(IBStream* stream, Values& v) {
  IBStreamer r(stream, kLittleEndian);
  int32 version = 0;
  if (!r.readInt32(version) || version != dq::kStateVersion) return false;
  for (auto& x : v)
    if (!r.readDouble(x) || !std::isfinite(x) || x < 0 || x > 1) return false;
  return true;
}

class Effect : public AudioEffect {
  // Only the processing thread touches values_ while the effect is active.
  // State queries and tail estimates share a completed block's snapshot.
  Values values_ = dq::defaults();
  Values published_ = dq::defaults();
  bool changed_ = false;
  Core core_;
  easypants::faces::vst3::MeterSender meter_{this};
  // setState arrives on the UI thread; the audio thread adopts it at the start of its next block.
  std::mutex pendingLock_;
  Values pending_{};
  std::atomic<bool> hasPending_{false};

  void configure() {
    for (int b = 0; b < Core::kMaxBands; ++b) core_.setBand(b, dq::decode(values_, b));
  }
  void adoptPending(bool wait) {
    if (!hasPending_.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> lock(pendingLock_, std::defer_lock);
    if (wait) lock.lock();
    else if (!lock.try_lock()) return;   // never block the audio thread; take it next block
    published_ = values_ = pending_;
    changed_ = false;
    hasPending_.store(false, std::memory_order_release);
    configure();
  }
  bool keyActive() {
    if (audioInputs.size() < 2) return false;
    auto* bus = FCast<AudioBus>(audioInputs[1].get());
    return bus && bus->isActive();
  }

 public:
  Effect() { setControllerClass(kControllerID); }
  tresult PLUGIN_API connect(IConnectionPoint* peer) override {
    auto status=AudioEffect::connect(peer);
    if(status==kResultOk) meter_.onConnect(peer,getHostContext());
    return status;
  }
  tresult PLUGIN_API disconnect(IConnectionPoint* peer) override {
    meter_.onDisconnect(peer);
    return AudioEffect::disconnect(peer);
  }
  static FUnknown* create(void*) { return static_cast<IAudioProcessor*>(new Effect); }

  tresult PLUGIN_API initialize(FUnknown* c) override {
    auto r = AudioEffect::initialize(c);
    if (r != kResultOk) return r;
    addAudioInput(STR16("Input"), SpeakerArr::kStereo);
    addAudioInput(STR16("Sidechain"), SpeakerArr::kStereo, kAux, 0);
    addAudioOutput(STR16("Output"), SpeakerArr::kStereo);
    return kResultOk;
  }
  // Main input and output are stereo; the sidechain may be stereo or mono.
  tresult PLUGIN_API setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                        int32 numOuts) override {
    if (numIns < 1 || numIns > 2 || numOuts != 1) return kResultFalse;
    if (inputs[0] != SpeakerArr::kStereo || outputs[0] != SpeakerArr::kStereo) return kResultFalse;
    if (numIns == 2 && inputs[1] != SpeakerArr::kStereo && inputs[1] != SpeakerArr::kMono) return kResultFalse;
    return AudioEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
  }
  tresult PLUGIN_API setupProcessing(ProcessSetup& s) override {
    adoptPending(true);
    core_.prepare(s.sampleRate);
    configure();
    return AudioEffect::setupProcessing(s);
  }
  tresult PLUGIN_API setActive(TBool active) override {
    if (active) {
      adoptPending(true);
      core_.prepare(processSetup.sampleRate);
      configure();
      meter_.onActivate(processSetup);
    } else meter_.onDeactivate();
    return AudioEffect::setActive(active);
  }
  tresult PLUGIN_API setState(IBStream* s) override {
    Values v{};
    if (!readState(s, v)) return kResultFalse;
    std::lock_guard<std::mutex> lock(pendingLock_);
    pending_ = v;
    hasPending_.store(true, std::memory_order_release);
    return kResultOk;
  }
  tresult PLUGIN_API getState(IBStream* s) override {
    Values v;
    {
      std::lock_guard<std::mutex> lock(pendingLock_);
      v = hasPending_.load(std::memory_order_acquire) ? pending_ : published_;
    }
    IBStreamer w(s, kLittleEndian);
    if (!w.writeInt32(dq::kStateVersion)) return kResultFalse;
    for (double x : v)
      if (!w.writeDouble(x)) return kResultFalse;
    return kResultOk;
  }
  // The enabled bands' ring-out (120 dB) at their current settings; 0 when every band is off.
  uint32 PLUGIN_API getTailSamples() override {
    Values v;
    {
      std::lock_guard<std::mutex> lock(pendingLock_);
      v = hasPending_.load(std::memory_order_acquire) ? pending_ : published_;
    }
    Core probe;
    probe.prepare(processSetup.sampleRate > 0 ? processSetup.sampleRate : 48000);
    for (int b = 0; b < Core::kMaxBands; ++b) probe.setBand(b, dq::decode(v, b));
    const int64_t tail = probe.tailSamples();
    return tail > 0 ? uint32(std::min<int64_t>(tail, std::numeric_limits<uint32>::max() - 1)) : kNoTail;
  }
  tresult PLUGIN_API canProcessSampleSize(int32 size) override {
    return size == kSample32 || size == kSample64 ? kResultTrue : kResultFalse;
  }

  template <class T>
  void render(ProcessData& d) {
    adoptPending(false);
    IParamValueQueue* queues[dq::kParams]{};
    int32 nextIndex[dq::kParams]{}, offsets[dq::kParams]{};
    ParamValue nextValue[dq::kParams]{};
    if (d.inputParameterChanges)
      for (int32 j = 0; j < d.inputParameterChanges->getParameterCount(); ++j) {
        auto* q = d.inputParameterChanges->getParameterData(j);
        if (q && q->getParameterId() < uint32(dq::kParams) && q->getPointCount()) {
          const int id = int(q->getParameterId());
          queues[id] = q;
          q->getPoint(0, offsets[id], nextValue[id]);
        }
      }
    // Apply every point due at or before sample s.
    auto applyUpTo = [&](int32 s) {
      for (int id = 0; id < dq::kParams; ++id)
        while (queues[id] && offsets[id] <= s) {
          values_[id] = dq::clamp01(nextValue[id]);
          changed_ = true;
          core_.setBand(id / dq::kPerBand, dq::decode(values_, id / dq::kPerBand));
          if (++nextIndex[id] < queues[id]->getPointCount()) queues[id]->getPoint(nextIndex[id], offsets[id], nextValue[id]);
          else queues[id] = nullptr;
        }
    };

    auto buffers = [&](AudioBusBuffers& b) -> T** {
      return static_cast<T**>(sizeof(T) == 4 ? (void*)b.channelBuffers32 : (void*)b.channelBuffers64);
    };
    T** in = d.numInputs > 0 && d.inputs[0].numChannels > 0 ? buffers(d.inputs[0]) : nullptr;
    T** out = d.numOutputs > 0 && d.outputs[0].numChannels > 0 ? buffers(d.outputs[0]) : nullptr;
    const int inChannels = in ? int(d.inputs[0].numChannels) : 0, outChannels = out ? int(d.outputs[0].numChannels) : 0;
    T** key = d.numInputs > 1 && d.inputs[1].numChannels > 0 && keyActive() ? buffers(d.inputs[1]) : nullptr;
    const int keyChannels = key ? int(d.inputs[1].numChannels) : 0;
    if (key && !key[0]) key = nullptr;

    // Process in runs between parameter points; the core's per-sample result does not depend on run length.
    constexpr int kChunk = 256;
    float bufL[kChunk], bufR[kChunk], keyL[kChunk], keyR[kChunk];
    float readings[dq::MeterCount]{};
    int32 s = 0;
    while (s < d.numSamples) {
      applyUpTo(s);
      int32 next = d.numSamples;
      for (int id = 0; id < dq::kParams; ++id)
        if (queues[id]) next = std::min(next, offsets[id]);
      const int len = int(std::min<int32>(std::max<int32>(next - s, 1), kChunk));
      for (int i = 0; i < len; ++i) {
        const T l = inChannels > 0 && in[0] ? in[0][s + i] : T(0);
        const T r = inChannels > 1 && in[1] ? in[1][s + i] : l;
        bufL[i] = float(l);
        bufR[i] = float(r);
        if (key) {
          keyL[i] = float(key[0][s + i]);
          keyR[i] = float(keyChannels > 1 && key[1] ? key[1][s + i] : key[0][s + i]);
        }
      }
      core_.process(bufL, bufR, len, key ? keyL : nullptr, key ? keyR : nullptr);
      for(int i=0;i<Core::kMaxBands;++i)
        readings[i]=std::max(readings[i],float(std::abs(core_.meter(i).changeDb)));
      for (int i = 0; i < len; ++i) {
        readings[dq::PeakLeft]=std::max(readings[dq::PeakLeft],std::abs(bufL[i]));
        readings[dq::PeakRight]=std::max(readings[dq::PeakRight],std::abs(bufR[i]));
        if (outChannels > 0 && out[0]) out[0][s + i] = T(bufL[i]);
        if (outChannels > 1 && out[1]) out[1][s + i] = T(bufR[i]);
      }
      s += len;
    }
    // Points at or beyond the block end (and every point of a zero-length flush block) still take effect.
    applyUpTo(std::numeric_limits<int32>::max());
    if(d.numSamples>0) {
      for(int ch:{dq::PeakLeft,dq::PeakRight}) readings[ch]=20.f*std::log10(std::max(1.e-7f,readings[ch]));
      readings[dq::Rate]=float(processSetup.sampleRate);
      readings[dq::Sidechain]=key?1.f:0.f;
      meter_.publish(readings,dq::MeterCount,d.numSamples);
    }
    if (changed_) {
      // A concurrent host query can finish with the previous complete block.
      // Never wait in process(). Retry even on a block without automation.
      std::unique_lock<std::mutex> lock(pendingLock_, std::try_to_lock);
      if (lock) { published_ = values_; changed_ = false; }
    }
  }

  tresult PLUGIN_API process(ProcessData& d) override {
    if (d.symbolicSampleSize == kSample32) render<float>(d);
    else if (d.symbolicSampleSize == kSample64) render<double>(d);
    else return kResultFalse;
    if (d.numOutputs) d.outputs[0].silenceFlags = 0;
    return kResultOk;
  }
};

class PhysicalParameter : public Parameter {
  int slot_;
  static const char16* unit(int slot) {
    if (slot == dq::Frequency || slot == dq::KeyLow || slot == dq::KeyHigh) return STR16("Hz");
    if (slot == dq::StaticGain || slot == dq::DynamicRange || slot == dq::Threshold) return STR16("dB");
    if (slot == dq::Attack || slot == dq::Release) return STR16("ms");
    return nullptr;
  }

 public:
  PhysicalParameter(const char16* name, int id, int slot, double def)
      : Parameter(name, id, unit(slot), def, 0, ParameterInfo::kCanAutomate), slot_(slot) {}
  ParamValue toPlain(ParamValue v) const override { return dq::toPlain(slot_, v); }
  ParamValue toNormalized(ParamValue v) const override { return dq::toNormalized(slot_, v); }
  void toString(ParamValue v, String128 text) const override {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.3f", toPlain(v));
    UString(text, 128).fromAscii(buf);
  }
  bool fromString(const TChar* text, ParamValue& v) const override {
    char buf[64];
    int i = 0;
    while (text[i] && i < 63) { buf[i] = char(text[i]); ++i; }
    buf[i] = 0;
    char* end = nullptr;
    double plain = std::strtod(buf, &end);
    if (end == buf || !std::isfinite(plain)) return false;
    v = toNormalized(plain);
    return true;
  }
};

class Controller : public easypants::faces::vst3::MeterController<> {
  void addList(const char16* name, int id, std::initializer_list<const char16*> items, int def) {
    auto* p = new StringListParameter(name, id, nullptr, ParameterInfo::kCanAutomate | ParameterInfo::kIsList);
    for (auto* item : items) p->appendString(item);
    p->setNormalized(p->toNormalized(def));
    parameters.addParameter(p);
  }

 public:
  static FUnknown* create(void*) { return static_cast<IEditController*>(new Controller); }
  IPlugView* PLUGIN_API createView(FIDString name) override {
    return dq::createEditor(this,name,&meters_);
  }
  tresult PLUGIN_API initialize(FUnknown* c) override {
    auto r = EditController::initialize(c);
    if (r != kResultOk) return r;
    const Values def = dq::defaults();
    for (int b = 0; b < Core::kMaxBands; ++b) {
      const int o = b * dq::kPerBand;
      for (int slot = 0; slot < dq::kPerBand; ++slot) {
        char ascii[64];
        std::snprintf(ascii, sizeof ascii, "Band %d %s", b + 1, dq::slotName(slot));   // stable host-visible names
        char16 label[64];
        int p = 0;
        for (; ascii[p] && p < 63; ++p) label[p] = char16(ascii[p]);
        label[p] = 0;
        switch (slot) {
          case dq::Enabled: addList(label, o + slot, {STR16("Off"), STR16("On")}, 0); break;
          case dq::Shape:
            addList(label, o + slot, {STR16("Bell"), STR16("Low Shelf"), STR16("High Shelf"), STR16("Low Cut"), STR16("High Cut"), STR16("Notch")}, 0);
            break;
          case dq::Detector: addList(label, o + slot, {STR16("Own Band"), STR16("Free"), STR16("External")}, 0); break;
          case dq::Placement:
            addList(label, o + slot, {STR16("Stereo"), STR16("Left"), STR16("Right"), STR16("Mid"), STR16("Side")}, 0);
            break;
          default: parameters.addParameter(new PhysicalParameter(label, o + slot, slot, def[o + slot])); break;
        }
      }
    }
    return kResultOk;
  }
  tresult PLUGIN_API setComponentState(IBStream* s) override {
    Values v = dq::defaults();
    if (!readState(s, v)) return kResultFalse;
    for (int i = 0; i < dq::kParams; ++i) setParamNormalized(i, v[i]);
    return kResultOk;
  }
};

BEGIN_FACTORY_DEF("Easypants", "", "")
DEF_CLASS2(INLINE_UID_FROM_FUID(kProcessorID), PClassInfo::kManyInstances, kVstAudioEffectClass, "Dynamic EQ Pro",
           Vst::kDistributable, "Fx|EQ", DYNAMIC_EQ_PRO_VERSION, kVstVersionString, Effect::create)
DEF_CLASS2(INLINE_UID_FROM_FUID(kControllerID), PClassInfo::kManyInstances, kVstComponentControllerClass,
           "Dynamic EQ Pro Controller", 0, "", DYNAMIC_EQ_PRO_VERSION, kVstVersionString, Controller::create)
END_FACTORY
