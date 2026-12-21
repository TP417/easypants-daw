// Racks (Audio Effect / Instrument / Drum / MIDI Effect): parallel chains, each with its
// own device list and chain mixer (volume, pan, chain on), summed. Chains are delay-aligned
// to the slowest one, as Live does inside racks.
#include <algorithm>
#include <cstring>

#include "devices/devices.h"

namespace tgp {

class RackProcessor : public Processor {
 public:
  struct ChainRt {
    Chain* model;
    std::vector<ProcessorPtr> devices;
    std::vector<DelayLine> bypass;
    DelayLine align;
    int latency = 0;
    std::vector<float> L, R;
    float lastL = 1, lastR = 1;
  };

  RackProcessor(Device& d, double sr, int maxBlock, std::string& log) {
    model = &d;
    instrument_ = d.isInstrument;
    for (auto& c : d.chains) {
      auto ch = std::make_unique<ChainRt>();
      ch->model = c.get();
      for (auto& dd : c->devices) {
        std::string msg;
        auto p = makeDeviceProcessorReuse(*dd, sr, maxBlock, msg);
        if (!msg.empty()) log += (log.empty() ? "" : "; ") + dd->displayName + ": " + msg;
        p->model = dd.get();
        ch->devices.push_back(std::move(p));
      }
      ch->bypass.resize(ch->devices.size());
      chains_.push_back(std::move(ch));
    }
  }

  void prepare(double sr, int maxBlock) override {
    padEvents_.reserve(1024);
    sumL_.assign(size_t(maxBlock), 0.f);
    sumR_.assign(size_t(maxBlock), 0.f);
    latency_ = 0;
    for (auto& c : chains_) {
      c->L.assign(size_t(maxBlock), 0.f);
      c->R.assign(size_t(maxBlock), 0.f);
      c->latency = 0;
      for (size_t i = 0; i < c->devices.size(); ++i) {
        c->devices[i]->prepare(sr, maxBlock);
        int l = c->devices[i]->latency();
        c->bypass[i].setDelay(l);
        c->latency += l;
      }
      latency_ = std::max(latency_, c->latency);
    }
    for (auto& c : chains_) c->align.setDelay(latency_ - c->latency);
  }

  void process(const TransportInfo& ti, float* L, float* R, int n, const MidiEvent* ev, int nev) override {
    std::memset(sumL_.data(), 0, size_t(n) * 4);
    std::memset(sumR_.data(), 0, size_t(n) * 4);
    bool anySolo = false;
    for (auto& c : chains_) anySolo |= c->model->solo && c->model->solo->live > 0.5f;
    for (auto& c : chains_) {
      if (instrument_) { std::memset(c->L.data(), 0, size_t(n) * 4); std::memset(c->R.data(), 0, size_t(n) * 4); }
      else { std::memcpy(c->L.data(), L, size_t(n) * 4); std::memcpy(c->R.data(), R, size_t(n) * 4); }
      // Drum Rack pad: only its own note reaches the chain, as the chain's sending note
      const MidiEvent* cev = ev;
      int cn = nev;
      if (c->model->receiveNote >= 0) {
        padEvents_.clear();
        for (int e = 0; e < nev; ++e) {
          uint8_t st = ev[e].status & 0xF0;
          bool note = st == 0x80 || st == 0x90 || st == 0xA0;
          if (note && ev[e].data1 != c->model->receiveNote) continue;
          padEvents_.push_back(ev[e]);
          if (note) padEvents_.back().data1 = uint8_t(c->model->sendNote);
        }
        cev = padEvents_.data();
        cn = int(padEvents_.size());
      }
      for (size_t i = 0; i < c->devices.size(); ++i) {
        Processor& p = *c->devices[i];
        bool on = !p.model || !p.model->on || p.model->on->live > 0.5f;
        if (on) p.process(ti, c->L.data(), c->R.data(), n, cev, cn);
        else c->bypass[i].process(c->L.data(), c->R.data(), n);
      }
      c->align.process(c->L.data(), c->R.data(), n);
      bool chainOn = (!c->model->speaker || c->model->speaker->live > 0.5f) &&
                     (!anySolo || (c->model->solo && c->model->solo->live > 0.5f));
      float vol = c->model->volume ? c->model->volume->live.load() : 1.f;
      float pan = c->model->pan ? c->model->pan->live.load() : 0.f;
      float gl = chainOn ? vol * (pan > 0 ? 1 - pan : 1) : 0, gr = chainOn ? vol * (pan < 0 ? 1 + pan : 1) : 0;
      for (int s = 0; s < n; ++s) {
        float f = float(s + 1) / float(n);
        sumL_[size_t(s)] += c->L[size_t(s)] * (c->lastL + (gl - c->lastL) * f);
        sumR_[size_t(s)] += c->R[size_t(s)] * (c->lastR + (gr - c->lastR) * f);
      }
      c->lastL = gl;
      c->lastR = gr;
    }
    std::memcpy(L, sumL_.data(), size_t(n) * 4);
    std::memcpy(R, sumR_.data(), size_t(n) * 4);
  }

  int latency() const override { return latency_; }
  double tailSeconds() const override {
    double t = 0;
    for (auto& c : chains_) {
      double ct = 0;   // devices in series: tails add up
      for (auto& d : c->devices) ct += d->tailSeconds();
      t = std::max(t, ct);
    }
    return t;
  }
  void reset() override {
    for (auto& c : chains_) {
      for (auto& d : c->devices) d->reset();
      for (auto& b : c->bypass) b.clear();
      c->align.clear();
      c->lastL = c->lastR = 1;
    }
  }
  bool instrument() const override { return instrument_; }
  void idle() override {
    for (auto& c : chains_) for (auto& d : c->devices) d->idle();
  }
  Processor* find(const Device* d) override {
    if (model == d) return this;
    for (auto& c : chains_)
      for (auto& p : c->devices)
        if (Processor* f = p->find(d)) return f;
    return nullptr;
  }
  void release(std::vector<std::pair<Device*, std::unique_ptr<Processor>>>& out) override {
    for (auto& c : chains_)
      for (auto& p : c->devices) {
        p->release(out);
        Device* m = p->model;
        out.emplace_back(m, std::move(p));
      }
    chains_.clear();
  }
  std::vector<std::unique_ptr<ChainRt>>& chains() { return chains_; }

 private:
  std::vector<std::unique_ptr<ChainRt>> chains_;
  std::vector<float> sumL_, sumR_;
  std::vector<MidiEvent> padEvents_;
  int latency_ = 0;
  bool instrument_ = false;
};

ProcessorPtr makeRack(Device& d, double sr, int maxBlock, std::string& log) {
  return std::make_unique<RackProcessor>(d, sr, maxBlock, log);
}

}  // namespace tgp
