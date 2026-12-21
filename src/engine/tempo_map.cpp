#include "engine/tempo_map.h"

#include <algorithm>
#include <cmath>

namespace tgp {

TempoMap::TempoMap(const LiveSet& set, double maxBeats) : bpm_(set.tempo) {
  if (set.master && set.master->mixer.tempo && set.master->mixer.tempo->automation.size() > 1)
    pts_ = set.master->mixer.tempo->automation;
  if (pts_.empty()) return;
  size_t n = size_t(std::ceil(std::max(maxBeats, 16.0) / kStep)) + 2;
  sec_.resize(n);
  double s = 0;
  sec_[0] = 0;
  for (size_t i = 1; i < n; ++i) {
    // midpoint rule on 60/bpm
    double b = (i - 0.5) * kStep;
    s += 60.0 / std::max(1.0, tempoAt(b)) * kStep;
    sec_[i] = s;
  }
}

double TempoMap::tempoAt(double b) const {
  if (pts_.empty()) return bpm_;
  return evalAutomation(pts_, b, bpm_);
}

double TempoMap::seconds(double b) const {
  if (pts_.empty()) return b * 60.0 / bpm_;
  if (b <= 0) return b * 60.0 / std::max(1.0, tempoAt(0));
  double x = b / kStep;
  size_t i = size_t(x);
  if (i + 1 >= sec_.size()) {
    double last = (sec_.size() - 1) * kStep;
    return sec_.back() + (b - last) * 60.0 / std::max(1.0, tempoAt(last));
  }
  double f = x - double(i);
  return sec_[i] + f * (sec_[i + 1] - sec_[i]);
}

double TempoMap::beat(double s) const {
  if (pts_.empty()) return s * bpm_ / 60.0;
  if (s <= 0) return s * std::max(1.0, tempoAt(0)) / 60.0;
  auto it = std::upper_bound(sec_.begin(), sec_.end(), s);
  if (it == sec_.end()) {
    double last = (sec_.size() - 1) * kStep;
    return last + (s - sec_.back()) * std::max(1.0, tempoAt(last)) / 60.0;
  }
  size_t i = size_t(it - sec_.begin()) - 1;
  double f = (s - sec_[i]) / std::max(1e-12, sec_[i + 1] - sec_[i]);
  return (double(i) + f) * kStep;
}

}  // namespace tgp
