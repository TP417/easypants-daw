#include "model/model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace tgp {

uint64_t newUid() {
  static std::atomic<uint64_t> next{1};
  return next.fetch_add(1);
}

std::string fourcc(uint32_t v) {
  char s[5] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v), 0};
  for (int i = 0; i < 4; ++i)
    if (s[i] < 32 || s[i] > 126) s[i] = '?';
  return s;
}

double ampToDb(double a) { return a <= 1e-9 ? -180.0 : 20.0 * std::log10(a); }
double dbToAmp(double db) { return db <= -179.0 ? 0.0 : std::pow(10.0, db / 20.0); }

std::string PluginRef::key() const {
  char buf[96];
  switch (format) {
    case DeviceKind::AU:
      return "AU:" + fourcc(auType) + ":" + fourcc(auSubType) + ":" + fourcc(auManufacturer);
    case DeviceKind::VST3: {
      std::string s = "VST3:";
      for (auto b : vst3Uid) { std::snprintf(buf, sizeof buf, "%02X", b); s += buf; }
      return s;
    }
    case DeviceKind::VST2:
      std::snprintf(buf, sizeof buf, "VST2:%08X:", uint32_t(vst2UniqueId));
      return buf + name;
    case DeviceKind::CLAP:
      return "CLAP:" + clapId;
    default:
      return "?:" + name;
  }
}

// Live 11 curved automation: each segment may carry two Bezier control points in the
// segment's normalised (time, value) square. The exact evaluation Live uses is open
// to further testing; this is the standard cubic Bezier, solved for x.
static double bezierY(double x, double c1x, double c1y, double c2x, double c2y) {
  double lo = 0, hi = 1, t = x;
  for (int i = 0; i < 24; ++i) {
    t = 0.5 * (lo + hi);
    double u = 1 - t;
    double bx = 3 * u * u * t * c1x + 3 * u * t * t * c2x + t * t * t;
    (bx < x ? lo : hi) = t;
  }
  double u = 1 - t;
  return 3 * u * u * t * c1y + 3 * u * t * t * c2y + t * t * t;
}

double evalAutomation(const std::vector<AutoPoint>& pts, double beat, double fallback) {
  if (pts.empty()) return fallback;
  if (beat <= pts.front().time) return pts.front().value;
  auto it = std::upper_bound(pts.begin(), pts.end(), beat,
                             [](double b, const AutoPoint& p) { return b < p.time; });
  if (it == pts.end()) return pts.back().value;
  const AutoPoint& b = *it;
  const AutoPoint& a = *(it - 1);
  double span = b.time - a.time;
  if (span <= 1e-12) return b.value;
  double x = (beat - a.time) / span;
  double y = a.curved ? bezierY(x, a.c1x, a.c1y, a.c2x, a.c2y) : x;
  return a.value + (b.value - a.value) * y;
}

// On/off and list values don't ramp in Live: each point holds until the next one.
double evalAutomationHeld(const std::vector<AutoPoint>& pts, double beat, double fallback) {
  if (pts.empty()) return fallback;
  if (beat <= pts.front().time) return pts.front().value;
  auto it = std::upper_bound(pts.begin(), pts.end(), beat,
                             [](double b, const AutoPoint& p) { return b < p.time; });
  return (it - 1)->value;
}

std::string deviceClassNameImpl(const std::string& cls);   // devices/native.cpp
std::string deviceClassName(const std::string& cls) {
  if (cls == "AudioEffectGroupDevice") return "Audio Effect Rack";
  if (cls == "InstrumentGroupDevice") return "Instrument Rack";
  if (cls == "DrumGroupDevice") return "Drum Rack";
  if (cls == "MidiEffectGroupDevice") return "MIDI Effect Rack";
  return deviceClassNameImpl(cls);
}

TrackPtr LiveSet::findTrack(int id) const {
  for (auto& t : tracks) if (t->id == id) return t;
  for (auto& t : returns) if (t->id == id) return t;
  return nullptr;
}

static void collectDevice(Device& d, std::vector<Param*>& out) {
  if (d.on) out.push_back(d.on.get());
  for (auto& p : d.params) out.push_back(p.get());
  for (auto& c : d.chains) {
    for (auto* p : {c->volume.get(), c->pan.get(), c->speaker.get(), c->solo.get()}) if (p) out.push_back(p);
    for (auto& dd : c->devices) collectDevice(*dd, out);
  }
}

std::vector<Param*> LiveSet::allParams() {
  std::vector<Param*> out;
  auto addTrack = [&](Track& t) {
    for (auto* p : {t.mixer.volume.get(), t.mixer.pan.get(), t.mixer.speaker.get(), t.mixer.solo.get(),
                    t.mixer.tempo.get(), t.mixer.timeSignature.get()})
      if (p) out.push_back(p);
    for (auto& s : t.mixer.sends) out.push_back(s.get());
    for (auto& d : t.devices) collectDevice(*d, out);
  };
  for (auto& t : tracks) addTrack(*t);
  for (auto& t : returns) addTrack(*t);
  if (master) addTrack(*master);
  return out;
}

void LiveSet::syncLiveToSaved() {
  for (Param* p : allParams()) p->reset();
}

}  // namespace tgp
