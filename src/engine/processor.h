// What every device in a chain implements: native devices, racks and hosted plugins.
// Stereo in place. Called on the audio thread: no allocation, no locks, no I/O.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tgp {

struct Device;

struct MidiEvent {
  int offset = 0;          // sample offset in the block
  uint8_t status = 0, data1 = 0, data2 = 0;
};

struct TransportInfo {
  double sampleRate = 48000;
  int blockSize = 512;
  bool playing = false;
  int64_t songSample = 0;  // first sample of the block on the song timeline
  double beat = 0;         // beat at the block start
  double tempo = 120;
  int sigNum = 4, sigDen = 4;
  bool offline = false;
};

class Processor {
 public:
  virtual ~Processor() = default;
  virtual void prepare(double sampleRate, int maxBlock) { (void)sampleRate; (void)maxBlock; }
  virtual void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) = 0;
  virtual int latency() const { return 0; }
  // How long the device keeps sounding after its input stops (reverb, delay feedback,
  // release); 0 = unknown or none. Used to size the history played before a section.
  virtual double tailSeconds() const { return 0; }
  // Forget all signal history (voices, delay lines, envelopes, filter memory), as if just
  // prepared; parameters and state stay. Called while the device is not being processed.
  virtual void reset() {}
  virtual bool instrument() const { return false; }
  // Shown in the device view: empty when running normally.
  virtual std::string status() const { return {}; }
  virtual bool loaded() const { return true; }
  // Called on the UI thread every frame (parameter read-back, latency changes, ...).
  virtual void idle() {}
  // The processor running a given document device (this one, or inside a rack).
  virtual Processor* find(const Device* d) { return model == d ? this : nullptr; }
  // Racks: move out the processors of their chains (reused when the graph is rebuilt).
  virtual void release(std::vector<std::pair<Device*, std::unique_ptr<Processor>>>& out) { (void)out; }

  Device* model = nullptr;   // the document device: On switch, parameters
};
using ProcessorPtr = std::unique_ptr<Processor>;

// A native Ableton device that Easypants has not rebuilt yet: audio passes through, and
// the device view says so.
class PassThrough : public Processor {
 public:
  explicit PassThrough(std::string why) : why_(std::move(why)) {}
  void process(const TransportInfo&, float*, float*, int, const MidiEvent*, int) override {}
  std::string status() const override { return why_; }
  bool loaded() const override { return false; }

 private:
  std::string why_;
};

// Silence generator for instruments that cannot be loaded.
class SilentInstrument : public Processor {
 public:
  explicit SilentInstrument(std::string why) : why_(std::move(why)) {}
  void process(const TransportInfo&, float* L, float* R, int n, const MidiEvent*, int) override {
    for (int i = 0; i < n; ++i) L[i] = R[i] = 0.f;
  }
  bool instrument() const override { return true; }
  std::string status() const override { return why_; }
  bool loaded() const override { return false; }

 private:
  std::string why_;
};

// Fixed-length stereo delay used for plugin delay compensation and latency-keeping bypass.
class DelayLine {
 public:
  void setDelay(int samples) {
    d_ = samples;
    size_t need = size_t(samples) + 1;
    if (bufL_.size() < need) { bufL_.assign(need, 0.f); bufR_.assign(need, 0.f); w_ = 0; }
  }
  int delay() const { return d_; }
  void process(float* L, float* R, int n) {
    if (d_ <= 0) return;
    size_t sz = bufL_.size();
    for (int i = 0; i < n; ++i) {
      size_t r = (w_ + sz - size_t(d_)) % sz;
      bufL_[w_] = L[i]; bufR_[w_] = R[i];
      L[i] = bufL_[r]; R[i] = bufR_[r];
      w_ = (w_ + 1) % sz;
    }
  }
  void clear() { std::fill(bufL_.begin(), bufL_.end(), 0.f); std::fill(bufR_.begin(), bufR_.end(), 0.f); }

 private:
  int d_ = 0;
  size_t w_ = 0;
  std::vector<float> bufL_, bufR_;
};

}  // namespace tgp
