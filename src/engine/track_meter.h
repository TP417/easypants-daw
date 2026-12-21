#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace tgp {

// Per-track SPSC, independent of the mixer's peak hold. Single writer on the
// device thread, single reader on the app thread. Times refer to the source
// timeline, after subtracting this track's latency. Drop on a stalled UI.
class TrackMeter {
 public:
  struct Frame {
    int64_t at = 0;
    uint64_t epoch = 0;
    float left = 0, right = 0;
    bool routed = false;
  };
  void prepare(double rate) { window_ = int(std::lround(.045 * rate)); }
  void push(const float* l, const float* r, int n, int64_t start, uint64_t epoch, bool routed) {
    if (epoch != epoch_ || start != next_) {
      count_ = 0;
      l2_ = r2_ = 0;
      epoch_ = epoch;
    }
    next_ = start + n;
    for (int i = 0; i < n; ++i) {
      l2_ += double(l[i]) * l[i];
      r2_ += double(r[i]) * r[i];
      if (++count_ != window_) continue;
      auto w = write_.load(std::memory_order_relaxed);
      auto next = (w + 1) % queue_.size();
      if (next != read_.load(std::memory_order_acquire)) {
        queue_[w] = {start + i + 1 - window_ / 2, epoch,
                     float(std::sqrt(l2_ / count_)), float(std::sqrt(r2_ / count_)), routed};
        write_.store(next, std::memory_order_release);
      }
      count_ = 0;
      l2_ = r2_ = 0;
    }
  }

  Frame read(int64_t heard, uint64_t epoch, bool playing) {
    auto r = read_.load(std::memory_order_relaxed);
    const auto end = write_.load(std::memory_order_acquire);
    while (r != end) {
      auto f = queue_[r];
      if (f.epoch > epoch || (playing && f.epoch == epoch && f.at > heard)) break;
      if (playing && f.epoch == epoch) last_ = f;
      r = (r + 1) % queue_.size();
    }
    read_.store(r, std::memory_order_release);
    if (!playing || last_.epoch != epoch || heard < last_.at || heard - last_.at > 3 * window_) last_ = {};
    return last_;
  }

 private:
  std::array<Frame, 64> queue_{};
  std::atomic<size_t> read_{0}, write_{0};
  int window_ = 2160, count_ = 0;
  double l2_ = 0, r2_ = 0;
  uint64_t epoch_ = 0;
  int64_t next_ = 0;
  Frame last_;
};
}  // namespace tgp
