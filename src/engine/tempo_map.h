// Beats <-> seconds through the Master tempo automation (Live: Bezier/linear segments in
// BPM over beats). Integrated numerically into a table at 1/64-beat resolution.
#pragma once
#include <vector>

#include "model/model.h"

namespace tgp {

class TempoMap {
 public:
  TempoMap() = default;
  TempoMap(const LiveSet& set, double maxBeats);
  double seconds(double beat) const;
  double beat(double seconds) const;
  double tempoAt(double beat) const;
  bool constant() const { return pts_.empty(); }

 private:
  double bpm_ = 120;
  std::vector<AutoPoint> pts_;
  static constexpr double kStep = 1.0 / 64;
  std::vector<double> sec_;   // seconds at beat = i * kStep (beats >= 0)
};

}  // namespace tgp
