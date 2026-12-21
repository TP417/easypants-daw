#pragma once
#include <atomic>
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdint>

namespace tgp {

// Optional, bounded master tap. The app prepares storage before opening the
// device. Producer owns sample memory until its release store to finished.
// Even a cancelled request must be acknowledged before reusing its buffer.
class MonitorCapture {
 public:
  enum Status { idle, requested, recording, finished, cancel, cancelled };
  void prepare() { samples.resize(2 * 192000 * 4); }
  bool arm(int frames) {
    if (frames <= 0 || size_t(frames)*2 > samples.size() || status.load() != idle) return false;
    count = 0;
    wanted = frames;
    status.store(requested);
    return true;
  }
  void push(const float* l, const float* r, int n, int64_t start, uint64_t epoch) {
    auto phase = status.load(std::memory_order_acquire);
    if (phase == cancel) { status.store(cancelled); return; }
    if (phase == requested) {
      first = start;
      sourceEpoch = epoch;
      if (!status.compare_exchange_strong(phase, recording)) return;
    } else if (phase != recording) return;
    if (sourceEpoch != epoch || first + count != start) { status.store(cancelled); return; }
    const int take = std::min(n, wanted-count);
    for (int i = 0; i < take; ++i) {
      samples[2*count] = l[i];
      samples[2*count+1] = r[i];
      ++count;
    }
    if (count == wanted) status.store(finished, std::memory_order_release);
  }
  void discard() {
    auto state = status.load();
    while ((state == requested || state == recording) && !status.compare_exchange_weak(state, cancel)) {}
    if (state == finished || state == cancelled) status.store(idle);
  }
  std::atomic<Status> status{idle};
  int count = 0;
  int64_t first = 0;
  uint64_t sourceEpoch = 0;
  std::vector<float> samples;
 private:
  int wanted = 0;
};
}
