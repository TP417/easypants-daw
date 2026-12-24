// Audio device I/O (platform layer; CoreAudio on macOS).
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace tgp {

struct AudioDeviceInfo {
  std::string uid, name, manufacturer;
  int outputs = 0, inputs = 0;
  double rate = 0;
  std::vector<double> rates;
  int bufferFrames = 0;
  bool isDefault = false;
};

class AudioIO {
 public:
  using Callback = std::function<void(float* L, float* R, int n)>;
  AudioIO();
  ~AudioIO();
  static std::vector<AudioDeviceInfo> list();
  // Is a UAD DSP interface (Apollo, Arrow) connected? UAD-2 plugins need one to run.
  static bool uadDspDevicePresent();
  // rate <= 0: keep the device's current rate (does not disturb e.g. UA Console settings)
  bool open(const std::string& uid, double rate, int bufferFrames, Callback cb, std::string& err, double clientRate=0);
  void close();
  bool running() const { return running_; }
  double rate() const { return rate_; }
  int bufferFrames() const { return frames_; }
  std::string name() const { return name_; }
  std::string uid() const { return uid_; }
  int outputLatencyFrames() const { return outLatency_; }

  // for the C callback
  Callback cb_;
  std::vector<float> scratchL_, scratchR_;

 private:
  void* unit_ = nullptr;
  bool running_ = false;
  double rate_ = 0;
  int frames_ = 0;
  int outLatency_ = 0;
  std::string name_, uid_;
};

}  // namespace tgp
