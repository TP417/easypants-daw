// CoreAudio output through the HAL output unit (AUHAL).
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

#include <cstring>

#include "engine/audio_io.h"

namespace tgp {

namespace {

std::string cfToString(CFStringRef s) {
  if (!s) return {};
  char buf[512];
  if (CFStringGetCString(s, buf, sizeof buf, kCFStringEncodingUTF8)) return buf;
  return {};
}

template <class T>
bool getProp(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, T& out) {
  AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
  UInt32 sz = sizeof(T);
  return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &sz, &out) == noErr;
}

int channelCount(AudioDeviceID dev, AudioObjectPropertyScope scope) {
  AudioObjectPropertyAddress a{kAudioDevicePropertyStreamConfiguration, scope, kAudioObjectPropertyElementMain};
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(dev, &a, 0, nullptr, &sz) != noErr || sz == 0) return 0;
  std::vector<uint8_t> buf(sz);
  auto* bl = (AudioBufferList*)buf.data();
  if (AudioObjectGetPropertyData(dev, &a, 0, nullptr, &sz, bl) != noErr) return 0;
  int n = 0;
  for (UInt32 i = 0; i < bl->mNumberBuffers; ++i) n += int(bl->mBuffers[i].mNumberChannels);
  return n;
}

std::vector<AudioDeviceID> allDevices() {
  AudioObjectPropertyAddress a{kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  UInt32 sz = 0;
  AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &sz);
  std::vector<AudioDeviceID> ids(sz / sizeof(AudioDeviceID));
  AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &sz, ids.data());
  return ids;
}

AudioDeviceInfo describe(AudioDeviceID d, AudioDeviceID def) {
  AudioDeviceInfo info;
  CFStringRef name = nullptr, uid = nullptr;
  if (getProp(d, kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, name)) { info.name = cfToString(name); CFRelease(name); }
  if (getProp(d, kAudioDevicePropertyDeviceUID, kAudioObjectPropertyScopeGlobal, uid)) { info.uid = cfToString(uid); CFRelease(uid); }
  CFStringRef maker = nullptr;
  if (getProp(d, kAudioObjectPropertyManufacturer, kAudioObjectPropertyScopeGlobal, maker) && maker) {
    info.manufacturer = cfToString(maker);
    CFRelease(maker);
  }
  info.outputs = channelCount(d, kAudioObjectPropertyScopeOutput);
  info.inputs = channelCount(d, kAudioObjectPropertyScopeInput);
  Float64 r = 0;
  getProp(d, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, r);
  info.rate = r;
  UInt32 fr = 0;
  getProp(d, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, fr);
  info.bufferFrames = int(fr);
  AudioObjectPropertyAddress a{kAudioDevicePropertyAvailableNominalSampleRates, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(d, &a, 0, nullptr, &sz) == noErr && sz) {
    std::vector<AudioValueRange> rr(sz / sizeof(AudioValueRange));
    AudioObjectGetPropertyData(d, &a, 0, nullptr, &sz, rr.data());
    for (double c : {44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0})
      for (auto& x : rr) if (c >= x.mMinimum && c <= x.mMaximum) { info.rates.push_back(c); break; }
  }
  info.isDefault = d == def;
  return info;
}

AudioDeviceID findDevice(const std::string& uid) {
  AudioDeviceID def = 0;
  getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, def);
  if (uid.empty()) return def;
  for (auto d : allDevices()) if (describe(d, def).uid == uid) return d;
  return 0;
}

OSStatus renderCallback(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
  auto* self = (AudioIO*)ref;
  float* L = io->mNumberBuffers > 0 ? (float*)io->mBuffers[0].mData : nullptr;
  float* R = io->mNumberBuffers > 1 ? (float*)io->mBuffers[1].mData : nullptr;
  if (!L) return noErr;
  if (!R) {   // mono device: render into scratch and fold
    if (self->scratchR_.size() < frames) { std::memset(L, 0, frames * 4); return noErr; }
    R = self->scratchR_.data();
  }
  if (self->cb_) self->cb_(L, R, int(frames));
  else { std::memset(L, 0, frames * 4); std::memset(R, 0, frames * 4); }
  return noErr;
}

}  // namespace

AudioIO::AudioIO() = default;
AudioIO::~AudioIO() { close(); }

std::vector<AudioDeviceInfo> AudioIO::list() {
  std::vector<AudioDeviceInfo> out;
  AudioDeviceID def = 0;
  getProp(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, def);
  for (auto d : allDevices()) {
    auto info = describe(d, def);
    if (info.outputs > 0) out.push_back(info);
  }
  return out;
}

bool AudioIO::uadDspDevicePresent() {
  // Apollo and Arrow interfaces register as Universal Audio devices; Volt interfaces
  // (also Universal Audio) have no DSP.
  for (auto d : allDevices()) {
    auto info = describe(d, 0);
    if (info.manufacturer.find("Universal Audio") == std::string::npos &&
        info.name.find("Apollo") == std::string::npos && info.name.find("Universal Audio") == std::string::npos)
      continue;
    if (info.name.rfind("Volt", 0) == 0) continue;
    return true;
  }
  return false;
}

bool AudioIO::open(const std::string& uid, double rate, int bufferFrames, Callback cb, std::string& err,double clientRate) {
  close();
  AudioDeviceID dev = findDevice(uid);
  if (!dev) { err = "audio device not found"; return false; }
  AudioDeviceID def = 0;
  auto info = describe(dev, def);
  if (rate > 0 && std::abs(rate - info.rate) > 0.5) {
    AudioObjectPropertyAddress a{kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    Float64 r = rate;
    AudioObjectSetPropertyData(dev, &a, 0, nullptr, sizeof r, &r);
    for (int i = 0; i < 100; ++i) {   // wait for the switch
      Float64 now = 0;
      getProp(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, now);
      if (std::abs(now - rate) < 0.5) break;
      usleep(20000);
    }
  }
  if (bufferFrames > 0) {
    AudioObjectPropertyAddress a{kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 f = UInt32(bufferFrames);
    AudioObjectSetPropertyData(dev, &a, 0, nullptr, sizeof f, &f);
  }
  info = describe(dev, def);

  AudioComponentDescription d{kAudioUnitType_Output, kAudioUnitSubType_HALOutput, kAudioUnitManufacturer_Apple, 0, 0};
  AudioComponent comp = AudioComponentFindNext(nullptr, &d);
  AudioUnit u = nullptr;
  if (!comp || AudioComponentInstanceNew(comp, &u) != noErr) { err = "cannot create HAL output unit"; return false; }
  UInt32 one = 1, zero = 0;
  AudioUnitSetProperty(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, &one, sizeof one);
  AudioUnitSetProperty(u, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, &zero, sizeof zero);
  if (AudioUnitSetProperty(u, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &dev, sizeof dev) != noErr) {
    AudioComponentInstanceDispose(u);
    err = "cannot select device";
    return false;
  }
  int ch = std::min(2, info.outputs);
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = clientRate>0?clientRate:info.rate;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked | kAudioFormatFlagIsNonInterleaved;
  fmt.mChannelsPerFrame = UInt32(ch);
  fmt.mBitsPerChannel = 32;
  fmt.mBytesPerFrame = fmt.mBytesPerPacket = 4;
  fmt.mFramesPerPacket = 1;
  if (AudioUnitSetProperty(u, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &fmt, sizeof fmt) != noErr) {
    AudioComponentInstanceDispose(u);
    err = "device rejected float stereo format";
    return false;
  }
  UInt32 maxFrames = 4096;
  AudioUnitSetProperty(u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &maxFrames, sizeof maxFrames);
  scratchL_.assign(maxFrames, 0.f);
  scratchR_.assign(maxFrames, 0.f);
  cb_ = std::move(cb);
  AURenderCallbackStruct rc{renderCallback, this};
  AudioUnitSetProperty(u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &rc, sizeof rc);
  if (AudioUnitInitialize(u) != noErr) { AudioComponentInstanceDispose(u); err = "AudioUnitInitialize failed"; return false; }
  if (AudioOutputUnitStart(u) != noErr) { AudioUnitUninitialize(u); AudioComponentInstanceDispose(u); err = "start failed"; return false; }
  UInt32 lat = 0, safety = 0;
  getProp(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, lat);
  getProp(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, safety);
  outLatency_ = int(std::round((lat+safety+info.bufferFrames)*fmt.mSampleRate/info.rate));
  unit_ = u;
  running_ = true;
  rate_ = fmt.mSampleRate;
  frames_ = info.bufferFrames;
  name_ = info.name;
  uid_ = info.uid;
  return true;
}

void AudioIO::close() {
  if (!unit_) return;
  auto u = (AudioUnit)unit_;
  AudioOutputUnitStop(u);
  AudioUnitUninitialize(u);
  AudioComponentInstanceDispose(u);
  unit_ = nullptr;
  running_ = false;
  cb_ = nullptr;
}

}  // namespace tgp
