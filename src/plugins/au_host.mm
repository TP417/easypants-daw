// Audio Unit hosting through AUAudioUnit: one API for AUv2 (bridged) and AUv3, in-process
// or out-of-process. Intel-only components are instantiated out of process so macOS runs
// them under Rosetta. UAD-2 plugins are ordinary AUs that
// stream to the Apollo's DSP while UA hardware is connected.
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Cocoa/Cocoa.h>
#import <CoreAudioKit/CoreAudioKit.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mach-o/loader.h>
#include <memory>
#include <vector>

#include "plugins/plugin.h"

namespace tgp {

// Spin the run loop while waiting for an asynchronous AudioToolbox completion (we are on
// the main thread, and some completions are delivered through it).
static bool waitFor(std::atomic<bool>& done, double timeoutSec) {
  NSDate* until = [NSDate dateWithTimeIntervalSinceNow:timeoutSec];
  while (!done.load()) {
    if ([NSThread isMainThread])
      [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    else
      [NSThread sleepForTimeInterval:0.005];
    if ([until timeIntervalSinceNow] < 0) return false;
  }
  return true;
}

}  // namespace tgp

@interface TGPPluginWindowDelegate : NSObject <NSWindowDelegate>
@property(nonatomic, assign) std::atomic<bool>* openFlag;
@end
@implementation TGPPluginWindowDelegate
- (void)windowWillClose:(NSNotification*)n {
  if (self.openFlag) self.openFlag->store(false);
}
@end

namespace tgp {

class AUInstance : public PluginInstance {
 public:
  AUInstance(AUAudioUnit* au, PluginInfo info, bool oop) : au_(au), info_(std::move(info)), oop_(oop) {
    // An out-of-process unit renders through shared memory, so its host (AUHostingServiceXPC) sends no XPC
    // messages while it works and macOS reaps it as idle (memorystatus "killing_idle_process", ~30 s after it
    // starts): every later block fails with kAudioComponentErr_InstanceInvalidated. A state request every
    // 2 s, off the audio thread, keeps it in use.
    if (oop_) {
      keepAlive_ = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
      dispatch_source_set_timer(keepAlive_, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), 2 * NSEC_PER_SEC, NSEC_PER_SEC / 4);
      AUAudioUnit* unit = au_;
      dispatch_source_set_event_handler(keepAlive_, ^{ (void)unit.fullState; });
      dispatch_resume(keepAlive_);
    }
  }
  ~AUInstance() override {
    if (keepAlive_) dispatch_source_cancel(keepAlive_);
    closeEditor();
    if (prepared_) [au_ deallocateRenderResources];
    if (abl_) std::free(abl_);
    au_ = nil;
  }

  const PluginInfo& info() const override { return info_; }

  bool prepare(double sr, int maxBlock, std::string& err) override {
    if (prepared_) { [au_ deallocateRenderResources]; prepared_ = false; }
    sr_ = sr;
    maxBlock_ = maxBlock;
    AVAudioFormat* fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sr channels:2];
    NSError* e = nil;
    if (au_.outputBusses.count > 0 && ![au_.outputBusses[0] setFormat:fmt error:&e]) {
      // some units are mono-out or fixed: try their own channel count
      AVAudioFormat* f1 = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sr channels:au_.outputBusses[0].format.channelCount];
      if (![au_.outputBusses[0] setFormat:f1 error:&e]) { err = "output format: " + desc(e); return false; }
    }
    if (au_.inputBusses.count > 0) {
      if (![au_.inputBusses[0] setFormat:fmt error:&e]) {
        AVAudioFormat* f1 = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:sr channels:au_.inputBusses[0].format.channelCount];
        [au_.inputBusses[0] setFormat:f1 error:nil];
      }
      au_.inputBusses[0].enabled = YES;
    }
    au_.maximumFramesToRender = AUAudioFrameCount(std::max(maxBlock, 512));
    AUInstance* self_ = this;
    au_.musicalContextBlock = ^BOOL(double* tempo, double* tsNum, NSInteger* tsDen, double* beatPos,
                                    NSInteger* sampleOffsetToNextBeat, double* downbeat) {
      const TransportInfo& t = self_->ti_;
      if (tempo) *tempo = t.tempo;
      if (tsNum) *tsNum = t.sigNum;
      if (tsDen) *tsDen = t.sigDen;
      if (beatPos) *beatPos = t.beat;
      double barLen = t.sigNum * 4.0 / std::max(1, t.sigDen);
      if (downbeat) *downbeat = std::floor(t.beat / barLen) * barLen;
      if (sampleOffsetToNextBeat) {
        double frac = std::ceil(t.beat) - t.beat;
        *sampleOffsetToNextBeat = NSInteger(frac * 60.0 / std::max(1.0, t.tempo) * t.sampleRate);
      }
      return YES;
    };
    au_.transportStateBlock = ^BOOL(AUHostTransportStateFlags* flags, double* samplePos, double* cycleStart, double* cycleEnd) {
      const TransportInfo& t = self_->ti_;
      if (flags) *flags = t.playing ? AUHostTransportStateMoving : 0;
      if (samplePos) *samplePos = double(t.songSample);
      if (cycleStart) *cycleStart = 0;
      if (cycleEnd) *cycleEnd = 0;
      return YES;
    };
    if (![au_ allocateRenderResourcesAndReturnError:&e]) { err = "allocate: " + desc(e); return false; }
    prepared_ = true;
    render_ = au_.renderBlock;
    midi_ = au_.scheduleMIDIEventBlock;
    params_ = au_.scheduleParameterBlock;
    if (!abl_) abl_ = (AudioBufferList*)std::calloc(1, sizeof(AudioBufferList) + 8 * sizeof(AudioBuffer));
    outL_.assign(size_t(au_.maximumFramesToRender), 0.f);
    outR_.assign(size_t(au_.maximumFramesToRender), 0.f);
    inL_ = inR_ = nullptr;
    pull_ = ^AUAudioUnitStatus(AudioUnitRenderActionFlags* f, const AudioTimeStamp* ts, AUAudioFrameCount frames,
                                NSInteger bus, AudioBufferList* in) {
      for (UInt32 i = 0; i < in->mNumberBuffers; ++i) {
        const float* src = (i == 0 || !self_->inR_) ? self_->inL_ : self_->inR_;
        if (in->mBuffers[i].mData == nullptr) in->mBuffers[i].mData = (void*)src;
        else if (src) std::memcpy(in->mBuffers[i].mData, src, frames * sizeof(float));
        in->mBuffers[i].mDataByteSize = frames * sizeof(float);
      }
      return noErr;
    };
    collectParams();
    return true;
  }

  void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) override {
    if (!prepared_) return;
    ti_ = ti;
    if (midi_ && nev > 0) {
      for (int i = 0; i < nev; ++i) {
        uint8_t b[3] = {ev[i].status, ev[i].data1, ev[i].data2};
        midi_(AUEventSampleTimeImmediate + ev[i].offset, 0, 3, b);
      }
    }
    inL_ = L;
    inR_ = R;
    int nOut = au_.outputBusses.count ? int(au_.outputBusses[0].format.channelCount) : 2;
    abl_->mNumberBuffers = UInt32(std::min(nOut, 2));
    abl_->mBuffers[0] = {1, UInt32(n * sizeof(float)), outL_.data()};
    if (abl_->mNumberBuffers > 1) abl_->mBuffers[1] = {1, UInt32(n * sizeof(float)), outR_.data()};
    AudioUnitRenderActionFlags flags = 0;
    AudioTimeStamp ts{};
    ts.mSampleTime = double(sampleTime_);
    ts.mFlags = kAudioTimeStampSampleTimeValid;
    OSStatus st = render_(&flags, &ts, AUAudioFrameCount(n), 0, abl_, pull_);
    sampleTime_ += n;
    if (st != noErr) {   // leave the input untouched
      if (errors_++ == 0) { firstError_ = st; firstErrorAt_ = sampleTime_ - n; }
      lastErrorAt_ = sampleTime_ - n;
      return;
    }
    const float* oL = (const float*)abl_->mBuffers[0].mData;
    const float* oR = abl_->mNumberBuffers > 1 ? (const float*)abl_->mBuffers[1].mData : oL;
    std::memcpy(L, oL, size_t(n) * sizeof(float));
    std::memcpy(R, oR, size_t(n) * sizeof(float));
  }

  int latency() const override { return int(std::lround(au_.latency * sr_)); }
  double tailSeconds() const override { return au_.tailTime; }
  void reset() override {
    if (prepared_) [au_ reset];
  }

  bool setState(const std::vector<uint8_t>& a, const std::vector<uint8_t>&, std::string& err) override {
    if (a.empty()) return true;
    NSData* data = [NSData dataWithBytes:a.data() length:a.size()];
    NSError* e = nil;
    id plist = [NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nil error:&e];
    if (![plist isKindOfClass:[NSDictionary class]]) { err = "state is not a property list: " + desc(e); return false; }
    @try {
      au_.fullState = (NSDictionary*)plist;
    } @catch (NSException* x) {
      err = std::string("fullState rejected: ") + x.reason.UTF8String;
      return false;
    }
    collectParams();
    return true;
  }

  bool getState(std::vector<uint8_t>& a, std::vector<uint8_t>& b) override {
    NSDictionary* st = au_.fullState;
    if (!st) return false;
    NSData* d = [NSPropertyListSerialization dataWithPropertyList:st format:NSPropertyListXMLFormat_v1_0 options:0 error:nil];
    if(!d.length) return false;
    a.assign((const uint8_t*)d.bytes, (const uint8_t*)d.bytes + d.length);
    b.clear();
    return true;
  }

  std::vector<std::string> factoryPresets() override {
    std::vector<std::string> out;
    for (AUAudioUnitPreset* p in au_.factoryPresets) out.push_back(p.name ? p.name.UTF8String : "");
    return out;
  }
  bool loadFactoryPreset(int i) override {
    NSArray<AUAudioUnitPreset*>* all = au_.factoryPresets;
    if (i < 0 || NSUInteger(i) >= all.count) return false;
    au_.currentPreset = all[NSUInteger(i)];
    collectParams();
    return true;
  }

  int numParams() const override { return int(paramList_.count); }
  std::string paramName(int i) const override { return i>=0 && i<numParams() ? (paramList_[NSUInteger(i)].displayName.UTF8String ?: "") : ""; }
  Control control(int i) const override {
    if(i<0 || i>=numParams()) return {};
    AUParameter* p=paramList_[NSUInteger(i)];
    Control c;
    c.minimum=p.minValue;c.maximum=p.maxValue;
    if(p.flags & kAudioUnitParameterFlag_IsReadable) c.current=p.value;
    c.hasRange=std::isfinite(c.minimum) && std::isfinite(c.maximum) && c.maximum>c.minimum;
    c.readOnly=!(p.flags & kAudioUnitParameterFlag_IsWritable) || (p.flags & kAudioUnitParameterFlag_MeterReadOnly);
    c.hidden=(p.flags & kAudioUnitParameterFlag_NonRealTime) && !(p.flags & kAudioUnitParameterFlag_IsReadable);
    switch(p.unit) {
      case kAudioUnitParameterUnit_Boolean: c.steps=1;break;
      case kAudioUnitParameterUnit_Indexed:
        c.steps=int(std::clamp(double(p.maxValue-p.minValue),0.,1000000.));break;
      case kAudioUnitParameterUnit_Decibels: c.unit="dB";break;
      case kAudioUnitParameterUnit_Hertz: c.unit="Hz";break;
      case kAudioUnitParameterUnit_Seconds: c.unit="s";break;
      case kAudioUnitParameterUnit_Milliseconds: c.unit="ms";break;
      case kAudioUnitParameterUnit_Percent: c.unit="%";break;
      case kAudioUnitParameterUnit_Cents: c.unit="ct";break;
      case kAudioUnitParameterUnit_CustomUnit: c.unit=p.unitName.UTF8String ?: "";break;
      default: break;
    }
    return c;
  }
  std::string paramDisplay(int i) const override {
    if (i >= numParams()) return {};
    AUParameter* p = paramList_[NSUInteger(i)];
    AUValue v = p.value;   // never nil: some AUv2 plugins dereference it (UAD crashed on nil)
    NSString* s = [p stringFromValue:&v];
    return s ? s.UTF8String : "";
  }
  std::string paramDisplayAt(int i, float v) override {
    if (i >= numParams()) return {};
    AUParameter* p = paramList_[NSUInteger(i)];
    AUValue x = p.minValue + v * (p.maxValue - p.minValue);
    NSString* s = [p stringFromValue:&x];
    return s ? s.UTF8String : "";
  }
  uint32_t paramId(int i) const override { return i < numParams() ? uint32_t(paramList_[NSUInteger(i)].address) : 0; }
  bool paramIsPatchData(int i) const override {
    if (i >= numParams()) return false;
    AudioUnitParameterOptions f = paramList_[NSUInteger(i)].flags;
    return (f & kAudioUnitParameterFlag_IsWritable) && !(f & kAudioUnitParameterFlag_MeterReadOnly) &&
           !(f & kAudioUnitParameterFlag_OmitFromPresets);
  }
  float paramValue(int i) const override {
    if (i >= numParams()) return 0;
    AUParameter* p = paramList_[NSUInteger(i)];
    return (p.value - p.minValue) / std::max(1e-9f, p.maxValue - p.minValue);
  }
  void setParamValue(int i, float v) override {
    if (i >= numParams()) return;
    AUParameter* p = paramList_[NSUInteger(i)];
    p.value = p.minValue + v * (p.maxValue - p.minValue);
  }
  // v is normalised (0..1), as Live stores plugin automation: scale it to the parameter's range
  void setParamFromAudio(uint32_t id, float v, int offset) override {
    if (!params_) return;
    if (const Ranges* r = ranges_.load(std::memory_order_acquire)) {
      auto it = std::lower_bound(r->begin(), r->end(), uint64_t(id), [](const Range& a, uint64_t k) { return a.addr < k; });
      if (it != r->end() && it->addr == id) v = it->min + v * (it->max - it->min);
    }
    params_(AUEventSampleTimeImmediate + offset, 0, AUParameterAddress(id), v);
  }

  bool hasEditor() const override { return info_.hasEditor && editorError_.empty(); }
  bool editorOpen() const override { return editorOpen_.load(); }
  std::string editorError() const override {return editorError_;}

  void openEditor(const std::string& title) override {
    if (window_) { editorOpen_=true;[window_ makeKeyAndOrderFront:nil]; return; }
    if(pending_ || !hasEditor()) return;
    // An AU can complete after the user has removed the device or changed
    // projects. Only dereference the instance inside its main-thread lifetime.
    pending_=std::make_shared<bool>(true);
    std::weak_ptr<bool> request=pending_;
    NSString* t = [NSString stringWithUTF8String:title.c_str()];
    AUInstance* self_ = this;
    [au_ requestViewControllerWithCompletionHandler:^(AUViewControllerBase* vc) {
      dispatch_async(dispatch_get_main_queue(), ^{
        if(request.expired()) return;
        self_->pending_.reset();
        if (!vc || !vc.view) { self_->editorError_ = "No Mac editor. Use the controls below."; return; }
        NSSize sz = vc.preferredContentSize;
        auto valid=[](NSSize size){return size.width>=50 && size.height>=50 && size.width<=8192 && size.height<=8192;};
        if(!valid(sz)) sz=vc.view.frame.size;
        if(!valid(sz)) sz=NSMakeSize(640,400);
        NSWindow* w = [[NSWindow alloc] initWithContentRect:NSMakeRect(200, 200, sz.width, sz.height)
                                                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                            NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
        w.title = t;
        w.releasedWhenClosed = NO;
        w.contentViewController = vc;
        [w setContentSize:sz];
        TGPPluginWindowDelegate* del = [TGPPluginWindowDelegate new];
        del.openFlag = &self_->editorOpen_;
        w.delegate = del;
        self_->delegate_ = del;
        self_->window_ = w;
        self_->vc_ = vc;
        self_->editorOpen_ = true;
        [w center];
        [w makeKeyAndOrderFront:nil];
      });
    }];
  }

  void closeEditor() override {
    pending_.reset();
    if (window_) {
      delegate_.openFlag=nullptr;
      window_.delegate = nil;
      [window_ close];
      window_ = nil;
      vc_ = nil;
      delegate_ = nil;
    }
    editorOpen_ = false;
  }

  bool outOfProcess() const override { return oop_; }
  int renderErrors() const override { return errors_.load(); }
  std::string renderErrorDetail() const override {
    char b[128];
    std::snprintf(b, sizeof b, " (first OSStatus %d; between %.1f and %.1f s of the render)", int(firstError_),
                  double(firstErrorAt_) / sr_, double(lastErrorAt_) / sr_);
    return b;
  }

 private:
  static std::string desc(NSError* e) { return e ? std::string(e.localizedDescription.UTF8String) : std::string("unknown error"); }

  void collectParams() {
    AUParameterTree* tree = au_.parameterTree;
    paramList_ = tree ? tree.allParameters : @[];
    // address -> range for the audio thread; earlier tables stay alive until destruction
    auto r = std::make_unique<Ranges>();
    for (AUParameter* p in paramList_) r->push_back({uint64_t(p.address), p.minValue, p.maxValue});
    std::sort(r->begin(), r->end(), [](const Range& a, const Range& b) { return a.addr < b.addr; });
    ranges_.store(r.get(), std::memory_order_release);
    rangeTables_.push_back(std::move(r));
  }

  struct Range { uint64_t addr; float min, max; };
  using Ranges = std::vector<Range>;
  std::atomic<const Ranges*> ranges_{nullptr};
  std::vector<std::unique_ptr<Ranges>> rangeTables_;

  AUAudioUnit* au_;
  PluginInfo info_;
  bool oop_ = false;
  bool prepared_ = false;
  double sr_ = 48000;
  int maxBlock_ = 512;
  AURenderBlock render_ = nil;
  AUScheduleMIDIEventBlock midi_ = nil;
  AUScheduleParameterBlock params_ = nil;
  AURenderPullInputBlock pull_ = nil;
  AudioBufferList* abl_ = nullptr;
  std::vector<float> outL_, outR_;
  const float* inL_ = nullptr;
  const float* inR_ = nullptr;
  int64_t sampleTime_ = 0;
  TransportInfo ti_;
  NSArray<AUParameter*>* paramList_ = @[];
  NSWindow* window_ = nil;
  AUViewControllerBase* vc_ = nil;
  TGPPluginWindowDelegate* delegate_ = nil;
  std::atomic<bool> editorOpen_{false};
  std::shared_ptr<bool> pending_;
  std::atomic<int> errors_{0};
  dispatch_source_t keepAlive_ = nil;
  OSStatus firstError_ = noErr;
  int64_t firstErrorAt_ = 0, lastErrorAt_ = 0;
  std::string editorError_;
};

PluginPtr createAU(const PluginInfo& info, std::string& err) {
  AudioComponentDescription d{};
  d.componentType = info.auType;
  d.componentSubType = info.auSubType;
  d.componentManufacturer = info.auManufacturer;
  // Intel-only components must run out of process (Rosetta); native ones run in process
  bool oop = !info.arm64;
  for (int attempt = 0; attempt < 2; ++attempt) {
    __block AUAudioUnit* result = nil;
    __block NSError* error = nil;
    // A completion may arrive after the host has timed out.
    auto donePtr=std::make_shared<std::atomic<bool>>(false);
    AudioComponentInstantiationOptions opts = oop ? kAudioComponentInstantiation_LoadOutOfProcess : 0;
    [AUAudioUnit instantiateWithComponentDescription:d
                                             options:opts
                                   completionHandler:^(AUAudioUnit* au, NSError* e) {
                                     result = au;
                                     error = e;
                                     donePtr->store(true);
                                   }];
    if (!waitFor(*donePtr, 60.0)) { err = "timed out instantiating"; return nullptr; }
    if (result) return std::make_unique<AUInstance>(result, info, oop);
    err = error ? std::string(error.localizedDescription.UTF8String) + " (" + std::to_string(error.code) + ")" : "instantiation failed";
    if (oop) {
      if(!info.arm64) err="Intel-only AU failed in the macOS isolated host. Check Rosetta, AU validation and licensing. "+err;
      break;
    }
    oop = true;   // retry out of process
  }
  return nullptr;
}

// ---- AU scanning ---------------------------------------------------------------------
std::vector<PluginInfo> scanAudioUnits() {
  std::vector<PluginInfo> out;
  AVAudioUnitComponentManager* mgr = [AVAudioUnitComponentManager sharedAudioUnitComponentManager];
  NSArray<AVAudioUnitComponent*>* comps = [mgr componentsPassingTest:^BOOL(AVAudioUnitComponent* c, BOOL* stop) {
    OSType t = c.audioComponentDescription.componentType;
    return t == kAudioUnitType_Effect || t == kAudioUnitType_MusicDevice || t == kAudioUnitType_MusicEffect ||
           t == kAudioUnitType_MIDIProcessor;
  }];
  for (AVAudioUnitComponent* c in comps) {
    PluginInfo p;
    p.format = "AU";
    p.name = c.name.UTF8String;
    p.vendor = c.manufacturerName ? c.manufacturerName.UTF8String : "";
    p.version = c.versionString ? c.versionString.UTF8String : "";
    AudioComponentDescription d = c.audioComponentDescription;
    p.auType = d.componentType;
    p.auSubType = d.componentSubType;
    p.auManufacturer = d.componentManufacturer;
    p.category = d.componentType == kAudioUnitType_MusicDevice ? "instrument"
               : d.componentType == kAudioUnitType_MIDIProcessor ? "midi" : "effect";
    // Not c.hasCustomView: it loads every component through the AU registrar (XPC) and can
    // stall the scan for minutes. Whether there is an editor is found out when one is opened.
    p.hasEditor = true;
    p.arm64 = false;
    p.x86_64 = false;
    for (NSNumber* a in c.availableArchitectures) {
      if (a.intValue == NSBundleExecutableArchitectureARM64) p.arm64 = true;
      if (a.intValue == NSBundleExecutableArchitectureX86_64) p.x86_64 = true;
    }
    if (c.availableArchitectures.count == 0) p.arm64 = true;   // AUv3 app extensions report none
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (c.componentURL) p.path = c.componentURL.path.UTF8String;
#pragma clang diagnostic pop
    out.push_back(std::move(p));
  }
  return out;
}

}  // namespace tgp
