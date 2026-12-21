// Simpler (OriginalSimpler), Classic mode: the sample transposed by key, the amplitude
// envelope (attack linear, decay/release exponential towards their levels), velocity to
// volume, transpose/detune, volume and pan, retrigger, a voice limit.
// One-Shot mode: the whole sample region on every note (Trigger) or until note-off (Gate),
// with its linear fade-in from the start and fade-out over the region's last part.
// Not rebuilt yet: Slicing mode, sustain loops, the filter (accepted only off
// or fully open), LFO/envelope modulation, glide, spread, warping. A Simpler using any of
// those is reported and stays silent rather than playing wrong.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <vector>

#include "devices/devices.h"
#include "io/audio_file.h"

namespace tgp {

namespace {

double attrNum(const Device& d, const std::string& k, double def) {
  auto it = d.attrs.find(k);
  if (it == d.attrs.end() || it->second.empty()) return def;
  if (it->second == "true") return 1;
  if (it->second == "false") return 0;
  return std::atof(it->second.c_str());
}

const Param* findParam(const Device& d, const std::string& path) {
  for (auto& p : d.params) if (p->path == path) return p.get();
  return nullptr;
}

double pv(const Param* p, double def) { return p ? double(p->live.load(std::memory_order_relaxed)) : def; }

class Simpler : public Processor {
 public:
  explicit Simpler(Device& d) : d_(d) {
    volume_ = findParam(d, "VolumeAndPan/Volume");
    pan_ = findParam(d, "VolumeAndPan/Panorama");
    velScale_ = findParam(d, "VolumeAndPan/VolumeVelScale");
    transpose_ = findParam(d, "Pitch/TransposeKey");
    fine_ = findParam(d, "Pitch/TransposeFine");
    attack_ = findParam(d, "VolumeAndPan/Envelope/AttackTime");
    attackLevel_ = findParam(d, "VolumeAndPan/Envelope/AttackLevel");
    decay_ = findParam(d, "VolumeAndPan/Envelope/DecayTime");
    sustain_ = findParam(d, "VolumeAndPan/Envelope/SustainLevel");
    release_ = findParam(d, "VolumeAndPan/Envelope/ReleaseTime");
    root_ = attrNum(d, "Sample/RootKey", 60);
    detune_ = attrNum(d, "Sample/Detune", 0);
    keyTrack_ = attrNum(d, "Sample/TuneScale", 100) / 100;
    partGain_ = attrNum(d, "Sample/Volume", 1);
    partPan_ = attrNum(d, "Sample/Panorama", 0);
    retrigger_ = attrNum(d, "Globals/RetriggerMode", 1) > 0.5;
    oneShot_ = attrNum(d, "Globals/PlaybackMode", 0) == 1;
    fadeIn_ = findParam(d, "VolumeAndPan/OneShotEnvelope/FadeInTime");
    fadeOut_ = findParam(d, "VolumeAndPan/OneShotEnvelope/FadeOutTime");
    gate_ = findParam(d, "VolumeAndPan/OneShotEnvelope/SustainMode");
    voices_.resize(size_t(std::clamp(int(attrNum(d, "Globals/NumVoices", 6)), 1, 32)));
  }

  // Why this Simpler cannot be played faithfully (empty = supported).
  static std::string unsupported(const Device& d) {
    if (attrNum(d, "Sample/Parts", 0) < 1) return "no sample";
    if (attrNum(d, "Globals/PlaybackMode", 0) > 1) return "Slicing mode not rebuilt yet";
    if (attrNum(d, "Sample/LoopMode", 0) != 0) return "sustain loop not rebuilt yet";
    const Param* fon = findParam(d, "Filter/IsOn");
    const Param* ff = findParam(d, "Filter/Slot/Value/SimplerFilter/Freq");
    if (fon && fon->value > 0.5 && ff && ff->value < 20000) return "filter not rebuilt yet";
    for (const char* m : {"Pitch/PitchLfoAmount", "VolumeAndPan/VolumeLfoAmount", "Globals/PortamentoMode",
                          "Globals/SpreadAmount", "Pitch/Envelope/Slot/Value/SimplerPitchEnvelope/Amount"}) {
      const Param* p = findParam(d, m);
      if (p && p->value != 0) return std::string(m) + " not rebuilt yet";
    }
    return {};
  }

  void prepare(double sr, int) override {
    sr_ = sr;
    std::string err;
    auto it = d_.attrs.find("Sample/Path");
    AudioPtr a = it != d_.attrs.end() ? decodeFile(it->second, &err) : nullptr;
    if (!a || a->frames() == 0) { status_ = "sample not loaded: " + err; return; }
    // sample positions are in file frames; the sample is played at the engine rate
    double fileRate = a->rate;
    int64_t s0 = int64_t(attrNum(d_, "Sample/SampleStart", 0));
    int64_t s1 = int64_t(attrNum(d_, "Sample/SampleEnd", double(a->frames() - 1)));
    s1 = std::clamp<int64_t>(s1, 0, int64_t(a->frames()) - 1);
    s0 = std::clamp<int64_t>(s0, 0, s1);
    sample_ = int(fileRate) == int(sr) ? a : AudioPtr(resample(*a, int(sr)));
    double k = sr / fileRate;
    start_ = double(s0) * k;
    end_ = std::min(double(s1 + 1) * k, double(sample_->frames()) - 2);
    status_.clear();
  }

  void process(const TransportInfo&, float* L, float* R, int n, const MidiEvent* ev, int nev) override {
    std::fill(L, L + n, 0.f);
    std::fill(R, R + n, 0.f);
    if (!sample_) return;
    int e = 0, s = 0;
    while (s < n) {
      while (e < nev && ev[e].offset <= s) handle(ev[e++]);
      int to = e < nev ? std::clamp(ev[e].offset, s + 1, n) : n;
      render(L, R, s, to);
      s = to;
    }
    while (e < nev) handle(ev[e++]);
  }

  bool instrument() const override { return true; }
  std::string status() const override { return status_; }
  void reset() override {
    for (auto& v : voices_) v = Voice{};
    clock_ = 0;
  }
  double tailSeconds() const override { return oneShot_ ? pv(fadeOut_, 0.1) * 1e-3 : pv(release_, 50) * 1e-3; }

 private:
  enum Stage { Off, Attack, Decay, Sustain, Release };
  struct Voice {
    Stage stage = Off;
    int key = -1;
    double pos = 0, step = 1, env = 0, gain = 1, relCoef = 0, decCoef = 0, attInc = 0, elapsed = 0;
    uint64_t age = 0;
  };

  void handle(const MidiEvent& m) {
    uint8_t st = m.status & 0xF0;
    if (st == 0xB0 && (m.data1 == 123 || m.data1 == 120)) {
      for (auto& v : voices_) if (v.stage != Off) startRelease(v, 5);
    } else if (st == 0x90 && m.data2 > 0) {
      noteOn(m.data1, m.data2);
    } else if (st == 0x80 || (st == 0x90 && m.data2 == 0)) {
      if (oneShot_ && pv(gate_, 0) < 0.5) return;   // Trigger: the note's length doesn't matter
      for (auto& v : voices_)
        if (v.key == m.data1 && v.stage != Off && v.stage != Release)
          startRelease(v, oneShot_ ? pv(fadeOut_, 0.1) : pv(release_, 50));
    }
  }

  void noteOn(int key, int vel) {
    if (retrigger_)
      for (auto& v : voices_) if (v.key == key && v.stage != Off) startRelease(v, 3);
    Voice* v = nullptr;
    for (auto& c : voices_) if (c.stage == Off) { v = &c; break; }
    if (!v) {   // steal the oldest voice
      v = &voices_[0];
      for (auto& c : voices_) if (c.age < v->age) v = &c;
    }
    double semis = (key - root_) * keyTrack_ + pv(transpose_, 0) + (pv(fine_, 0) + detune_) / 100;
    v->key = key;
    v->pos = start_;
    v->step = std::pow(2.0, semis / 12);
    double vs = pv(velScale_, 0);
    v->gain = 1 - vs * (1 - vel / 127.0);
    double a0 = pv(attackLevel_, 0.0003162);
    double att = std::max(0.0, pv(attack_, 0.1)) * 1e-3 * sr_;
    v->env = att < 1 ? 1 : a0;
    v->attInc = att < 1 ? 0 : (1 - a0) / att;
    v->stage = att < 1 ? Decay : Attack;
    v->decCoef = coef(pv(decay_, 600));
    v->age = ++clock_;
    v->elapsed = 0;
    if (oneShot_) { v->env = 1; v->stage = Sustain; }
  }

  // per-sample factor that brings a level 70 dB down over `ms`
  double coef(double ms) const { return std::exp(std::log(0.0003162) / std::max(1.0, ms * 1e-3 * sr_)); }

  void startRelease(Voice& v, double ms) {
    v.stage = Release;
    v.relCoef = coef(ms);
  }

  void render(float* L, float* R, int s0, int s1) {
    const double vol = std::pow(10.0, pv(volume_, 0) / 20) * partGain_;
    const double pan = std::clamp(pv(pan_, 0) + partPan_, -1.0, 1.0);
    const double gl = vol * (pan > 0 ? 1 - pan : 1), gr = vol * (pan < 0 ? 1 + pan : 1);
    const double sus = oneShot_ ? 1 : pv(sustain_, 1);
    const double fin = oneShot_ ? std::max(0.0, pv(fadeIn_, 0)) * 1e-3 * sr_ : 0;
    const double fout = oneShot_ ? std::max(0.0, pv(fadeOut_, 0.1)) * 1e-3 * sr_ : 0;
    const float* sl = sample_->L.data();
    const float* sr = sample_->R.data();
    for (auto& v : voices_) {
      if (v.stage == Off) continue;
      for (int i = s0; i < s1; ++i) {
        switch (v.stage) {
          case Attack:
            v.env += v.attInc;
            if (v.env >= 1) { v.env = 1; v.stage = Decay; }
            break;
          case Decay:
            v.env = sus + (v.env - sus) * v.decCoef;
            if (std::fabs(v.env - sus) < 1e-5) { v.env = sus; v.stage = Sustain; }
            break;
          case Release:
            v.env *= v.relCoef;
            break;
          default: break;
        }
        if (v.pos >= end_ || (v.stage == Release && v.env < 0.0003162)) { v.stage = Off; v.key = -1; break; }
        // cubic Hermite interpolation
        size_t ip = size_t(v.pos);
        double f = v.pos - double(ip);
        size_t im = ip > 0 ? ip - 1 : 0;
        auto herm = [&](const float* x) {
          double y0 = x[im], y1 = x[ip], y2 = x[ip + 1], y3 = x[ip + 2];
          double c1 = 0.5 * (y2 - y0), c2 = y0 - 2.5 * y1 + 2 * y2 - 0.5 * y3, c3 = 0.5 * (y3 - y0) + 1.5 * (y1 - y2);
          return ((c3 * f + c2) * f + c1) * f + y1;
        };
        double g = v.env * v.gain;
        if (oneShot_) {   // linear fades: in from the note's start, out over the region's end
          if (v.elapsed < fin) g *= v.elapsed / fin;
          double left = (end_ - v.pos) / v.step;
          if (left < fout) g *= std::max(0.0, left / fout);
          v.elapsed += 1;
        }
        L[i] += float(herm(sl) * g * gl);
        R[i] += float(herm(sr) * g * gr);
        v.pos += v.step;
      }
    }
  }

  Device& d_;
  const Param *volume_, *pan_, *velScale_, *transpose_, *fine_, *attack_, *attackLevel_, *decay_, *sustain_, *release_;
  const Param *fadeIn_, *fadeOut_, *gate_;
  bool oneShot_ = false;
  double root_ = 60, detune_ = 0, keyTrack_ = 1, partGain_ = 1, partPan_ = 0;
  bool retrigger_ = true;
  double sr_ = 48000, start_ = 0, end_ = 0;
  AudioPtr sample_;
  std::vector<Voice> voices_;
  uint64_t clock_ = 0;
  std::string status_ = "sample not loaded";
};

}  // namespace

ProcessorPtr makeSimpler(Device& d, std::string& why) {
  why = Simpler::unsupported(d);
  if (!why.empty()) return nullptr;
  return std::make_unique<Simpler>(d);
}

}  // namespace tgp
