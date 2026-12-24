// VST3 hosting with Steinberg's SDK hosting helpers (MIT since VST 3.8).
// State restore uses the two streams Live stores (ProcessorState, ControllerState).
#import <Cocoa/Cocoa.h>

#include <atomic>
#include <deque>
#include <cstring>
#include <map>
#include <algorithm>
#include <cmath>

#include "plugins/plugin.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/eventlist.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

static bool validView(const ViewRect& r) {
  return r.getWidth()>0 && r.getHeight()>0 && r.getWidth()<=16384 && r.getHeight()<=16384;
}
@interface EPVSTWindowDelegate : NSObject<NSWindowDelegate>
@property(nonatomic,assign) IPlugView* pluginView;
@property(nonatomic,assign) BOOL resizing;
@property(nonatomic,assign) BOOL closed;
@end
@implementation EPVSTWindowDelegate
- (NSSize)windowWillResize:(NSWindow*)window toSize:(NSSize)size {
  if(!_pluginView || _resizing) return size;
  auto content=[window contentRectForFrameRect:NSMakeRect(0,0,size.width,size.height)];
  ViewRect r{0,0,int32(content.size.width),int32(content.size.height)};
  if(_pluginView->checkSizeConstraint(&r)!=kResultTrue || !validView(r)) return size;
  return [window frameRectForContentRect:NSMakeRect(0,0,r.getWidth(),r.getHeight())].size;
}
- (void)windowDidResize:(NSNotification*)note {
  if(!_pluginView || _resizing) return;
  NSWindow* window=note.object;
  auto size=window.contentView.bounds.size;
  ViewRect r{0,0,int32(size.width),int32(size.height)};
  _resizing=YES;
  if(validView(r)) _pluginView->onSize(&r);
  _resizing=NO;
}
- (void)windowWillClose:(NSNotification*)note { _closed=YES; }
@end

namespace tgp {

static HostApplication* hostApp() {
  static HostApplication* app = [] {
    auto* a = new HostApplication();
    PluginContextFactory::instance().setPluginContext(a);
    return a;
  }();
  return app;
}

static std::mutex gModulesMutex;
// Modules are never unloaded: some plugins' exit code crashes when it runs at process
// teardown (seen with Wider), and reloading is slow anyway.
static std::map<std::string, VST3::Hosting::Module::Ptr>& modules() {
  static auto* m = new std::map<std::string, VST3::Hosting::Module::Ptr>();
  return *m;
}

static VST3::Hosting::Module::Ptr loadModule(const std::string& path, std::string& err) {
  std::lock_guard<std::mutex> lk(gModulesMutex);
  auto& m = modules();
  if (auto it = m.find(path); it != m.end()) return it->second;
  auto mod = VST3::Hosting::Module::create(path, err);
  if (mod) m[path] = mod;
  return mod;
}

class PlugFrame : public U::Implements<U::Directly<IPlugFrame>> {
 public:
  NSWindow* window = nil;
  EPVSTWindowDelegate* delegate=nil;
  tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override {
    if (![NSThread isMainThread] || !window || !view || view!=delegate.pluginView || !r || !validView(*r) || delegate.resizing) return kResultFalse;
    delegate.resizing=YES;
    [window setContentSize:NSMakeSize(r->getWidth(), r->getHeight())];
    auto result=view->onSize(r);
    delegate.resizing=NO;
    return result;
  }
};

// Parameter edits from the plugin's own editor (IComponentHandler::performEdit) or our UI,
// passed to the processor on the audio thread through a lock-free single-producer ring.
struct EditRing {
  static constexpr int N = 2048;
  struct E { ParamID id; ParamValue v; };
  E buf[N];
  std::atomic<int> head{0}, tail{0};
  bool pending() const { return head.load(std::memory_order_acquire)!=tail.load(std::memory_order_acquire); }
  void push(ParamID id, ParamValue v) {
    int h = head.load(std::memory_order_relaxed), nh = (h + 1) % N;
    if (nh == tail.load(std::memory_order_acquire)) return;   // full: drop
    buf[h] = {id, v};
    head.store(nh, std::memory_order_release);
  }
  template <class F> void drain(F f) {
    int t = tail.load(std::memory_order_relaxed);
    while (t != head.load(std::memory_order_acquire)) { f(buf[t]); t = (t + 1) % N; }
    tail.store(t, std::memory_order_release);
  }
};

class ComponentHandler : public U::Implements<U::Directly<IComponentHandler>> {
 public:
  EditRing* ring = nullptr;
  std::atomic<bool>* restart = nullptr;
  IEditController* controller=nullptr;
  std::map<ParamID,int> indices;
  std::map<ParamID,PluginInstance::Change> gesture;
  std::vector<PluginInstance::Gesture> completed;
  int depth=0;
  tresult PLUGIN_API beginEdit(ParamID id) override {
    if(![NSThread isMainThread] || !controller || !indices.count(id)) return kResultFalse;
    float before=controller->getParamNormalized(id);
    gesture.try_emplace(id,PluginInstance::Change{indices.at(id),before,before});
    ++depth;
    return kResultOk;
  }
  tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
    if(![NSThread isMainThread] || !std::isfinite(v) || !ring) return kResultFalse;
    v=std::clamp(v,0.,1.);
    ring->push(id,v);
    if(auto it=gesture.find(id);it!=gesture.end()) it->second.after=float(v);
    return kResultOk;
  }
  tresult PLUGIN_API endEdit(ParamID id) override {
    if(![NSThread isMainThread] || !depth || !gesture.count(id)) return kResultFalse;
    if(!--depth) {
      PluginInstance::Gesture changes;
      for(auto& [key,edit]:gesture) if(edit.before!=edit.after) changes.push_back(edit);
      if(!changes.empty()) completed.push_back(std::move(changes));
      gesture.clear();
    }
    return kResultOk;
  }
  tresult PLUGIN_API restartComponent(int32) override { if (restart) restart->store(true); return kResultOk; }
};

class VST3Instance : public PluginInstance {
 public:
  VST3Instance(PluginInfo info, VST3::Hosting::Module::Ptr mod, IPtr<PlugProvider> prov)
      : info_(std::move(info)), module_(std::move(mod)), provider_(std::move(prov)) {
    comp_ = provider_->getComponentPtr();
    ctrl_ = provider_->getControllerPtr();
    proc_ = FUnknownPtr<IAudioProcessor>(comp_);
    frame_ = owned(new PlugFrame());
    handler_ = owned(new ComponentHandler());
    handler_->ring = &edits_;
    handler_->restart = &restart_;
    if (ctrl_) {
      handler_->controller=ctrl_;
      for(int i=0;i<numParams();++i) handler_->indices.emplace(paramId(i),i);
      ctrl_->setComponentHandler(handler_);
    }
  }
  ~VST3Instance() override {
    closeEditor();
    handler_->controller=nullptr;
    handler_->ring=nullptr;
    handler_->restart=nullptr;
    if (ctrl_) ctrl_->setComponentHandler(nullptr);
    if (active_) {
      if (proc_) proc_->setProcessing(false);
      comp_->setActive(false);
    }
    data_.unprepare();
    provider_ = nullptr;   // terminates component/controller
  }
  const PluginInfo& info() const override { return info_; }

  bool prepare(double sr, int maxBlock, std::string& err) override {
    if (!proc_) { err = "no IAudioProcessor"; return false; }
    if (active_) { proc_->setProcessing(false); comp_->setActive(false); active_ = false; }
    sr_ = sr;
    ProcessSetup setup{kRealtime, kSample32, maxBlock, sr};
    SpeakerArrangement st = SpeakerArr::kStereo;
    int32 nIn = comp_->getBusCount(kAudio, kInput), nOut = comp_->getBusCount(kAudio, kOutput);
    std::vector<SpeakerArrangement> ins(size_t(nIn), SpeakerArr::kStereo), outs(size_t(nOut), SpeakerArr::kStereo);
    proc_->setBusArrangements(ins.empty() ? nullptr : ins.data(), nIn, outs.empty() ? nullptr : outs.data(), nOut);
    (void)st;
    if (proc_->setupProcessing(setup) != kResultOk) { err = "setupProcessing failed"; return false; }
    for (int32 i = 0; i < nIn; ++i) comp_->activateBus(kAudio, kInput, i, i == 0);
    for (int32 i = 0; i < nOut; ++i) comp_->activateBus(kAudio, kOutput, i, i == 0);
    if (comp_->getBusCount(kEvent, kInput) > 0) comp_->activateBus(kEvent, kInput, 0, true);
    if (comp_->setActive(true) != kResultOk) { err = "setActive failed"; return false; }
    active_ = true;
    proc_->setProcessing(true);
    // Host-owned buffers (bufferSamples = 0): the SDK refuses setChannelBuffers on buffers
    // it owns. Bus 0 in/out use our stereo buffers; every other bus/channel gets scratch so
    // no plugin ever sees a null channel pointer.
    data_.prepare(*comp_, 0, kSample32);
    auto count=std::clamp(numParams(),16,4096);
    paramChanges_.setMaxParameters(count);
    outputChanges_.setMaxParameters(count);
    outL_.assign(size_t(maxBlock), 0.f);
    outR_.assign(size_t(maxBlock), 0.f);
    inL_.assign(size_t(maxBlock), 0.f);
    inR_.assign(size_t(maxBlock), 0.f);
    scratch_.clear();
    auto assign = [&](BusDirection dir, int32 nb, AudioBusBuffers* bufs) {
      for (int32 b = 0; b < nb; ++b)
        for (int32 c = 0; c < bufs[b].numChannels; ++c) {
          Sample32* ptr;
          if (b == 0 && c < 2) ptr = dir == kInput ? (c == 0 ? inL_.data() : inR_.data()) : (c == 0 ? outL_.data() : outR_.data());
          else { scratch_.emplace_back(size_t(maxBlock), 0.f); ptr = scratch_.back().data(); }
          data_.setChannelBuffer(dir, b, c, ptr);
        }
    };
    assign(kInput, data_.numInputs, data_.inputs);
    assign(kOutput, data_.numOutputs, data_.outputs);
    return true;
  }

  void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) override {
    if (!active_) return;
    std::memcpy(inL_.data(), L, size_t(n) * 4);
    std::memcpy(inR_.data(), R, size_t(n) * 4);
    if (data_.numInputs > 0 && data_.inputs[0].numChannels == 1)   // mono-in plugin: sum
      for (int i = 0; i < n; ++i) inL_[size_t(i)] = 0.5f * (inL_[size_t(i)] + inR_[size_t(i)]);
    for (int32 b = 0; b < data_.numInputs; ++b) data_.inputs[b].silenceFlags = 0;
    events_.clear();
    for (int i = 0; i < nev; ++i) {
      Event e{};
      e.sampleOffset = ev[i].offset;
      uint8_t st = ev[i].status & 0xF0;
      if (st == 0x90 && ev[i].data2 > 0) {
        e.type = Event::kNoteOnEvent;
        e.noteOn.channel = ev[i].status & 0x0F;
        e.noteOn.pitch = ev[i].data1;
        e.noteOn.velocity = ev[i].data2 / 127.f;
        e.noteOn.noteId = -1;
      } else if (st == 0x80 || st == 0x90) {
        e.type = Event::kNoteOffEvent;
        e.noteOff.channel = ev[i].status & 0x0F;
        e.noteOff.pitch = ev[i].data1;
        e.noteOff.velocity = ev[i].data2 / 127.f;
        e.noteOff.noteId = -1;
      } else continue;
      events_.addEvent(e);
    }
    ctx_.state = ProcessContext::kTempoValid | ProcessContext::kTimeSigValid | ProcessContext::kProjectTimeMusicValid |
                 (ti.playing ? ProcessContext::kPlaying : 0);
    ctx_.sampleRate = ti.sampleRate;
    ctx_.projectTimeSamples = ti.songSample;
    ctx_.projectTimeMusic = ti.beat;
    ctx_.tempo = ti.tempo;
    ctx_.timeSigNumerator = ti.sigNum;
    ctx_.timeSigDenominator = ti.sigDen;
    edits_.drain([&](const EditRing::E& e) {
      int32 idx;
      if (auto* q = paramChanges_.addParameterData(e.id, idx)) q->addPoint(0, e.v, idx);
    });
    data_.numSamples = n;
    data_.inputEvents = &events_;
    data_.inputParameterChanges = &paramChanges_;
    data_.outputParameterChanges = &outputChanges_;
    data_.processContext = &ctx_;
    tresult r = proc_->process(data_);
    paramChanges_.clearQueue();
    for(int32 i=0;i<outputChanges_.getParameterCount();++i) {
      auto q=outputChanges_.getParameterData(i);
      ParamValue value;int32 offset;
      if(q && q->getPointCount()>0 && q->getPoint(q->getPointCount()-1,offset,value)==kResultOk && std::isfinite(value))
        outputs_.push(q->getParameterId(),std::clamp(value,0.,1.));
    }
    outputChanges_.clearQueue();
    if (r != kResultOk) { ++errors_; return; }
    if (data_.numOutputs > 0) {
      std::memcpy(L, outL_.data(), size_t(n) * 4);
      std::memcpy(R, data_.outputs[0].numChannels > 1 ? outR_.data() : outL_.data(), size_t(n) * 4);
    }
  }

  int latency() const override { return proc_ ? int(proc_->getLatencySamples()) : 0; }
  double tailSeconds() const override { if(!proc_) return 0;
    auto tail=proc_->getTailSamples();
    return tail==kInfiniteTail?INFINITY:tail/std::max(1.0,sr_); }
  // VST3 has no reset call: deactivating and reactivating is the defined way to clear
  // a processor's history (the spec's "reset" on setActive(true)).
  void reset() override {
    if (!active_) return;
    proc_->setProcessing(false);
    comp_->setActive(false);
    comp_->setActive(true);
    proc_->setProcessing(true);
    events_.clear();
    paramChanges_.clearQueue();
  }

  std::vector<uint8_t> retainedController;
  std::string recallWarning() const override {
    return retainedController.empty()?"":"The processor accepted its state. The editor did not restore its own settings.";
  }
  bool setState(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, std::string& err) override {
    if (!a.empty()) {
      auto ms = owned(new MemoryStream((void*)a.data(), TSize(a.size())));
      if (comp_->setState(ms) != kResultOk) { err = "component rejected its state"; return false; }
      if (ctrl_) {
        auto ms2 = owned(new MemoryStream((void*)a.data(), TSize(a.size())));
        ctrl_->setComponentState(ms2);
      }
    }
    retainedController.clear();
    if (!b.empty() && ctrl_) {
      auto cs = owned(new MemoryStream((void*)b.data(), TSize(b.size())));
      if(ctrl_->setState(cs)!=kResultOk) retainedController=b;
    }
    return true;
  }

  bool getState(std::vector<uint8_t>& a, std::vector<uint8_t>& b) override {
    auto ms = owned(new MemoryStream());
    if (comp_->getState(ms) != kResultOk) return false;
    a.assign((uint8_t*)ms->getData(), (uint8_t*)ms->getData() + ms->getSize());
    b=retainedController;
    if (ctrl_ && b.empty()) {
      auto cs = owned(new MemoryStream());
      if (ctrl_->getState(cs) == kResultOk) b.assign((uint8_t*)cs->getData(), (uint8_t*)cs->getData() + cs->getSize());
    }
    return true;
  }

  int numParams() const override { return ctrl_ ? int(ctrl_->getParameterCount()) : 0; }
  Control control(int i) const override {
    ParameterInfo pi{};
    if(!ctrl_ || ctrl_->getParameterInfo(i,pi)!=kResultOk) return {"",0,true,true};
    return {utf8(pi.units),std::max(0,pi.stepCount),bool(pi.flags&ParameterInfo::kIsReadOnly),bool(pi.flags&ParameterInfo::kIsHidden)};
  }
  bool paramIsPatchData(int i) const override {
    ParameterInfo pi{};
    if (!ctrl_ || ctrl_->getParameterInfo(i, pi) != kResultOk) return false;
    return !(pi.flags & (ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden | ParameterInfo::kIsBypass |
                         ParameterInfo::kIsProgramChange));
  }
  std::string paramName(int i) const override {
    ParameterInfo pi{};
    if (!ctrl_ || ctrl_->getParameterInfo(i, pi) != kResultOk) return {};
    return utf8(pi.title);
  }
  std::string paramDisplay(int i) const override {
    ParameterInfo pi{};
    if (!ctrl_ || ctrl_->getParameterInfo(i, pi) != kResultOk) return {};
    String128 s{};
    ctrl_->getParamStringByValue(pi.id, ctrl_->getParamNormalized(pi.id), s);
    return utf8(s);
  }
  std::string paramDisplayAt(int i,float v) override {
    String128 s{};
    if(!ctrl_ || ctrl_->getParamStringByValue(paramId(i),v,s)!=kResultOk) return {};
    return utf8(s);
  }
  uint32_t paramId(int i) const override {
    ParameterInfo pi{};
    return ctrl_ && ctrl_->getParameterInfo(i, pi) == kResultOk ? pi.id : 0;
  }
  float paramValue(int i) const override { return ctrl_ ? float(ctrl_->getParamNormalized(paramId(i))) : 0; }
  void setParamValue(int i, float v) override {
    if (!ctrl_) return;
    ParamID id = paramId(i);
    ctrl_->setParamNormalized(id, v);
    edits_.push(id, v);
  }
  void setParamFromAudio(uint32_t id, float v, int offset) override {
    int32 idx;
    if (auto* q = paramChanges_.addParameterData(id, idx)) q->addPoint(offset, v, idx);
  }

  bool editsPending() const override {return edits_.pending();}
  bool flushEdits() override {
    if(!edits_.pending()) return true;
    if(!active_) return false;
    TransportInfo info{};info.sampleRate=sr_;info.blockSize=1;
    float left=0,right=0;
    int before=errors_;
    process(info,&left,&right,1,nullptr,0);
    return before==errors_ && !edits_.pending();
  }
  void idle() override {
    outputs_.drain([&](const EditRing::E& e) {
      auto it=handler_->indices.find(e.id);
      if(ctrl_ && it!=handler_->indices.end() && control(it->second).readOnly)
        ctrl_->setParamNormalized(e.id,e.v);
    });
    if(frame_->delegate.closed) closeEditor();
    if(!handler_->depth && restart_.exchange(false)) {
      ++parameterVersion_;
      handler_->indices.clear();
      for(int i=0;i<numParams();++i) handler_->indices.emplace(paramId(i),i);
    }
  }
  std::vector<Gesture> takeGestures() override {return std::exchange(handler_->completed,{});}
  uint64_t parameterVersion() const override {return parameterVersion_;}
  bool hasEditor() const override {
    if(!ctrl_ || !editorError_.empty()) return false;
    if(view_) return true;
    view_=owned(ctrl_->createView(ViewType::kEditor));
    if(view_ && view_->isPlatformTypeSupported(kPlatformTypeNSView)==kResultTrue) return true;
    view_=nullptr;editorError_="No Mac editor. Use the controls below.";
    return false;
  }
  std::string editorError() const override {return editorError_;}
  bool editorOpen() const override { return window_ != nil && window_.isVisible; }
  void openEditor(const std::string& title) override {
    if(frame_->delegate.closed) closeEditor();
    if (window_) { [window_ makeKeyAndOrderFront:nil]; return; }
    if(!hasEditor()) return;
    ViewRect r{};
    if(view_->getSize(&r)!=kResultOk || !validView(r)) r={0,0,640,400};
    bool resizable=view_->canResize()==kResultTrue;
    NSRect available=NSScreen.mainScreen.visibleFrame;
    if(resizable && available.size.width>200 && available.size.height>200) {
      ViewRect fit{0,0,std::min(r.getWidth(),int32(available.size.width-48)),std::min(r.getHeight(),int32(available.size.height-82))};
      if(view_->checkSizeConstraint(&fit)==kResultTrue && validView(fit)) r=fit;
    }
    NSRect rect = NSMakeRect(200, 200, r.getWidth(),r.getHeight());
    NSWindowStyleMask mask=NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    if(resizable) mask|=NSWindowStyleMaskResizable;
    window_ = [[NSWindow alloc] initWithContentRect:rect
                                          styleMask:mask
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    window_.title = [NSString stringWithUTF8String:title.c_str()];
    window_.releasedWhenClosed = NO;
    frame_->window = window_;
    frame_->delegate=[EPVSTWindowDelegate new];
    frame_->delegate.pluginView=view_;
    window_.delegate=frame_->delegate;
    view_->setFrame(frame_);
    attached_=view_->attached((__bridge void*)window_.contentView,kPlatformTypeNSView)==kResultOk;
    if(!attached_) {
      closeEditor();editorError_="Could not attach the plug-in editor. Use the controls below.";return;
    }
    auto size=window_.contentView.bounds.size;
    r={0,0,int32(size.width),int32(size.height)};
    view_->onSize(&r);
    [window_ center];
    [window_ makeKeyAndOrderFront:nil];
  }
  void closeEditor() override {
    window_.delegate=nil;
    frame_->delegate.pluginView=nullptr;
    if (view_) { if(attached_) view_->removed(); view_->setFrame(nullptr); view_ = nullptr; }
    attached_=false;
    frame_->delegate=nil;
    frame_->window=nil;
    if (window_) { [window_ close]; window_ = nil; }
  }
  int renderErrors() const override { return errors_.load(); }

 private:
  static std::string utf8(const String128& s) {
    NSUInteger n=0;
    while(n<128 && s[n]) ++n;
    NSString* value=[NSString stringWithCharacters:reinterpret_cast<const unichar*>(s) length:n];
    return value.UTF8String ?: "";
  }

  PluginInfo info_;
  VST3::Hosting::Module::Ptr module_;
  IPtr<PlugProvider> provider_;
  IPtr<IComponent> comp_;
  IPtr<IEditController> ctrl_;
  FUnknownPtr<IAudioProcessor> proc_;
  HostProcessData data_;
  EventList events_;
  ParameterChanges paramChanges_,outputChanges_;
  EditRing edits_,outputs_;
  uint64_t parameterVersion_=0;
  IPtr<ComponentHandler> handler_;
  std::atomic<bool> restart_{false};
  ProcessContext ctx_{};
  std::vector<float> inL_, inR_, outL_, outR_;
  std::deque<std::vector<float>> scratch_;
  bool active_ = false;
  double sr_ = 48000;
  mutable IPtr<IPlugView> view_;
  mutable std::string editorError_;
  bool attached_=false;
  IPtr<PlugFrame> frame_;
  NSWindow* window_ = nil;
  std::atomic<int> errors_{0};
};

PluginPtr createVST3(const PluginInfo& info, std::string& err) {
  hostApp();
  auto mod = loadModule(info.path, err);
  if (!mod) { if (err.empty()) err = "cannot load " + info.path; return nullptr; }
  const auto& factory = mod->getFactory();
  for (auto& ci : factory.classInfos()) {
    if (ci.category() != kVstAudioEffectClass) continue;
    const auto& d = ci.ID().data();
    if (std::memcmp(d, info.vst3Uid.data(), 16) != 0) continue;
    auto prov = owned(new PlugProvider(factory, ci, true));
    if (!prov->initialize()) { err = "initialize failed"; return nullptr; }
    return std::make_unique<VST3Instance>(info, mod, prov);
  }
  err = "class id not found in " + info.path;
  return nullptr;
}

// Classes in a VST3 bundle (in process; the scanner runs this in a helper process).
std::vector<PluginInfo> vst3Classes(const std::string& path, std::string& err) {
  std::vector<PluginInfo> out;
  hostApp();
  auto mod = loadModule(path, err);
  if (!mod) return out;
  auto fi = mod->getFactory().info();
  for (auto& ci : mod->getFactory().classInfos()) {
    if (ci.category() != kVstAudioEffectClass) continue;
    PluginInfo p;
    p.format = "VST3";
    p.name = ci.name();
    p.vendor = ci.vendor().empty() ? fi.vendor() : ci.vendor();
    p.version = ci.version();
    p.path = path;
    auto& d = ci.ID().data();
    std::memcpy(p.vst3Uid.data(), d, 16);
    std::string sub = ci.subCategoriesString();
    p.category = sub.find("Instrument") != std::string::npos ? "instrument" : "effect";
    out.push_back(p);
  }
  return out;
}

}  // namespace tgp
