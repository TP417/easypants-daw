#include "engine/song.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace tgp {

namespace {
inline float paramLive(const ParamPtr& p, float def) { return p ? p->live.load(std::memory_order_relaxed) : def; }

}  // namespace

Song::Song(std::shared_ptr<LiveSet> s, double sr, int mb, const Factory& factory,
           const std::function<void(const std::string&)>& progress)
    : set(std::move(s)), sampleRate(sr), maxBlock(mb) {
  tempo = std::make_shared<TempoMap>(*set, set->songEnd + 256);
  auto add = [&](Track& m) {
    auto t = std::make_unique<RtTrack>();
    t->model = &m;
    t->type = m.type;
    t->name = m.name;
    tracks.push_back(std::move(t));
  };
  for (auto& t : set->tracks) add(*t);
  firstReturn = int(tracks.size());
  for (auto& t : set->returns) add(*t);
  add(*set->master);
  masterIndex = int(tracks.size()) - 1;

  // routing: grouped tracks feed their group; everything else feeds the Master
  for (int i = 0; i < firstReturn; ++i) {
    RtTrack& t = *tracks[size_t(i)];
    const std::string& out = t.model->output;
    t.parent = -1;
    if (out.find("None") != std::string::npos) t.parent = -2;
    else if (t.model->groupId >= 0 && out.find("Master") == std::string::npos) {
      for (int j = 0; j < firstReturn; ++j)
        if (tracks[size_t(j)]->model->id == t.model->groupId && tracks[size_t(j)]->type == TrackType::Group) t.parent = j;
    }
    if (t.parent == -1 && out.find("Master") == std::string::npos && out.find("Group") == std::string::npos &&
        out.find("None") == std::string::npos)
      log.push_back("'" + t.name + "': output '" + out + "' not supported yet, routed to Master");
  }
  for (int i = 0; i < firstReturn; ++i) {
    int d = 0;
    for (int p = tracks[size_t(i)]->parent; p >= 0 && d < firstReturn; p = tracks[size_t(p)]->parent) ++d;
    if(d>=firstReturn) {
      tracks[size_t(i)]->parent=-1;
      log.push_back("Invalid group routing on "+tracks[size_t(i)]->name+"; sent to Master");
      d=0;
    }
    tracks[size_t(i)]->depth = d;
  }
  // processing order: leaves, then groups deepest first, then returns, then Master
  for (int i = 0; i < firstReturn; ++i) if (tracks[size_t(i)]->type != TrackType::Group) order.push_back(i);
  // Sidechains are feed-forward. Key tracks run before their consumers.
  for(int i:order) {
    auto& t=*tracks[i];
    if(t.model->duck.source<0) continue;
    for(int j:order) if(j!=i && tracks[j]->model->id==t.model->duck.source &&
                         tracks[j]->model->duck.source<0) t.duckKey=j;
    if(t.duckKey<0) throw std::runtime_error("Invalid or recursive sidechain source");
    t.keyL.resize(maxBlock);t.keyR.resize(maxBlock);
  }
  std::stable_partition(order.begin(),order.end(),[&](int i){return tracks[i]->duckKey<0;});
  std::vector<int> groups;
  for (int i = 0; i < firstReturn; ++i) if (tracks[size_t(i)]->type == TrackType::Group) groups.push_back(i);
  std::stable_sort(groups.begin(), groups.end(), [&](int a, int b) { return tracks[size_t(a)]->depth > tracks[size_t(b)]->depth; });
  order.insert(order.end(), groups.begin(), groups.end());
  for (int i = firstReturn; i < masterIndex; ++i) order.push_back(i);
  order.push_back(masterIndex);

  size_t nRet = size_t(masterIndex - firstReturn);
  int k = 0;
  for (auto& t : tracks) {
    if (progress) progress("Loading devices: " + t->name + " (" + std::to_string(++k) + "/" + std::to_string(tracks.size()) + ")");
    buildTrack(*t, *t->model, factory);
    for (auto* v : {&t->L, &t->R, &t->inL, &t->inR, &t->tmpL, &t->tmpR}) v->assign(size_t(maxBlock), 0.f);
    t->toReturn.resize(nRet);
    t->lastSend.assign(nRet, 0.f);
    t->meter.prepare(sr);
    size_t peak=0;
    for(size_t a=0,b=0;b<t->midi.size();++b) {
      while(t->midi[b].sample-t->midi[a].sample>=maxBlock) ++a;
      peak=std::max(peak,b-a+1);
    }
    t->blockEvents.reserve(peak+134);
  }
  for (auto* p : set->allParams()) if (!p->automation.empty() && p != set->master->mixer.tempo.get()) automated_.push_back(p);
  sendL_.assign(size_t(maxBlock), 0.f);
  sendR_.assign(size_t(maxBlock), 0.f);
  recomputeLatency();
}

Song::~Song() = default;

void Song::buildTrack(RtTrack& t, Track& m, const Factory& factory) {
  const auto& clips = m.frozen ? m.frozenClips : m.audioClips;
  for (auto& c : clips) {
    if (c.t.disabled) continue;
    auto rc = std::make_unique<RtClip>();
    rc->clip = &c;
    clipSpan(c, *tempo, int(sampleRate), rc->s0, rc->s1);
    t.clips.push_back(std::move(rc));
  }
  std::sort(t.clips.begin(), t.clips.end(), [](auto& a, auto& b) { return a->s0 < b->s0; });
  for (size_t i=1;i<t.clips.size();++i) {
    auto& right=*t.clips[i];
    auto render=*right.clip;
    if (prepareCrossfade(*t.clips[i-1]->clip,render,*tempo,int(sampleRate))) {
      right.extended=std::make_unique<AudioClip>(std::move(render));
      clipSpan(*right.extended,*tempo,int(sampleRate),right.s0,right.s1);
    } else if (render.crossfadeIn) {
      log.push_back("'" + m.name + "': crossfade preview unavailable at beat " + std::to_string(render.t.start));
    }
  }
  clipsTotal_ += int(t.clips.size());
  // MIDI clips -> sample-stamped note events (loops expanded, notes cut at loop/clip end)
  for (auto& mc : m.midiClips) {
    if (mc.t.disabled) continue;
    const auto& tt = mc.t;
    const double contentStart = tt.loopStart + tt.startRelative;
    auto emit = [&](double on, double segEnd, const MidiNote& n) {
      if (on < tt.start - 1e-9 || on >= tt.end || !n.enabled) return;
      double off = std::min({on + n.duration, segEnd, tt.end});
      uint8_t vel = uint8_t(std::clamp(int(std::lround(n.velocity)), 1, 127));
      t.midi.push_back({int64_t(std::llround(tempo->seconds(on) * sampleRate)), 0x90, uint8_t(n.key), vel});
      uint8_t offVel = uint8_t(std::clamp(int(std::lround(n.offVelocity)), 0, 127));   // release velocity as saved
      t.midi.push_back({int64_t(std::llround(tempo->seconds(off) * sampleRate)), 0x80, uint8_t(n.key), offVel});
    };
    if (!tt.loopOn || tt.loopEnd <= tt.loopStart) {
      for (auto& n : mc.notes)
        if (n.time >= contentStart - 1e-9) emit(tt.start + n.time - contentStart, tt.end, n);
    } else {
      const double len = tt.loopEnd - tt.loopStart;
      const double firstEnd = tt.start + (tt.loopEnd - contentStart);
      if(mc.notes.empty()) continue;
      if(!std::isfinite(firstEnd) || !std::isfinite(len) || firstEnd+len<=firstEnd ||
         (tt.end-firstEnd)/len*mc.notes.size()>double(physicalMemory())/(4*sizeof(RtMidi)))
        throw std::runtime_error("Insufficient memory or invalid MIDI loop on "+m.name);
      for (auto& n : mc.notes)
        if (n.time >= contentStart - 1e-9 && n.time < tt.loopEnd) emit(tt.start + n.time - contentStart, firstEnd, n);
      for (double base = firstEnd; base < tt.end && base+len>base; base += len)
        for (auto& n : mc.notes)
          if (n.time >= tt.loopStart - 1e-9 && n.time < tt.loopEnd) emit(base + n.time - tt.loopStart, base + len, n);
    }
  }
  int chance = 0;   // Live plays these at random; Easypants previews play them every time
  for (auto& mc : m.midiClips)
    if (!mc.t.disabled)
      for (auto& n : mc.notes) chance += n.enabled && n.probability < 1.f;
  if (chance) log.push_back("'" + m.name + "': " + std::to_string(chance) + " note(s) with probability below 100% play every time in this preview (Live chooses at random)");
  std::stable_sort(t.midi.begin(), t.midi.end(), [](const RtMidi& a, const RtMidi& b) {
    return a.sample < b.sample || (a.sample == b.sample && a.status < b.status);   // offs before ons
  });
  if (m.frozen) {
    log.push_back("'" + m.name + "' is frozen: playing its freeze audio; devices not loaded");
    for (auto& d : m.devices) {
      auto p = std::make_unique<PassThrough>("track frozen");
      p->model = d.get();
      t.chain.push_back(std::move(p));
    }
  } else {
    for (auto& d : m.devices) {
      std::string msg;
      ProcessorPtr p = factory(*d, sampleRate, maxBlock, msg);
      if (!msg.empty()) log.push_back("'" + m.name + "' / " + d->displayName + ": " + msg);
      p->model = d.get();
      t.chain.push_back(std::move(p));
    }
  }
  t.bypass.resize(t.chain.size());
}

void Song::recomputeLatency() {
  for (auto& t : tracks) {
    t->chainLatency = 0;
    for (size_t i = 0; i < t->chain.size(); ++i) {
      int l = t->chain[i]->latency();
      t->bypass[i].setDelay(l);
      t->chainLatency += l;
    }
  }
  std::vector<int> inAlign(tracks.size(), 0);
  for (int idx : order) {
    RtTrack& t = *tracks[size_t(idx)];
    if (idx >= firstReturn && idx < masterIndex) {   // returns: aligned to the latest sending track
      int a = 0;
      for (int j = 0; j < firstReturn; ++j) a = std::max(a, tracks[size_t(j)]->outLatency);
      inAlign[size_t(idx)] = a;
    } else if (idx == masterIndex) {
      int a = 0;
      for (int j = 0; j < masterIndex; ++j) {
        RtTrack& c = *tracks[size_t(j)];
        if ((j < firstReturn && c.parent == -1) || j >= firstReturn) a = std::max(a, c.outLatency);
      }
      inAlign[size_t(idx)] = a;
    } else if (t.type == TrackType::Group) {
      int a = 0;
      for (int j = 0; j < firstReturn; ++j) if (tracks[size_t(j)]->parent == idx) a = std::max(a, tracks[size_t(j)]->outLatency);
      inAlign[size_t(idx)] = a;
    }
    t.outLatency = inAlign[size_t(idx)] + t.chainLatency;
    if(t.duckKey>=0) {
      int diff=tracks[t.duckKey]->outLatency-t.outLatency;
      t.signalAlign.setDelay(std::max(0,diff));
      t.keyAlign.setDelay(std::max(0,-diff));
      t.outLatency+=t.signalAlign.delay();
    }
  }
  for (int i = 0; i < masterIndex; ++i) {
    RtTrack& t = *tracks[size_t(i)];
    int dest = t.parent >= 0 ? t.parent : masterIndex;
    t.toParent.setDelay(std::max(0, inAlign[size_t(dest)] - t.outLatency));
    for (size_t r = 0; r < t.toReturn.size(); ++r)
      t.toReturn[r].setDelay(std::max(0, inAlign[size_t(firstReturn) + r] - t.outLatency));
  }
  totalLatency = tracks[size_t(masterIndex)]->outLatency;
}

void Song::resetAutomationToManual() {
  for (auto* p : automated_) p->reset();
}

void Song::resetPlayback() {
  for (auto& t : tracks) {
    t->audition=-1;t->auditionKey=-1;t->auditionLeft=0;
    for (auto& p : t->chain) p->reset();
    for (auto& b : t->bypass) b.clear();
    t->toParent.clear();t->keyAlign.clear();t->signalAlign.clear();t->reduction=0;
    for (auto& r : t->toReturn) r.clear();
    t->lastGainL = t->lastGainR = -1;
    std::fill(t->lastSend.begin(), t->lastSend.end(), 0.f);
  }
  notesOff = false;
}

int64_t Song::historyStart(int64_t start, int64_t tail) const {
  const int64_t from = std::max<int64_t>(0, start - std::max<int64_t>(0, tail));
  int64_t earliest = from;
  std::map<int, std::vector<int64_t>> held;   // key -> onsets of notes sounding, oldest first
  for (auto& t : tracks) {
    if (t->midi.empty()) continue;
    held.clear();
    for (const RtMidi& e : t->midi) {
      if (e.sample >= from) break;
      uint8_t st = e.status & 0xF0;
      if (st == 0x90 && e.d2 > 0) held[e.d1].push_back(e.sample);
      else if (st == 0x80 || st == 0x90) {
        auto& q = held[e.d1];
        if (!q.empty()) q.erase(q.begin());
      }
    }
    for (auto& [key, onsets] : held)
      if (!onsets.empty()) earliest = std::min(earliest, onsets.front());
  }
  return earliest;
}

double Song::tailSeconds() const {
  std::vector<double> chain(tracks.size(), 0.0);
  for (size_t i = 0; i < tracks.size(); ++i)
    for (auto& p : tracks[i]->chain) chain[i] += p->tailSeconds();
  // a track's tail continues through its groups, then the longest return, then the Master
  double returns = 0;
  for (int r = firstReturn; r < masterIndex; ++r) returns = std::max(returns, chain[size_t(r)]);
  double longest = 0;
  for (int i = 0; i < firstReturn; ++i) {
    double t = chain[size_t(i)];
    for (int p = tracks[size_t(i)]->parent; p >= 0; p = tracks[size_t(p)]->parent) t += chain[size_t(p)];
    longest = std::max(longest, t + returns);
  }
  return longest + chain[size_t(masterIndex)];
}

void Song::collectRenders(RenderCache& out) {
  std::lock_guard<std::mutex> lk(renderMutex);
  for (auto& t : tracks)
    for (auto& rc : t->clips)
      if (rc->keep && rc->keep->error.empty()) out[rc->clip->t.uid] = {{rc->s0, rc->s1}, rc->keep};
}

void Song::startRendering(ClipRenderer& r, uint64_t generation, const RenderCache* reuse, int64_t nearSample) {
  // clips around the playhead first, so playback can start while the rest render
  std::vector<RtClip*> all;
  for (auto& t : tracks) for (auto& rc : t->clips) all.push_back(rc.get());
  auto dist = [&](RtClip* c) { return c->s1 < nearSample ? (nearSample - c->s1) * 4 : std::max<int64_t>(0, c->s0 - nearSample); };
  std::stable_sort(all.begin(), all.end(), [&](RtClip* a, RtClip* b) { return dist(a) < dist(b); });
  for (RtClip* rcp : all) {
      auto* rc = rcp;
      RtClip* raw = rcp;
      if (reuse) {
        auto it = reuse->find(rc->clip->t.uid);
        if (it != reuse->end() && it->second.first == std::make_pair(rc->s0, rc->s1) && it->second.second) {
          raw->keep = it->second.second;
          raw->audio.store(raw->keep.get(), std::memory_order_release);
          clipsReady_.fetch_add(1);
          continue;
        }
      }
      r.submit(generation, rc->extended ? *rc->extended : *rc->clip, tempo, int(sampleRate), [this, raw](std::shared_ptr<RenderedAudio> a) {
        {
          std::lock_guard<std::mutex> lk(renderMutex);
          raw->keep = a;
        }
        raw->audio.store(a.get(), std::memory_order_release);
        clipsReady_.fetch_add(1);
      });
  }
}

void Song::processChain(RtTrack& t, const TransportInfo& ti, int n) {
  const MidiEvent* ev = t.blockEvents.data();
  int nev = int(t.blockEvents.size());
  for (size_t i = 0; i < t.chain.size(); ++i) {
    Processor& p = *t.chain[i];
    bool on = !p.model || !p.model->on || p.model->on->live.load(std::memory_order_relaxed) > 0.5f;
    if (on) p.process(ti, t.L.data(), t.R.data(), n, ev, nev);
    else t.bypass[i].process(t.L.data(), t.R.data(), n);
  }
}

void Song::process(TransportInfo& ti, float* outL, float* outR, int n, uint64_t meterEpoch) {
  const int64_t pos = ti.songSample;
  const bool sendNotesOff = notesOff.exchange(false);
  if (ti.playing)
    for (auto* p : automated_) {
      bool held = p->kind == ParamKind::Bool || p->kind == ParamKind::Enum;
      double v = held ? evalAutomationHeld(p->automation, ti.beat, p->value) : evalAutomation(p->automation, ti.beat, p->value);
      p->live.store(float(v), std::memory_order_relaxed);
    }

  // solo: a track plays if it, an ancestor or a descendant is soloed (returns stay audible)
  bool anySolo = false;
  for (int i = 0; i < firstReturn; ++i) anySolo |= paramLive(tracks[size_t(i)]->model->mixer.solo, 0) > 0.5f;
  for (auto& t : tracks) t->audible = !anySolo;
  if (anySolo) {
    for (int i = 0; i < firstReturn; ++i) {
      if (paramLive(tracks[size_t(i)]->model->mixer.solo, 0) <= 0.5f) continue;
      for (int p = i; p >= 0; p = tracks[size_t(p)]->parent) tracks[size_t(p)]->audible = true;
    }
    for (int i = 0; i < firstReturn; ++i)   // children of soloed groups
      for (int p = tracks[size_t(i)]->parent; p >= 0; p = tracks[size_t(p)]->parent)
        if (paramLive(tracks[size_t(p)]->model->mixer.solo, 0) > 0.5f) tracks[size_t(i)]->audible = true;
    for (int i = firstReturn; i <= masterIndex; ++i) tracks[size_t(i)]->audible = true;
  }

  for (int i = 0; i <= masterIndex; ++i) {
    RtTrack& t = *tracks[size_t(i)];
    if (t.type == TrackType::Group || t.type == TrackType::Return || t.type == TrackType::Master) {
      std::memset(t.inL.data(), 0, sizeof(float) * size_t(n));
      std::memset(t.inR.data(), 0, sizeof(float) * size_t(n));
    }
  }

  for (int idx : order) {
    RtTrack& t = *tracks[size_t(idx)];
    float* L = t.L.data();
    float* R = t.R.data();
    t.blockEvents.clear();
    if (t.type == TrackType::Audio || t.type == TrackType::Midi) {
      std::memset(L, 0, sizeof(float) * size_t(n));
      std::memset(R, 0, sizeof(float) * size_t(n));
      if (sendNotesOff && t.type==TrackType::Midi) {   // before this block's notes, so a note at its first sample still plays
        t.auditionKey=-1;
        t.blockEvents.push_back({0, 0xB0, 120, 0});
        t.blockEvents.push_back({0, 0xB0, 123, 0});
        for (uint8_t k = 0; k < 128; ++k) if (t.blockEvents.size() < t.blockEvents.capacity()) t.blockEvents.push_back({0, 0x80, k, 0});
      }
      if(t.type==TrackType::Midi && !ti.offline) {
        int request=t.audition.exchange(-1,std::memory_order_acquire);
        if(t.auditionKey>=0 && (request>=0 || ti.playing || t.auditionLeft<n)) {
          int offset=(request>=0 || ti.playing)?0:t.auditionLeft;
          t.blockEvents.push_back({offset,0x80,uint8_t(t.auditionKey),0});
          t.auditionKey=-1;
        }
        if(request>=0 && !ti.playing) {
          t.auditionKey=request&127;
          t.blockEvents.push_back({0,0x90,uint8_t(t.auditionKey),uint8_t(request>>8)});
          t.auditionLeft=int(sampleRate*.22);
        }
        if(t.auditionKey>=0) t.auditionLeft=std::max(0,t.auditionLeft-n);
      }
      if (ti.playing) {
        for (auto& rc : t.clips) {
          if (rc->s0 >= pos + n) break;
          if (rc->s1 <= pos) continue;
          const RenderedAudio* a = rc->audio.load(std::memory_order_acquire);
          if (!a) continue;
          float g = float(rc->clip->gain);
          int64_t from = std::max(pos, a->start), to = std::min(pos + n, a->end());
          for (int64_t s = from; s < to; ++s) {
            L[s - pos] += g * a->L[size_t(s - a->start)];
            R[s - pos] += g * a->R[size_t(s - a->start)];
          }
        }
        if (!t.midi.empty()) {
          auto it = std::lower_bound(t.midi.begin(), t.midi.end(), pos, [](const RtMidi& m, int64_t p) { return m.sample < p; });
          for (; it != t.midi.end() && it->sample < pos + n; ++it)
            if (t.blockEvents.size() < t.blockEvents.capacity())
              t.blockEvents.push_back({int(it->sample - pos), it->status, it->d1, it->d2});
        }
      }
    } else {
      std::memcpy(L, t.inL.data(), sizeof(float) * size_t(n));
      std::memcpy(R, t.inR.data(), sizeof(float) * size_t(n));
    }
    processChain(t, ti, n);

    if(t.duckKey>=0) {
      const auto& d=t.model->duck;
      const auto& src=*tracks[t.duckKey];
      // inL/R on a leaf retains its post-fader block before parent alignment.
      std::copy_n(src.inL.data(),n,t.keyL.data());
      std::copy_n(src.inR.data(),n,t.keyR.data());
      t.keyAlign.process(t.keyL.data(),t.keyR.data(),n);
      t.signalAlign.process(L,R,n);
      double attack=std::exp(-1000/(d.attack*sampleRate)),release=std::exp(-1000/(d.release*sampleRate));
      double threshold=dbToAmp(d.threshold),floor=dbToAmp(-d.depth);
      for(int j=0;j<n;++j) {
        double key=std::max(std::abs(t.keyL[j]),std::abs(t.keyR[j]));
        double desired=key<=threshold?0.:1.-std::max(floor,threshold/key);
        t.reduction=desired+(t.reduction-desired)*(desired>t.reduction?attack:release);
        L[j]*=1-t.reduction;R[j]*=1-t.reduction;
      }
    }
    // pre-fader copy for pre-fader sends
    std::memcpy(t.tmpL.data(), L, sizeof(float) * size_t(n));
    std::memcpy(t.tmpR.data(), R, sizeof(float) * size_t(n));

    // mixer: volume, pan (balance), track on, solo
    const Mixer& mx = t.model->mixer;
    bool on = paramLive(mx.speaker, 1) > 0.5f && t.audible;
    float vol = paramLive(mx.volume, 1);
    float pan = paramLive(mx.pan, 0);
    float gl = on ? vol * (pan > 0 ? 1.f - pan : 1.f) : 0.f;
    float gr = on ? vol * (pan < 0 ? 1.f + pan : 1.f) : 0.f;
    if (t.lastGainL < 0) { t.lastGainL = gl; t.lastGainR = gr; }
    float pkL = 0, pkR = 0;
    for (int s = 0; s < n; ++s) {
      float f = float(s + 1) / float(n);
      float a = t.lastGainL + (gl - t.lastGainL) * f;
      float b = t.lastGainR + (gr - t.lastGainR) * f;
      L[s] *= a;
      R[s] *= b;
      pkL = std::max(pkL, std::fabs(L[s]));
      pkR = std::max(pkR, std::fabs(R[s]));
    }
    t.lastGainL = gl;
    t.lastGainR = gr;
    if (pkL > t.model->peakL.load(std::memory_order_relaxed)) t.model->peakL.store(pkL, std::memory_order_relaxed);
    if (pkR > t.model->peakR.load(std::memory_order_relaxed)) t.model->peakR.store(pkR, std::memory_order_relaxed);
    if (meterEpoch && ti.playing && !ti.offline) {
      bool routed = on && t.parent != -2;
      for (int p = t.parent; routed && p >= 0; p = tracks[size_t(p)]->parent) {
        auto& parent = *tracks[size_t(p)];
        routed = parent.audible && parent.parent != -2 && paramLive(parent.model->mixer.speaker, 1) > .5f;
      }
      t.meter.push(L, R, n, pos - t.outLatency, meterEpoch, routed);
    }
    if(t.type==TrackType::Audio || t.type==TrackType::Midi) {
      std::copy_n(L,n,t.inL.data());std::copy_n(R,n,t.inR.data());
    }
    if (tap) tap(idx, pos, L, R, n);

    if (idx == masterIndex) {
      std::memcpy(outL, L, sizeof(float) * size_t(n));
      std::memcpy(outR, R, sizeof(float) * size_t(n));
      continue;
    }
    // sends (tracks and groups; return-to-return sends are not routed yet)
    if (idx < firstReturn) {
      for (size_t r = 0; r < t.toReturn.size() && r < mx.sends.size(); ++r) {
        float lvl = on ? paramLive(mx.sends[r], 0) : 0.f;
        if (lvl < 0.00032f) lvl = 0;   // -70 dB = off
        float prev = t.lastSend[r];
        t.lastSend[r] = lvl;
        if (lvl == 0 && prev == 0) continue;
        bool pre = r < set->sendsPre.size() && set->sendsPre[r];
        const float* sL = pre ? t.tmpL.data() : L;
        const float* sR = pre ? t.tmpR.data() : R;
        RtTrack& ret = *tracks[size_t(firstReturn) + r];
        // send into a scratch buffer, delay-compensate, add
        std::vector<float>& xL = sendL_;
        std::vector<float>& xR = sendR_;
        for (int s = 0; s < n; ++s) {
          float g = prev + (lvl - prev) * float(s + 1) / float(n);
          xL[size_t(s)] = sL[s] * g;
          xR[size_t(s)] = sR[s] * g;
        }
        t.toReturn[r].process(xL.data(), xR.data(), n);
        for (int s = 0; s < n; ++s) { ret.inL[size_t(s)] += xL[size_t(s)]; ret.inR[size_t(s)] += xR[size_t(s)]; }
      }
    }
    if (t.parent == -2) continue;
    RtTrack& dst = *tracks[size_t(t.parent >= 0 ? t.parent : masterIndex)];
    t.toParent.process(L, R, n);
    for (int s = 0; s < n; ++s) { dst.inL[size_t(s)] += L[s]; dst.inR[size_t(s)] += R[s]; }
  }
}

}  // namespace tgp
