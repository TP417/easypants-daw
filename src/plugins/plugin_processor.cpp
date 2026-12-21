#include <CoreFoundation/CoreFoundation.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "plugins/plugin.h"

namespace tgp {

std::string PluginInfo::key() const {
  PluginRef r;
  r.name = name;
  if (format == "AU") {
    r.format = DeviceKind::AU;
    r.auType = auType; r.auSubType = auSubType; r.auManufacturer = auManufacturer;
  } else if (format == "VST3") {
    r.format = DeviceKind::VST3;
    r.vst3Uid = vst3Uid;
  } else {
    return "CLAP:" + clapId;
  }
  return r.key();
}

PluginProcessor::PluginProcessor(PluginPtr p, Device& d) : p_(std::move(p)) {
  model = &d;
  instrument_ = d.isInstrument || p_->info().category == "instrument";
  // automated plugin parameters ("Plugin/<id>") -> plugin parameter ids
  for (auto& prm : d.params) {
    if (prm->automation.empty() || prm->path.rfind("Plugin/", 0) != 0) continue;
    uint32_t id = uint32_t(std::strtoul(prm->path.c_str() + 7, nullptr, 10));
    automated_.push_back({prm.get(), id, -1.f});
  }
}

void PluginProcessor::prepare(double sr, int maxBlock) {
  std::string err;
  if (!p_->prepare(sr, maxBlock, err)) status_ = "prepare failed: " + err;
  latency_ = p_->latency();
}

void PluginProcessor::process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) {
  for (auto& m : automated_) {
    float v = m.param->live.load(std::memory_order_relaxed);
    if (v != m.last) { p_->setParamFromAudio(m.id, v, 0); m.last = v; }
  }
  if (instrument_) for (int i = 0; i < n; ++i) L[i] = R[i] = 0.f;
  p_->process(ti, L, R, n, ev, nev);
}

std::string PluginProcessor::status() const {
  if (!status_.empty()) return status_;
  if (int e = p_->renderErrors()) return std::to_string(e) + " render errors" + p_->renderErrorDetail();
  return {};
}

void PluginProcessor::idle() {p_->idle();}

bool commitParameterEdits(PluginInstance& p, const std::vector<std::pair<int, float>>& edits, std::string& err) {
  constexpr double rate = 48000.0;
  const std::string& fmt = p.info().format;
  if (fmt == "VST3" && !p.prepare(rate, 512, err)) return false;
  if (fmt != "VST3" && fmt != "AU") return true;
  TransportInfo ti{};
  ti.sampleRate = rate;
  std::vector<float> l(512), r(512);
  // VST3 needs one block (one sample is enough); AU parameter events are applied per block
  const int blocks = fmt == "AU" ? 4 : 1;
  for (int b = 0; b < blocks; ++b) {
    if (fmt == "AU")
      for (auto& [i, v] : edits) p.setParamFromAudio(p.paramId(i), v, 0);
    p.process(ti, l.data(), r.data(), fmt == "VST3" ? 1 : 512, nullptr, 0);
  }
  if (p.renderErrors()) { err = fmt + " parameter commit failed: " + p.renderErrorDetail(); return false; }
  // ...and they write it on the main thread. Never for UAD: its licence prompts run there.
  if (fmt == "AU" && !edits.empty() && !isUadDsp(p.info())) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.25, false);   // 0.02 s was enough for Mini V3
  }
  return true;
}

double PluginProcessor::tailSeconds() const {
  double t = p_->tailSeconds();
  return std::isfinite(t) && t > 0 ? t : 0;   // infinite or negative = unknown
}

void PluginProcessor::reset() {
  p_->reset();
  for (auto& m : automated_) m.last = -1.f;   // resend automated values on the next block
}

}  // namespace tgp
