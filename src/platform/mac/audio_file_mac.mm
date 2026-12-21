// Platform decoder fallback (ExtAudioFile): AAC/M4A, CAF, Apple Lossless, ADPCM AIFF, ...
#include <AudioToolbox/AudioToolbox.h>

#include <vector>
#include <cmath>

#include "io/audio_file.h"

namespace tgp {

bool decodeWithPlatform(const std::string& path, DecodedAudio& out, std::string* error) {
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, (const UInt8*)path.c_str(), CFIndex(path.size()), false);
  if(!url) return false;
  ExtAudioFileRef f = nullptr;
  OSStatus st = ExtAudioFileOpenURL(url, &f);
  CFRelease(url);
  if (st != noErr || !f) {
    if (error) *error = "cannot open " + path + " (OSStatus " + std::to_string(st) + ")";
    return false;
  }
  std::unique_ptr<std::remove_pointer_t<ExtAudioFileRef>,decltype(&ExtAudioFileDispose)> close(f,ExtAudioFileDispose);
  AudioStreamBasicDescription src{};
  UInt32 sz = sizeof src;
  if(ExtAudioFileGetProperty(f, kExtAudioFileProperty_FileDataFormat, &sz, &src)!=noErr ||
     !std::isfinite(src.mSampleRate) || src.mSampleRate<1000 || src.mSampleRate>768000 ||
     !src.mChannelsPerFrame || src.mChannelsPerFrame>64) return false;
  SInt64 frames = 0;
  sz = sizeof frames;
  ExtAudioFileGetProperty(f, kExtAudioFileProperty_FileLengthFrames, &sz, &frames);
  if(frames<0 || uint64_t(frames)>kMaxAudioFrames) return false;
  int ch = int(src.mChannelsPerFrame);
  AudioStreamBasicDescription fmt{};
  fmt.mSampleRate = src.mSampleRate;
  fmt.mFormatID = kAudioFormatLinearPCM;
  fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  fmt.mChannelsPerFrame = UInt32(ch);
  fmt.mBitsPerChannel = 32;
  fmt.mBytesPerFrame = fmt.mBytesPerPacket = UInt32(4 * ch);
  fmt.mFramesPerPacket = 1;
  if(ExtAudioFileSetProperty(f, kExtAudioFileProperty_ClientDataFormat, sizeof fmt, &fmt)!=noErr) return false;
  std::vector<float> buf(size_t(4096) * ch);
  out.rate = int(src.mSampleRate);
  out.channels = ch;
  out.L.clear();
  out.R.clear();
  out.L.reserve(size_t(frames));
  out.R.reserve(size_t(frames));
  for (;;) {
    AudioBufferList bl;
    bl.mNumberBuffers = 1;
    bl.mBuffers[0].mNumberChannels = UInt32(ch);
    bl.mBuffers[0].mDataByteSize = UInt32(buf.size() * 4);
    bl.mBuffers[0].mData = buf.data();
    UInt32 n = 4096;
    if (ExtAudioFileRead(f, &n, &bl)!=noErr || n>4096 || out.frames()+n>kMaxAudioFrames) return false;
    if(!n) break;
    for (UInt32 i = 0; i < n; ++i) {
      out.L.push_back(buf[i * ch]);
      out.R.push_back(ch > 1 ? buf[i * ch + 1] : buf[i * ch]);
    }
  }
  return !out.L.empty();
}

}  // namespace tgp
