#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace easypants {

// Independent prototype DSP. No host/plugin code and no reference-plugin state.
// Configuration can be changed by the host at audio parameter offsets; process()
// is allocation-free. Other threads must synchronize updates with the callback.
class DynamicEqCore {
 public:
  static constexpr int kMaxBands = 8;
  enum class Shape { Bell, LowShelf, HighShelf, LowCut, HighCut, Notch };
  enum class Detector { OwnBand, FreeFilter, External };
  enum class Placement { Stereo, Left, Right, Mid, Side };
  struct Band {
    bool enabled = false;
    Shape shape = Shape::Bell;
    Placement placement = Placement::Stereo;
    double frequencyHz = 1000, q = 1, staticDb = 0;
    double dynamicRangeDb = 0, thresholdDb = -20;
    double attackMs = 5, releaseMs = 100;
    Detector detector = Detector::OwnBand;
    double keyLowHz = 10, keyHighHz = 20000;
  };
  struct Meter { double detectorDb = -120, changeDb = 0; };
  // Dynamic Range moves a band's gain, so it applies to Bell and shelves only. Cuts and the notch
  // have no gain: their detector is not run and their meter stays at 0 dB.
  static bool dynamicShape(Shape s) { return s == Shape::Bell || s == Shape::LowShelf || s == Shape::HighShelf; }

  void prepare(double sampleRate) {
    sampleRate_ = std::clamp(sampleRate, 8000.0, 384000.0);
    smooth_ = std::exp(-1.0 / (.005 * sampleRate_));
    for (auto& s : states_) s = {};
    missingExternalKey_ = false;
  }
  void setBand(int index, Band band) {
    if (index < 0 || index >= kMaxBands) return;
    band.frequencyHz = std::clamp(band.frequencyHz, 10.0, sampleRate_ * .45);
    band.q = std::clamp(band.q, .025, 40.0);
    band.staticDb = std::clamp(band.staticDb, -30.0, 30.0);
    band.dynamicRangeDb = std::clamp(band.dynamicRangeDb, -30.0, 30.0);
    band.thresholdDb = std::clamp(band.thresholdDb, -90.0, 0.0);
    band.attackMs = std::clamp(band.attackMs, .05, 2000.0);
    band.releaseMs = std::clamp(band.releaseMs, .05, 5000.0);
    band.keyLowHz = std::clamp(band.keyLowHz, 10.0, sampleRate_ * .45);
    band.keyHighHz = std::clamp(band.keyHighHz, band.keyLowHz, sampleRate_ * .45);
    auto& state = states_[index];
    if (!state.initialized) {
      state.running = band;
      state.mix = band.enabled ? 1.0 : 0.0;
      state.initialized = true;
    }
    bands_[index] = band;
    // Detector filters are calculated once per configuration change.
    for (int ch = 0; ch < 2; ++ch) {
      state.keyHp[ch].c = design(Shape::LowCut, band.keyLowHz, .707, 0);
      state.keyLp[ch].c = design(Shape::HighCut, band.keyHighHz, .707, 0);
      state.own[ch].c = designBandpass(band.frequencyHz, band.q);
    }
    state.staticCoeff = design(band.shape, band.frequencyHz, band.q, band.staticDb);
  }
  // UI-side probe of one configured band. This is a steady-state response,
  // independent of signal level, placement, or smoothing during playback.
  double responseDb(int index,double hz,bool fullRange=false) const {
    if(index<0 || index>=kMaxBands) return 0;
    const auto& b=bands_[index];
    if(!b.enabled) return 0;
    const auto c=fullRange && dynamicShape(b.shape)
      ? design(b.shape,b.frequencyHz,b.q,b.staticDb+b.dynamicRangeDb) : states_[index].staticCoeff;
    const double angle=2*M_PI*hz/sampleRate_,cs=std::cos(angle),sn=std::sin(angle);
    auto power=[&](double a0,double a1,double a2) {
      double re=(a0+a2)*cs+a1,im=(a0-a2)*sn;
      return std::max(1.e-30,re*re+im*im);
    };
    return 10*std::log10(power(c.b0,c.b1,c.b2)/power(1,c.a1,c.a2));
  }
  // Samples until the impulse response of the enabled bands has decayed by 120 dB, taking the
  // gain each band can reach (static, and static plus Dynamic Range). For a host's tail report.
  int64_t tailSamples() const {
    double worst = 0;
    for (const Band& band : bands_) {
      if (!band.enabled) continue;
      for (double gain : {band.staticDb, band.staticDb + (dynamicShape(band.shape) ? band.dynamicRangeDb : 0)})
        worst = std::max(worst, decaySamples(design(band.shape, band.frequencyHz, band.q, gain)));
    }
    return int64_t(std::min(worst, 60 * sampleRate_));
  }
  Band band(int index) const { return bands_.at(index); }
  Meter meter(int index) const { return states_.at(index).meter; }
  bool missingExternalKey() const { return missingExternalKey_; }
  void clearMissingExternalKey() { missingExternalKey_ = false; }

  void process(float* left, float* right, int count,
               const float* keyLeft = nullptr, const float* keyRight = nullptr) {
    for (int i = 0; i < count; ++i) {
      double l = left[i], r = right[i];
      // Detectors see the unprocessed input, so band order cannot alter a key.
      const double inL = l, inR = r;
      const bool hasKey = keyLeft && keyRight;
      for (int b = 0; b < kMaxBands; ++b) {
        const Band& band = bands_[b];
        auto& state = states_[b];
        if (!band.enabled && state.mix <= 0) continue;
        const double smooth = smooth_;
        auto glide = [smooth](double& value, double target) {
          value = target + smooth * (value - target);
          if (std::abs(value - target) < 1e-7) value = target;
        };
        Band& run = state.running;
        glide(run.frequencyHz, band.frequencyHz);
        glide(run.q, band.q);
        glide(run.staticDb, band.staticDb);
        glide(run.dynamicRangeDb, band.dynamicRangeDb);
        glide(run.thresholdDb, band.thresholdDb);
        glide(run.attackMs, band.attackMs);
        glide(run.releaseMs, band.releaseMs);
        state.mix = std::clamp(state.mix + (band.enabled ? 1.0 : -1.0) / 256.0, 0.0, 1.0);
        double change = 0;
        if (run.dynamicRangeDb != 0 && dynamicShape(band.shape)) {
          // The detector listens to what the band processes: one channel, the mid or side
          // signal, or both channels linked (the louder one) for Stereo. An external key is
          // linked across its two channels, so a mono key on either side works.
          auto detect = [&](int ch, double x) {
            return band.detector == Detector::OwnBand ? state.own[ch].tick(x)
                                                      : state.keyLp[ch].tick(state.keyHp[ch].tick(x));
          };
          double level = 0;
          bool keyed = true;
          if (band.detector == Detector::External) {
            if (!hasKey) { missingExternalKey_ = true; keyed = false; }
            else level = std::max(std::abs(detect(0, keyLeft[i])), std::abs(detect(1, keyRight[i])));
          } else {
            switch (band.placement) {
              case Placement::Stereo: level = std::max(std::abs(detect(0, inL)), std::abs(detect(1, inR))); break;
              case Placement::Left: level = std::abs(detect(0, inL)); break;
              case Placement::Right: level = std::abs(detect(0, inR)); break;
              case Placement::Mid: level = std::abs(detect(0, .5 * (inL + inR))); break;
              case Placement::Side: level = std::abs(detect(0, .5 * (inL - inR))); break;
            }
          }
          if (keyed) {
            const double timeMs = level > state.envelope ? run.attackMs : run.releaseMs;
            const double a = std::exp(-1000.0 / (sampleRate_ * timeMs));
            state.envelope = a * state.envelope + (1 - a) * level;
            state.meter.detectorDb = 20 * std::log10(std::max(state.envelope, 1e-6));
            const double amount = std::clamp((state.meter.detectorDb - run.thresholdDb) / 12.0, 0.0, 1.0);
            change = run.dynamicRangeDb * amount;
          }
        }
        state.meter.changeDb = change;
        const double gain = run.staticDb + change;
        // Coefficients vary continuously with the detector. This prototype favors
        // smoothness and correctness over CPU; production needs a CPU budget pass.
        auto c = (run.dynamicRangeDb == 0 || !dynamicShape(band.shape)) && run.staticDb == band.staticDb &&
                         run.frequencyHz == band.frequencyHz && run.q == band.q
                     ? state.staticCoeff : design(band.shape, run.frequencyHz, run.q, gain);
        state.left.c = state.right.c = c;
        const double dryL = l, dryR = r;
        if (band.placement == Placement::Mid || band.placement == Placement::Side) {
          double mid = (l + r) * .5, side = (l - r) * .5;
          if (band.placement == Placement::Mid) mid = state.left.tick(mid);
          else side = state.right.tick(side);
          l = mid + side; r = mid - side;
        } else {
          if (band.placement != Placement::Right) l = state.left.tick(l);
          if (band.placement != Placement::Left) r = state.right.tick(r);
        }
        l = dryL + state.mix * (l - dryL);
        r = dryR + state.mix * (r - dryR);
      }
      left[i] = float(l); right[i] = float(r);
    }
  }

 private:
  struct Coeff { double b0=1,b1=0,b2=0,a1=0,a2=0; };
  struct Filter {
    Coeff c;
    double z1=0,z2=0;
    double tick(double x) {
      const double y = c.b0*x + z1;
      z1 = c.b1*x - c.a1*y + z2;
      z2 = c.b2*x - c.a2*y;
      return y;
    }
  };
  struct State {
    Filter left,right,keyHp[2],keyLp[2],own[2];
    Coeff staticCoeff;
    Band running;
    double envelope=0;
    double mix=0;
    bool initialized=false;
    Meter meter;
  };
  // Samples for a section's impulse response to fall 120 dB, from its pole radius.
  static double decaySamples(const Coeff& c) {
    const double disc = c.a1 * c.a1 - 4 * c.a2;
    double radius = 0;
    if (disc < 0) radius = std::sqrt(c.a2);
    else {
      const double root = std::sqrt(disc);
      radius = std::max(std::abs(-c.a1 + root), std::abs(-c.a1 - root)) / 2;
    }
    if (radius <= 1e-9) return 3;
    if (radius >= 1) return 1e12;
    return std::log(1e-6) / std::log(radius) + 3;
  }
  Coeff normal(double b0,double b1,double b2,double a0,double a1,double a2) const {
    return {b0/a0,b1/a0,b2/a0,a1/a0,a2/a0};
  }
  Coeff designBandpass(double f,double q) const {
    const double w=2*M_PI*f/sampleRate_, cs=std::cos(w), sn=std::sin(w), a=sn/(2*q);
    return normal(a,0,-a,1+a,-2*cs,1-a);
  }
  Coeff design(Shape shape,double f,double q,double gainDb) const {
    const double w=2*M_PI*f/sampleRate_, cs=std::cos(w), sn=std::sin(w);
    const double a=sn/(2*q), A=std::pow(10.0,gainDb/40.0);
    switch (shape) {
      case Shape::Bell:
        return normal(1+a*A,-2*cs,1-a*A,1+a/A,-2*cs,1-a/A);
      case Shape::LowCut:
        return normal((1+cs)/2,-(1+cs),(1+cs)/2,1+a,-2*cs,1-a);
      case Shape::HighCut:
        return normal((1-cs)/2,1-cs,(1-cs)/2,1+a,-2*cs,1-a);
      case Shape::Notch:
        return normal(1,-2*cs,1,1+a,-2*cs,1-a);
      case Shape::LowShelf:
      case Shape::HighShelf: {
        const double root=std::sqrt(A), t=2*root*a;
        if (shape == Shape::LowShelf)
          return normal(A*((A+1)-(A-1)*cs+t),2*A*((A-1)-(A+1)*cs),A*((A+1)-(A-1)*cs-t),
                        (A+1)+(A-1)*cs+t,-2*((A-1)+(A+1)*cs),(A+1)+(A-1)*cs-t);
        return normal(A*((A+1)+(A-1)*cs+t),-2*A*((A-1)+(A+1)*cs),A*((A+1)+(A-1)*cs-t),
                      (A+1)-(A-1)*cs+t,2*((A-1)-(A+1)*cs),(A+1)-(A-1)*cs-t);
      }
    }
    return {};
  }
  double sampleRate_=48000, smooth_=std::exp(-1.0 / (.005 * 48000));
  std::array<Band,kMaxBands> bands_{};
  std::array<State,kMaxBands> states_{};
  bool missingExternalKey_=false;
};

} // namespace easypants
