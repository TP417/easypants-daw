// EQ Eight (Eq8): eight bands per channel set, Stereo / L-R / M-S modes, Scale, Global Gain.
// Filter types in Live's order: 0 low cut 48 dB, 1 low cut 12 dB, 2 low shelf, 3 bell,
// 4 notch, 5 high shelf, 6 high cut 12 dB, 7 high cut 48 dB.
// Curves are RBJ cookbook biquads; Live's exact curve shapes, Adaptive Q and oversampling
// ("Hi Quality") are to be matched against Live renders.
#include <cmath>
#include <cstdlib>
#include <string>

#include "devices/devices.h"

namespace tgp {

namespace {

struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  double z1[2] = {0, 0}, z2[2] = {0, 0};
  inline float run(int ch, float x) {
    double y = b0 * x + z1[ch];
    z1[ch] = b1 * x - a1 * y + z2[ch];
    z2[ch] = b2 * x - a2 * y;
    return float(y);
  }
  void set(double B0, double B1, double B2, double A0, double A1, double A2) {
    b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
  }
};

void design(Biquad& f, int type, double fs, double fc, double gainDb, double q) {
  fc = std::clamp(fc, 10.0, 0.49 * fs);
  q = std::max(0.1, q);
  double w0 = 2 * M_PI * fc / fs, cw = std::cos(w0), sw = std::sin(w0), alpha = sw / (2 * q);
  double A = std::pow(10.0, gainDb / 40);
  switch (type) {
    case 1:   // high-pass (low cut)
      f.set((1 + cw) / 2, -(1 + cw), (1 + cw) / 2, 1 + alpha, -2 * cw, 1 - alpha);
      break;
    case 6:   // low-pass (high cut)
      f.set((1 - cw) / 2, 1 - cw, (1 - cw) / 2, 1 + alpha, -2 * cw, 1 - alpha);
      break;
    case 2: { // low shelf
      double sa = 2 * std::sqrt(A) * alpha;
      f.set(A * ((A + 1) - (A - 1) * cw + sa), 2 * A * ((A - 1) - (A + 1) * cw), A * ((A + 1) - (A - 1) * cw - sa),
            (A + 1) + (A - 1) * cw + sa, -2 * ((A - 1) + (A + 1) * cw), (A + 1) + (A - 1) * cw - sa);
      break;
    }
    case 5: { // high shelf
      double sa = 2 * std::sqrt(A) * alpha;
      f.set(A * ((A + 1) + (A - 1) * cw + sa), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - sa),
            (A + 1) - (A - 1) * cw + sa, 2 * ((A - 1) - (A + 1) * cw), (A + 1) - (A - 1) * cw - sa);
      break;
    }
    case 4:   // notch
      f.set(1, -2 * cw, 1, 1 + alpha, -2 * cw, 1 - alpha);
      break;
    default:  // 3 bell
      f.set(1 + alpha * A, -2 * cw, 1 - alpha * A, 1 + alpha / A, -2 * cw, 1 - alpha / A);
  }
}

const Param* findP(const Device& d, const std::string& path) {
  for (auto& p : d.params) if (p->path == path) return p.get();
  return nullptr;
}

struct Band {
  const Param *on = nullptr, *mode = nullptr, *freq = nullptr, *gain = nullptr, *q = nullptr;
  Biquad st[4];          // 4 stages for the 48 dB slopes
  int stages = 0;
  float last[5] = {-1, -1, -1, -1, -1};
};

class Eq8 : public Processor {
 public:
  explicit Eq8(Device& d) {
    for (int b = 0; b < 8; ++b)
      for (int s = 0; s < 2; ++s) {
        std::string base = "Bands." + std::to_string(b) + "/Parameter" + (s ? "B" : "A") + "/";
        Band& x = bands_[s][b];
        x.on = findP(d, base + "IsOn");
        x.mode = findP(d, base + "Mode");
        x.freq = findP(d, base + "Freq");
        x.gain = findP(d, base + "Gain");
        x.q = findP(d, base + "Q");
      }
    scale_ = findP(d, "Scale");
    gain_ = findP(d, "GlobalGain");
    auto it = d.attrs.find("Mode");
    chMode_ = it != d.attrs.end() ? std::atoi(it->second.c_str()) : 0;   // 0 stereo, 1 L/R, 2 M/S
  }
  void prepare(double sr, int) override { sr_ = sr; for (auto& s : bands_) for (auto& b : s) b.last[0] = -1; }
  std::string status() const override { return "rebuilt: RBJ curves, not yet matched to Live's (approximation)"; }
  void reset() override {
    for (auto& s : bands_)
      for (auto& b : s)
        for (auto& q : b.st) q.z1[0] = q.z1[1] = q.z2[0] = q.z2[1] = 0;
  }

  void update(Band& b, float scale) {
    float v[5] = {b.on ? b.on->live.load() : 0.f, b.mode ? b.mode->live.load() : 3.f, b.freq ? b.freq->live.load() : 1000.f,
                  b.gain ? b.gain->live.load() * scale : 0.f, b.q ? b.q->live.load() : 0.71f};
    bool same = true;
    for (int i = 0; i < 5; ++i) same &= v[i] == b.last[i];
    if (same) return;
    for (int i = 0; i < 5; ++i) b.last[i] = v[i];
    int mode = int(std::lround(v[1]));
    b.stages = v[0] > 0.5f ? 1 : 0;
    if (!b.stages) return;
    if (mode == 0 || mode == 7) {
      // 8th-order Butterworth sections; Live's resonance raises the last section's Q
      static const double bw[4] = {0.5098, 0.6013, 0.9000, 2.5629};
      b.stages = 4;
      for (int k = 0; k < 4; ++k) design(b.st[k], mode == 0 ? 1 : 6, sr_, v[2], 0, k == 3 ? bw[k] * v[4] / 0.7071 : bw[k]);
    } else {
      design(b.st[0], mode, sr_, v[2], v[3], v[4]);
    }
  }

  void process(const TransportInfo&, float* L, float* R, int n, const MidiEvent*, int) override {
    float scale = scale_ ? scale_->live.load() : 1.f;
    for (auto& s : bands_) for (auto& b : s) update(b, scale);
    float g = gain_ ? std::pow(10.f, gain_->live.load() / 20.f) : 1.f;
    for (int i = 0; i < n; ++i) {
      float a = L[i], c = R[i];
      if (chMode_ == 2) { float m = 0.5f * (a + c), sd = 0.5f * (a - c); a = m; c = sd; }
      for (auto& b : bands_[0]) for (int k = 0; k < b.stages; ++k) a = b.st[k].run(0, a);
      if (chMode_ == 0) { for (auto& b : bands_[0]) for (int k = 0; k < b.stages; ++k) c = b.st[k].run(1, c); }
      else { for (auto& b : bands_[1]) for (int k = 0; k < b.stages; ++k) c = b.st[k].run(1, c); }
      if (chMode_ == 2) { float l = a + c, r = a - c; a = l; c = r; }
      L[i] = a * g;
      R[i] = c * g;
    }
  }

 private:
  Band bands_[2][8];
  const Param *scale_ = nullptr, *gain_ = nullptr;
  int chMode_ = 0;
  double sr_ = 48000;
};

}  // namespace

ProcessorPtr makeEq8(Device& d) { return std::make_unique<Eq8>(d); }

}  // namespace tgp
