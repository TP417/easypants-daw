// Dynamic EQ Pro parameter schema: the one mapping between host-normalised values (0..1) and the core's
// physical units. Shared by the VST3 wrapper and the verification tools, so they cannot drift apart.
// Parameter IDs are band * kPerBand + slot and never change (Sets saved with 0.0.1 depend on them).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

#include "dsp/dynamic_eq_core.h"

namespace easypants::dynamic_eq {

using Core = DynamicEqCore;
constexpr int kPerBand = 13, kParams = Core::kMaxBands * kPerBand;
enum Slot { Enabled, Shape, Frequency, Q, StaticGain, DynamicRange, Threshold, Attack, Release, Detector, KeyLow, KeyHigh, Placement };
constexpr int kStateVersion = 1;   // getState/setState: int32 version, then kParams normalised doubles

inline const char* slotName(int slot) {
  static const char* names[kPerBand] = {"Enabled", "Shape", "Frequency", "Q", "Static Gain", "Dynamic Range", "Threshold",
                                        "Attack", "Release", "Detector", "Key Low", "Key High", "Placement"};
  return names[slot];
}
inline const char* slotUnit(int slot) {
  if (slot == Frequency || slot == KeyLow || slot == KeyHigh) return "Hz";
  if (slot == StaticGain || slot == DynamicRange || slot == Threshold) return "dB";
  if (slot == Attack || slot == Release) return "ms";
  return "";
}
inline double clamp01(double x) { return std::clamp(x, 0.0, 1.0); }
inline double logHz(double v) { return 10 * std::pow(3000.0, clamp01(v)); }   // 10 Hz..30 kHz
inline double invHz(double hz) { return clamp01(std::log(std::max(10.0, hz) / 10) / std::log(3000.0)); }

// Normalised -> physical value for the continuous slots (list slots return the normalised value).
inline double toPlain(int slot, double v) {
  switch (slot) {
    case Frequency: case KeyLow: case KeyHigh: return logHz(v);
    case Q: return .025 * std::pow(1600., v);
    case StaticGain: case DynamicRange: return 60 * v - 30;
    case Threshold: return 90 * v - 90;
    case Attack: return .05 + 200 * v;
    case Release: return .05 + 2000 * v;
    default: return v;
  }
}
inline double toNormalized(int slot, double plain) {
  switch (slot) {
    case Frequency: case KeyLow: case KeyHigh: return invHz(plain);
    case Q: return clamp01(std::log(std::max(.025, plain) / .025) / std::log(1600.));
    case StaticGain: case DynamicRange: return clamp01((plain + 30) / 60);
    case Threshold: return clamp01((plain + 90) / 90);
    case Attack: return clamp01((plain - .05) / 200);
    case Release: return clamp01((plain - .05) / 2000);
    default: return clamp01(plain);
  }
}
// Number of entries of a list slot (0 for continuous slots).
inline int listCount(int slot) {
  switch (slot) {
    case Enabled: return 2;
    case Shape: return 6;
    case Detector: return 3;
    case Placement: return 5;
    default: return 0;
  }
}

inline std::array<double, kParams> defaults() {
  std::array<double, kParams> v{};
  for (int b = 0; b < Core::kMaxBands; ++b) {
    const int o = b * kPerBand;
    v[o + Frequency] = invHz(1000); v[o + Q] = .5;
    v[o + StaticGain] = .5; v[o + DynamicRange] = .5; v[o + Threshold] = 70. / 90.;
    v[o + Attack] = 5. / 200.; v[o + Release] = 100. / 2000.;
    v[o + KeyLow] = invHz(10); v[o + KeyHigh] = invHz(20000);
  }
  return v;
}

inline Core::Band decode(const std::array<double, kParams>& v, int b) {
  const int o = b * kPerBand;
  Core::Band x;
  x.enabled = v[o + Enabled] >= .5;
  x.shape = Core::Shape(std::min(5, int(std::lround(v[o + Shape] * 5))));
  x.frequencyHz = toPlain(Frequency, v[o + Frequency]);
  x.q = toPlain(Q, v[o + Q]);
  x.staticDb = toPlain(StaticGain, v[o + StaticGain]);
  x.dynamicRangeDb = toPlain(DynamicRange, v[o + DynamicRange]);
  x.thresholdDb = toPlain(Threshold, v[o + Threshold]);
  x.attackMs = toPlain(Attack, v[o + Attack]);
  x.releaseMs = toPlain(Release, v[o + Release]);
  x.detector = Core::Detector(std::min(2, int(std::lround(v[o + Detector] * 2))));
  x.keyLowHz = toPlain(KeyLow, v[o + KeyLow]);
  x.keyHighHz = toPlain(KeyHigh, v[o + KeyHigh]);
  x.placement = Core::Placement(std::min(4, int(std::lround(v[o + Placement] * 4))));
  return x;
}

}  // namespace easypants::dynamic_eq
