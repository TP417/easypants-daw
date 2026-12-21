#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>
#include <thread>

#include "io/paths.h"
#include "plugins/plugin_test.h"

namespace tgp {

// Collect saved states of a plugin from a Set (first device matching the plugin identity)
void findPluginStates(const std::vector<DevicePtr>& devs, const PluginInfo& info, std::vector<const Device*>& out) {
  for (auto& d : devs) {
    if ((d->kind == DeviceKind::AU && info.format == "AU" && d->plugin.auSubType == info.auSubType &&
         d->plugin.auManufacturer == info.auManufacturer) ||
        (d->kind == DeviceKind::VST3 && info.format == "VST3" && d->plugin.vst3Uid == info.vst3Uid))
      out.push_back(d.get());
    for (auto& c : d->chains) findPluginStates(c->devices, info, out);
  }
}

static double rms(const std::vector<float>& x) {
  double s = 0;
  for (float v : x) s += double(v) * v;
  return std::sqrt(s / std::max<size_t>(1, x.size()));
}

const char* volatile testStage = "";
double testHoldSeconds = 0;

TestResult testPlugin(const PluginInfo& info, const Device* saved, bool openEditor) {
  TestResult r;
  testStage = "instantiate";
  r.name = info.vendor + " " + info.name;
  r.format = info.format;
  using clk = std::chrono::steady_clock;
  std::string err;
  auto t0 = clk::now();
  PluginPtr p = PluginHost::get().create(info, err);
  r.instantiateMs = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
  if (!p) { r.verdict = "FAIL"; r.detail = "instantiate: " + err; return r; }
  r.oop = p->outOfProcess();
  if (saved) {
    testStage = "restore the Set's state";
    std::string serr;
    r.stateRestored = p->setState(saved->state, saved->state2, serr);
    if (!r.stateRestored) r.detail += "state: " + serr + "; ";
  }
  const double sr = 48000;
  const int block = 512;
  testStage = "prepare";
  t0 = clk::now();
  if (!p->prepare(sr, block, err)) { r.verdict = "FAIL"; r.detail += "prepare: " + err; return r; }
  r.prepareMs = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
  r.latency = p->latency();
  r.params = p->numParams();
  // 3 s of band-limited noise at -18 dBFS (instruments: 2 s of warm-up - many load their
  // sounds asynchronously after instantiation - then a C major chord for 2 s)
  bool inst = info.category == "instrument";
  const int warm = inst ? int(sr * 2) : 0;
  const int total = int(sr * 3) + warm;
  const size_t tsz = size_t(total);
  std::vector<float> inL(tsz), inR(tsz), outL(tsz), outR(tsz);
  std::mt19937 rng(7);
  std::normal_distribution<float> nd(0.f, 0.125f);
  float lpL = 0, lpR = 0;   // independent channels: stereo and M/S processing must show
  for (int i = 0; i < total; ++i) {
    lpL += 0.3f * (nd(rng) - lpL);
    lpR += 0.3f * (nd(rng) - lpR);
    inL[size_t(i)] = inst ? 0.f : lpL;
    inR[size_t(i)] = inst ? 0.f : lpR;
  }
  TransportInfo ti;
  ti.sampleRate = sr;
  ti.blockSize = block;
  ti.playing = true;
  ti.tempo = 120;
  double procSec = 0;
  int processed = 0;
  testStage = "process";
  // one pass over inL/inR into outL/outR; instruments get the chord after `warmup` samples
  // Instruments load their sounds on their own threads, in real time: the warm-up before
  // the chord is played at real-time pace, the rest as fast as the plugin goes.
  auto play = [&](int warmup, int length) {
    auto start = clk::now();
    for (int pos = 0; pos < length; pos += block) {
      if (inst && pos < warmup) std::this_thread::sleep_until(start + std::chrono::duration<double>(pos / sr));
      int n = std::min(block, length - pos);
      std::vector<MidiEvent> ev;
      if (inst && pos <= warmup && pos + n > warmup) for (int k : {60, 64, 67}) ev.push_back({warmup - pos, 0x90, uint8_t(k), 100});
      int off = warmup + int(sr * 2);
      if (inst && pos <= off && pos + n > off) for (int k : {60, 64, 67}) ev.push_back({off - pos, 0x80, uint8_t(k), 64});
      std::memcpy(&outL[size_t(pos)], &inL[size_t(pos)], size_t(n) * 4);
      std::memcpy(&outR[size_t(pos)], &inR[size_t(pos)], size_t(n) * 4);
      ti.songSample = processed + pos;
      ti.beat = ti.songSample / sr * 2;
      auto a = clk::now();
      p->process(ti, &outL[size_t(pos)], &outR[size_t(pos)], n, ev.data(), int(ev.size()));
      procSec += std::chrono::duration<double>(clk::now() - a).count();
    }
    processed += length;
  };
  play(warm, total);
  if (inst && rms(outL) < 1e-5) {
    // some instruments are still loading their sounds: 6 s more (real time), then again
    const int warm2 = int(sr * 6), total2 = warm2 + int(sr * 3);
    for (auto* v : {&inL, &inR}) v->assign(size_t(total2), 0.f);
    outL.assign(size_t(total2), 0.f);
    outR.assign(size_t(total2), 0.f);
    play(warm2, total2);
    if (rms(outL) >= 1e-5) r.detail += "sound only on a second chord, after 8 s of loading; ";
  }
  r.processXRealtime = (double(processed) / sr) / std::max(1e-9, procSec);
  bool finite = true;
  for (float v : outL) finite &= std::isfinite(v);
  r.inRms = rms(inL);
  r.outRms = rms(outL);
  std::vector<float> d(outL.size());
  for (size_t i = 0; i < d.size(); ++i) d[i] = outL[i] - inL[i];
  r.diffDb = 20 * std::log10(std::max(1e-12, rms(d)) / std::max(1e-12, r.inRms));
  // An effect whose output is its input (as is, or delayed by its latency) is either
  // transparent at its defaults (a flat EQ) or not processing at all (unauthorised,
  // disabled, no DSP for it). Move its parameters one at a time - not bypass switches,
  // which only give back the delayed input - until the output changes.
  auto isDry = [&](const float* out, const float* in, int n) {
    for (int lag : {0, p->latency()}) {
      if (lag < 0 || lag >= n / 2) continue;
      double e = 0, ref = 0;
      for (int k = lag; k < n; ++k) {
        double dv = double(out[k]) - in[k - lag];
        e += dv * dv;
        ref += double(in[k - lag]) * in[k - lag];
      }
      if (ref > 0 && 10 * std::log10(std::max(1e-30, e / ref)) < -80) return true;
    }
    return false;
  };
  bool inert = false;
  int tried = 0;
  if (!inst && r.outRms > 1e-6 && isDry(outL.data(), inL.data(), total)) {
    testStage = "parameter response";
    const int len = int(sr / 4);
    const size_t lsz = size_t(len);
    std::vector<float> tl(lsz), tr(lsz);
    // A change made on this thread reaches an out-of-process plugin asynchronously, and
    // offline processing is far faster than real time: give it a moment first.
    const auto settle = std::chrono::milliseconds(p->outOfProcess() ? 200 : 10);
    auto changed = [&] {   // play 2 x 0.25 s (a change may take a few blocks to arrive)
      std::this_thread::sleep_for(settle);
      for (int rep = 0; rep < 2; ++rep) {
        std::memcpy(tl.data(), inL.data(), lsz * 4);
        std::memcpy(tr.data(), inR.data(), lsz * 4);
        for (int pos = 0; pos < len; pos += block) {
          int n = std::min(block, len - pos);
          ti.songSample = processed;
          ti.beat = processed / sr * 2;
          p->process(ti, &tl[size_t(pos)], &tr[size_t(pos)], n, nullptr, 0);
          processed += n;
        }
      }
      // left channel only: a mono plugin's right output is a copy of its left
      return !isDry(tl.data(), inL.data(), len);
    };
    std::vector<int> movable;   // everything but bypass switches
    for (int i = 0; i < p->numParams(); ++i) {
      std::string nm = p->paramName(i);
      std::transform(nm.begin(), nm.end(), nm.begin(), ::tolower);
      if (nm.find("bypass") == std::string::npos) movable.push_back(i);
    }
    std::string reacted;
    for (int i : movable) {   // one at a time: names the parameter that does something
      if (tried >= 48) break;
      ++tried;
      float old = p->paramValue(i);
      p->setParamValue(i, old < 0.5f ? 1.f : 0.f);
      bool ch = changed();
      p->setParamValue(i, old);
      if (ch) { reacted = "'" + p->paramName(i) + "'"; break; }
    }
    if (reacted.empty() && !movable.empty()) {
      // some need several at once (an EQ band must be on *and* have gain): all at random
      std::vector<float> old;
      for (int i : movable) old.push_back(p->paramValue(i));
      std::uniform_real_distribution<float> u(0.f, 1.f);
      for (int round = 0; round < 3 && reacted.empty(); ++round) {
        for (int i : movable) p->setParamValue(i, u(rng));
        if (changed()) reacted = "its parameters together";
      }
      for (size_t k = 0; k < movable.size(); ++k) p->setParamValue(movable[k], old[k]);
    }
    if (!reacted.empty()) r.detail += "transparent at its defaults, responds to " + reacted + "; ";
    else inert = true;
  }
  testStage = "state round-trip";
  std::vector<uint8_t> a, b;
  if (p->getState(a, b)) {
    r.stateCaptured = !a.empty() || !b.empty();
    std::string serr;
    r.stateRoundTrip = p->setState(a, b, serr);
    if (!r.stateRoundTrip) r.detail += "state not restored: " + serr + "; ";
  }
  if (openEditor && p->hasEditor()) {
    testStage = "editor";
    p->openEditor(info.name);
    auto until = clk::now() + std::chrono::seconds(3);
    while (clk::now() < until) {
      @autoreleasepool {
        NSEvent* ev = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.05]
                                            inMode:NSDefaultRunLoopMode dequeue:YES];
        if (ev) [NSApp sendEvent:ev];
      }
    }
    r.detail += p->editorOpen() ? "editor opened; " : "editor did not open; ";
    p->closeEditor();
  }
  if (!finite) { r.verdict = "FAIL"; r.detail += "non-finite output"; }
  else if (p->renderErrors() > 0) { r.verdict = "FAIL"; r.detail += std::to_string(p->renderErrors()) + " render errors"; }
  // recall: a plugin whose state cannot be captured and restored cannot pass, whatever it sounds like
  else if (saved && !r.stateRestored) { r.verdict = "FAIL"; r.detail += "the Set's saved state was not restored"; }
  else if (!r.stateCaptured) { r.verdict = "FAIL"; r.detail += "no state captured (recall impossible)"; }
  else if (!r.stateRoundTrip) { r.verdict = "FAIL"; r.detail += "state round-trip failed"; }
  else if (inst && r.outRms < 1e-5) { r.verdict = "WARN"; r.detail += "instrument produced no sound for a chord"; }
  else if (!inst && r.outRms < 1e-6) { r.verdict = "WARN"; r.detail += "silent output"; }
  else if (inert) {
    r.verdict = "WARN";
    r.detail += isUadDsp(info) ? "not processing: the output is the input whatever its parameters: not authorised, or no DSP for it"
                               : "passes audio unchanged whatever its parameters: an analyser or utility, or not processing";
  }
  else r.verdict = "PASS";
  if (testHoldSeconds > 0) {
    testStage = "hold";
    std::this_thread::sleep_for(std::chrono::duration<double>(testHoldSeconds));
  }
  testStage = "tear down";
  p.reset();   // tear down before the next plugin (UAD DSP is limited)
  testStage = "after the test (process exit)";
  return r;
}


// Names of controls that are performance gestures, views, triggers or placeholders rather
// than part of a patch (Arturia exposes many without flagging them).
static bool performanceControl(std::string nm) {
  std::transform(nm.begin(), nm.end(), nm.begin(), ::tolower);
  for (const char* w : {"bypass", "pitch bend", "pitchbend", "mod wheel", "modwheel", "aftertouch", "sustain", "hold", "unassigned",
                        "deprecated", "view", "panel", "page", "tab", "select", "timeout", "trigger", "reset", "random", "reduction",
                        "meter", "midi", "learn", "preset", "program", "on/off", " on", " off", "sequencer", "arp", "macro", "expression",
                        "breath", "velocity", "note", "playing", "link", "sync", "bender", "vst3_", "ctrl", "sounds off",
                        "soundsoff", "portamento", "glide", "empty", "panic", "trig", "button", "led"})
    if (nm.find(w) != std::string::npos) return true;
  return nm.empty();
}

RecallResult recallCheck(const PluginInfo& info, const std::string& tgpCli, const std::string& scratchDir) {
  RecallResult rr;
  std::string err;
  testStage = "recall: instantiate";
  PluginPtr p = PluginHost::get().create(info, err);
  if (!p || !p->prepare(48000, 512, err)) { rr.status = "FAILED"; rr.detail = "load: " + err; return rr; }
  // up to three patch parameters, each moved visibly off its default
  struct Probe { int index; float set; std::string name, shown; };
  std::vector<Probe> probes;
  std::vector<std::pair<int, float>> edits;
  for (int i = 0; i < p->numParams() && probes.size() < 3; ++i) {
    if (!p->paramIsPatchData(i) || performanceControl(p->paramName(i))) continue;
    float v0 = p->paramValue(i);
    std::string d0 = p->paramDisplay(i);
    for (float t : {0.73f, 0.27f, 1.f, 0.f}) {
      if (std::fabs(t - v0) < 0.05f) continue;
      p->setParamValue(i, t);
      float v1 = p->paramValue(i);
      if (std::fabs(v1 - v0) > 0.01f && p->paramDisplay(i) != d0) {
        probes.push_back({i, v1, p->paramName(i), p->paramDisplay(i)});
        edits.push_back({i, v1});
        break;
      }
      p->setParamValue(i, v0);
    }
  }
  if (probes.empty()) { rr.status = "n/a"; rr.detail = "no patch parameter moves off its default"; return rr; }
  testStage = "recall: save state";
  if (p->outOfProcess()) std::this_thread::sleep_for(std::chrono::milliseconds(400));
  if (!commitParameterEdits(*p, edits, err)) { rr.status = "FAILED"; rr.detail = err; return rr; }
  for (auto& pr : probes) pr.set = p->paramValue(pr.index);   // as the plugin holds it (stepped values snap)
  std::vector<uint8_t> a, b;
  if (!p->getState(a, b) || (a.empty() && b.empty())) { rr.status = "FAILED"; rr.detail = "no state to save"; return rr; }
  p.reset();   // one instance at a time (UAD DSP)
  std::string fa = scratchDir + "/recall-a.bin", fb = scratchDir + "/recall-b.bin";
  auto write = [](const std::string& f, const std::vector<uint8_t>& d) {
    FILE* o = std::fopen(f.c_str(), "wb");
    if (!o) return false;
    std::fwrite(d.data(), 1, d.size(), o);
    std::fclose(o);
    return true;
  };
  if (!write(fa, a) || !write(fb, b)) { rr.status = "FAILED"; rr.detail = "cannot write state to scratch"; return rr; }
  testStage = "recall: reopen in a fresh process";
  std::vector<std::string> args = {tgpCli, "recall-load", "--key", info.key(), "--a", fa, "--b", fb};
  for (auto& pr : probes) { args.push_back("--param"); args.push_back(std::to_string(pr.index)); }
  std::string out;
  int rc = runProcess(args, out, 120);
  std::remove(fa.c_str());
  std::remove(fb.c_str());
  if (rc != 0) { rr.status = "FAILED"; rr.detail = "fresh process could not restore the state (exit " + std::to_string(rc) + ")"; return rr; }
  int good = 0;
  std::string bad;
  for (auto& pr : probes) {
    std::string key = "recall-load: param " + std::to_string(pr.index) + " value ";
    size_t k = out.find(key);
    float got = k == std::string::npos ? -1.f : std::strtof(out.c_str() + k + key.size(), nullptr);
    if (std::fabs(got - pr.set) <= 0.005f) ++good;
    else {
      char buf[200];
      std::snprintf(buf, sizeof buf, "%s'%s' %.3f reopened %.3f", bad.empty() ? "" : "; ", pr.name.c_str(), pr.set, got);
      bad += buf;
    }
  }
  std::string names;
  for (auto& pr : probes) names += (names.empty() ? "'" : ", '") + pr.name + "' " + pr.shown;
  rr.status = good == int(probes.size()) ? "ok" : "FAILED";
  rr.detail = std::to_string(good) + "/" + std::to_string(probes.size()) + " reopened (" + names + ")" + (bad.empty() ? "" : ": " + bad);
  return rr;
}

}  // namespace tgp
