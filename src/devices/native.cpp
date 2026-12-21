#include "devices/orbit.h"
// Native Ableton devices and the device factory.
// Rebuilt so far: Utility (StereoGain), EQ Eight, Simpler (Classic mode). Others pass audio
// through (instruments: silent) and say so, until each is rebuilt and proven against Live
// renders.
#include <cmath>
#include <map>

#include "devices/devices.h"
#include "plugins/plugin.h"

namespace tgp {

ProcessorPtr makeRack(Device& d, double sr, int maxBlock, std::string& log);

std::string nativeDeviceName(const std::string& cls) { return deviceClassName(cls); }

std::string deviceClassNameImpl(const std::string& cls) {
  static const std::map<std::string, std::string> names = {
      {"Eq8", "EQ Eight"}, {"StereoGain", "Utility"}, {"Compressor2", "Compressor"}, {"GlueCompressor", "Glue Compressor"},
      {"Reverb", "Reverb"}, {"Delay", "Delay"}, {"Echo", "Echo"}, {"Saturator", "Saturator"}, {"DrumBuss", "Drum Buss"},
      {"AutoFilter", "Auto Filter"}, {"AutoPan", "Auto Pan"}, {"ChannelEq", "Channel EQ"}, {"Limiter", "Limiter"},
      {"MultibandDynamics", "Multiband Dynamics"}, {"Gate", "Gate"}, {"SpectrumAnalyzer", "Spectrum"}, {"Tuner", "Tuner"},
      {"OriginalSimpler", "Simpler"}, {"MultiSampler", "Sampler"}, {"UltraAnalog", "Analog"}, {"Operator", "Operator"},
      {"InstrumentVector", "Wavetable"}, {"LoungeLizard", "Electric"}, {"StringStudio", "Tension"}, {"Collision", "Collision"},
      {"InstrumentImpulse", "Impulse"}, {"FilterEQ3", "EQ Three"}, {"Tube", "Dynamic Tube"}, {"Vinyl", "Vinyl Distortion"},
      {"Redux2", "Redux"}, {"Chorus2", "Chorus-Ensemble"}, {"PhaserNew", "Phaser-Flanger"}, {"Hybrid", "Hybrid Reverb"},
      {"Spectral", "Spectral Time"}, {"Transmute", "Spectral Resonator"}, {"Pedal", "Pedal"}, {"Overdrive", "Overdrive"},
      {"Amp", "Amp"}, {"Cabinet", "Cabinet"}, {"Corpus", "Corpus"}, {"Erosion", "Erosion"}, {"FrequencyShifter", "Shifter"},
      {"GrainDelay", "Grain Delay"}, {"FilterDelay", "Filter Delay"}, {"BeatRepeat", "Beat Repeat"}, {"Looper", "Looper"},
      {"Resonator", "Resonators"}, {"Vocoder", "Vocoder"}, {"CrossDelay", "Simple Delay"}, {"PingPongDelay", "Ping Pong Delay"}};
  auto it = names.find(cls);
  return it != names.end() ? it->second : cls;
}

namespace {
const Param* findParam(const Device& d, const std::string& path) {
  for (auto& p : d.params) if (p->path == path) return p.get();
  return nullptr;
}

// Utility: gain, width, mute, phase invert L/R, channel mode, panning (balance), mono,
// bass mono. Live 10+ stores the gain as linear amplitude (range 0..56.23 = -inf..+35 dB,
// default 1); a range below zero is read as dB. The exact balance law is unverified.
class Utility : public Processor {
 public:
  explicit Utility(Device& d) {
    gain_ = findParam(d, "Gain");
    width_ = findParam(d, "StereoWidth");
    mute_ = findParam(d, "Mute");
    invL_ = findParam(d, "PhaseInvertL");
    invR_ = findParam(d, "PhaseInvertR");
    bal_ = findParam(d, "Balance");
    mono_ = findParam(d, "Mono");
  }
  void process(const TransportInfo&, float* L, float* R, int n, const MidiEvent*, int) override {
    float g = !gain_ ? 1.f : gain_->min < 0 ? std::pow(10.f, gain_->live.load() / 20.f) : std::max(0.f, gain_->live.load());
    if (mute_ && mute_->live > 0.5f) g = 0;
    float w = width_ ? width_->live.load() : 1.f;
    if (mono_ && mono_->live > 0.5f) w = 0;
    float b = bal_ ? bal_->live.load() : 0.f;
    float gl = g * (b > 0 ? 1 - b : 1) * (invL_ && invL_->live > 0.5f ? -1 : 1);
    float gr = g * (b < 0 ? 1 + b : 1) * (invR_ && invR_->live > 0.5f ? -1 : 1);
    for (int i = 0; i < n; ++i) {
      float m = 0.5f * (L[i] + R[i]), s = 0.5f * (L[i] - R[i]) * w;
      L[i] = (m + s) * gl;
      R[i] = (m - s) * gr;
    }
  }

 private:
  const Param *gain_, *width_, *mute_, *invL_, *invR_, *bal_, *mono_;
};
}  // namespace

ProcessorPtr makeEq8(Device& d);
ProcessorPtr makeSimpler(Device& d, std::string& why);

ProcessorPtr makeNativeProcessor(Device& d) {
  if (d.className == "EasyPantsOrbit") return makeOrbit(d);
  if (d.className == "StereoGain") return std::make_unique<Utility>(d);
  if (d.className == "Eq8") return makeEq8(d);
  if (d.className == "OriginalSimpler") {
    std::string why;
    return makeSimpler(d, why);
  }
  return nullptr;
}

static ReusePool* gReuse = nullptr;
void setReusePool(ReusePool* pool) { gReuse = pool; }

ProcessorPtr makeDeviceProcessorReuse(Device& d, double sr, int maxBlock, std::string& log) {
  if (gReuse) {
    for (auto& [dev, proc] : *gReuse)
      if (dev == &d && proc && d.kind != DeviceKind::Rack) {   // racks are rebuilt; their children reused
        ProcessorPtr p = std::move(proc);
        dev = nullptr;
        return p;
      }
  }
  return makeDeviceProcessor(d, sr, maxBlock, log);
}

ProcessorPtr makeDeviceProcessor(Device& d, double sr, int maxBlock, std::string& log) {
  ProcessorPtr p;
  switch (d.kind) {
    case DeviceKind::Rack:
      p = makeRack(d, sr, maxBlock, log);
      break;
    case DeviceKind::AU:
    case DeviceKind::VST3:
    case DeviceKind::VST2:
    case DeviceKind::CLAP: {
      auto& host = PluginHost::get();
      bool substituted = false;
      const PluginInfo* info = host.find(d.plugin, &substituted);
      if (!info) {
        log = "Plug-in unavailable. Check installation or scan it in Plugin Manager, then reopen this project (" + d.plugin.key() + ")";
        break;
      }
      std::string err;
      PluginPtr inst = host.create(*info, err);
      if (!inst) {
        log = isUadDsp(*info) ? err : info->format + " " + info->name + " failed to load: " + err;
        break;
      }
      bool sameFormat = (info->format == "AU" && d.plugin.format == DeviceKind::AU) ||
                        (info->format == "VST3" && d.plugin.format == DeviceKind::VST3) ||
                        (info->format == "CLAP" && d.plugin.format == DeviceKind::CLAP);
      if (d.state.empty() && d.state2.empty()) {
        // a device added in Easypants: plugin defaults
      } else if (sameFormat) {
        std::string serr;
        if (!inst->setState(d.state, d.state2, serr)) log = "saved state not restored: " + serr;
      }
      if (substituted) {
        // a preview may stand in another plugin of the same name; delivery never does
        log = "SUBSTITUTED: the Set's " + d.plugin.key() + " is not installed; playing " + info->key() +
              (sameFormat ? (log.empty() ? " with the saved state" : " (" + log + ")")
                          : ", defaults (state not portable between formats)") +
              " - a diagnostic preview, not verified" + (log.empty() || sameFormat ? "" : "; " + log);
      }
      if (inst->outOfProcess()) log += (log.empty() ? "" : "; ") + std::string("running out of process (Rosetta)");
      p = std::make_unique<PluginProcessor>(std::move(inst), d);
      break;
    }
    case DeviceKind::MaxForLive:
      log = "Max for Live device: not supported (passes audio through)";
      break;
    case DeviceKind::Native:
      p = makeNativeProcessor(d);
      if (!p) log = "Ableton " + nativeDeviceName(d.className) + ": not rebuilt yet (" +
                    (d.isInstrument ? "silent" : "audio passes through") + ")";
      break;
    default:
      log = "unknown device " + d.className;
  }
  if (!p) {
    if (d.isInstrument) p = std::make_unique<SilentInstrument>(log);
    else p = std::make_unique<PassThrough>(log);
  }
  p->model = &d;
  p->prepare(sr, maxBlock);
  return p;
}

}  // namespace tgp
