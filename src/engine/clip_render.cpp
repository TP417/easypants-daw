#include "engine/clip_render.h"
#include "io/scratch.h"
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>

#include <filesystem>
#include <fstream>

#include "io/paths.h"
#include "signalsmith-stretch/signalsmith-stretch.h"

namespace tgp {

namespace {

double clipLocal(const ClipTiming& t, double b, bool& wrapped) {
  double x = t.loopStart + t.startRelative + (b - t.start);
  wrapped = false;
  if (t.loopOn && t.loopEnd > t.loopStart && x >= t.loopEnd) {
    double len = t.loopEnd - t.loopStart;
    x = t.loopStart + std::fmod(x - t.loopStart, len);
    wrapped = true;
  }
  return x;
}

// clip-local beat -> source seconds through the warp markers (linear, extrapolated)
double warpSeconds(const std::vector<WarpMarker>& w, double beat, double fallbackBpm) {
  if (w.empty()) return beat * 60.0 / fallbackBpm;
  if (w.size() == 1) return w[0].sec + (beat - w[0].beat) * 60.0 / fallbackBpm;
  auto seg = [&](size_t i) {
    const auto& a = w[i];
    const auto& b = w[i + 1];
    double db = b.beat - a.beat;
    double slope = db > 1e-12 ? (b.sec - a.sec) / db : 0;
    return a.sec + (beat - a.beat) * slope;
  };
  if (beat <= w.front().beat) return seg(0);
  auto it = std::upper_bound(w.begin(), w.end(), beat, [](double b, const WarpMarker& m) { return b < m.beat; });
  size_t i = size_t(it - w.begin());
  if (i >= w.size()) return seg(w.size() - 2);
  return seg(i - 1);
}

// 8-tap windowed-sinc read at a fractional position (zero outside the buffer), from a
// precomputed 2048-phase table (no trigonometry per sample).
struct SincTable {
  static constexpr int kPhases = 2048;
  float t[kPhases + 1][8];
  SincTable() {
    for (int p = 0; p <= kPhases; ++p) {
      double f = double(p) / kPhases;
      for (int k = -3; k <= 4; ++k) {
        double d = k - f;
        double s = std::fabs(d) < 1e-12 ? 1.0 : std::sin(M_PI * d) / (M_PI * d);
        double win = 0.5 + 0.5 * std::cos(M_PI * d / 4.5);
        t[p][k + 3] = float(s * win);
      }
    }
  }
};
const SincTable& sincTable() { static SincTable st; return st; }

inline float readAt(const Samples& x, double pos) {
  if(!std::isfinite(pos) || pos < -4. || pos > double(x.size())+4.) return 0;
  long i0 = long(std::floor(pos));
  double f = pos - double(i0);
  const long n = long(x.size());
  if (f < 1e-6) return (i0 >= 0 && i0 < n) ? x[size_t(i0)] : 0.f;
  const float* c = sincTable().t[int(f * SincTable::kPhases + 0.5)];
  float acc = 0;
  if (i0 >= 3 && i0 + 4 < n) {
    const float* s = &x[size_t(i0 - 3)];
    for (int k = 0; k < 8; ++k) acc += c[k] * s[k];
    return acc;
  }
  for (int k = -3; k <= 4; ++k) {
    long i = i0 + k;
    if (i >= 0 && i < n) acc += c[k + 3] * x[size_t(i)];
  }
  return acc;
}

}  // namespace

void clipSpan(const AudioClip& c, const TempoMap& tm, int rate, int64_t& s0, int64_t& s1) {
  s0 = int64_t(std::llround(tm.seconds(c.t.start) * rate));
  s1 = int64_t(std::llround(tm.seconds(c.t.end) * rate));
}

namespace {
std::pair<int64_t,int64_t> fadeSamples(const AudioClip& c, const TempoMap& tm, int rate) {
  int64_t start,end;
  clipSpan(c,tm,rate,start,end);
  int64_t n=std::max<int64_t>(0,end-start);
  auto span=[&](double length,bool in) -> int64_t {
    if (!(length>0)) return 0;
    if (!c.warped) return std::llround(std::min(length,double(n)/rate)*rate);
    length=std::min(length,c.t.end-c.t.start);
    return in ? std::llround(tm.seconds(c.t.start+length)*rate)-start :
                end-std::llround(tm.seconds(c.t.end-length)*rate);
  };
  int64_t a=std::clamp(span(c.fadeIn,true),int64_t(0),n);
  int64_t b=std::clamp(span(c.fadeOut,false),int64_t(0),n-a);
  // Explicit zero disables an edge. Defaults only fill the remaining space.
  bool autoIn=c.defaultFadeIn && !c.fadeIn, autoOut=c.defaultFadeOut && !c.fadeOut;
  int64_t normal=std::llround(AudioClip::defaultFadeSeconds*rate);
  if (autoIn) a=std::min(normal,autoOut?n/2:n-b);
  if (autoOut) b=std::min(normal,n-a);
  return {a,b};
}
}

float fadeGain(float x,double curve) {
  if(curve==0) return x;
  float other=curve>0?std::sin(x*float(M_PI_2)):x*x;
  return x+(other-x)*float(std::abs(curve));
}

bool prepareCrossfade(const AudioClip& left, AudioClip& right, const TempoMap& tm, int rate) {
  if (std::abs(left.t.end-right.t.start)>1e-8 || left.t.loopOn || right.t.loopOn ||
      left.t.disabled || right.t.disabled || right.fadeIn>0) return false;
  bool automatic=right.crossfadeIn==0 && left.defaultFadeOut && right.defaultFadeIn && !left.fadeOut;
  if (!automatic && !(right.crossfadeIn==1 && left.fadeOut>0)) return false;
  auto count=fadeSamples(left,tm,rate).second;
  if (count<2) return false;
  double seconds=double(count)/rate;
  double start=tm.beat(tm.seconds(right.t.start)-seconds);
  double pre=right.warped ? right.t.start-start : right.sourceBpm>0 ? (right.t.start-start)*60/right.sourceBpm : seconds;
  double position=right.t.loopStart+right.t.startRelative-pre;
  if (right.warped) position=warpSeconds(right.warp,position,tm.tempoAt(start));
  if (position < -0.5/rate || start < -0.5/rate) return false;
  right.t.start=start;
  right.t.startRelative-=pre;
  right.fadeIn=right.warped?pre:seconds;
  right.curveIn=left.curveOut;
  right.defaultFadeIn=false;
  return true;
}

std::shared_ptr<RenderedAudio> renderClip(const AudioClip& c, const TempoMap& tm, int rate, AudioFileCache& files,
                                          const std::atomic<bool>* cancel) {
  auto r = std::make_shared<RenderedAudio>();
  int64_t s0, s1;
  clipSpan(c, tm, rate, s0, s1);
  r->start = s0;
  int64_t n = std::max<int64_t>(0, s1 - s0);
  if(n>int64_t(maxFrames)) { r->error="Region too long at this sample rate"; return r; }
  std::string err;
  // Aligned stems need just one allocation and one sequential decode. The
  // rendered buffers own those samples, including when backed by disk.
  bool whole=!c.warped && !c.t.loopOn && !c.pitchCoarse && !c.pitchFine && !c.sourceBpm &&
             !c.t.loopStart && !c.t.startRelative && c.fileRate==rate && c.fileFrames==n &&
             std::abs(tm.seconds(c.t.start)*rate-s0)<1.e-6;
  if(whole) {
    auto data=decodeFile(c.path,&err);
    if(!data || data->rate!=rate || data->frames()!=size_t(n)) {
      r->error=err.empty()?"Source rate or duration has changed":err;return r;
    }
    r->method="unwarped";
    r->L=std::move(data->L);r->R=std::move(data->R);
  } else {
  AudioPtr src = files.get(c.path, rate, &err);
  if (!src) { r->error = err; r->method = "missing"; return r; }
  r->L.assign(size_t(n), 0.f);
  r->R.assign(size_t(n), 0.f);
  const double fs = rate;
  const double clipStartSec = tm.seconds(c.t.start);
  const double transpose = c.pitchCoarse + c.pitchFine / 100.0;
  const double fallbackBpm = tm.tempoAt(c.t.start);

  // source position (in samples at `rate`) for song sample k; also reports loop wraps
  auto srcPos = [&](int64_t k, bool& wrapped) -> double {
    double sec = double(k) / fs;
    if (!c.warped) {
      double x = c.t.loopStart + c.t.startRelative + (sec - clipStartSec)*(c.sourceBpm>0?fallbackBpm/c.sourceBpm:1.);
      wrapped = false;
      if (c.t.loopOn && c.t.loopEnd > c.t.loopStart && x >= c.t.loopEnd) {
        x = c.t.loopStart + std::fmod(x - c.t.loopStart, c.t.loopEnd - c.t.loopStart);
        wrapped = true;
      }
      return x * fs;
    }
    double cb = clipLocal(c.t, tm.beat(sec), wrapped);
    return warpSeconds(c.warp, cb, fallbackBpm) * fs;
  };

  // split into contiguous segments at loop wraps
  std::vector<std::pair<int64_t, int64_t>> segs;
  {
    int64_t a = 0;
    bool w0, w1;
    double prev = srcPos(s0, w0);
    const int64_t step = 64;
    for (int64_t k = step; k < n; k += step) {
      double p = srcPos(s0 + k, w1);
      if (p < prev - 1.0) {   // jumped back: find the exact sample
        int64_t lo = k - step, hi = k;
        double plo = srcPos(s0 + lo, w0);
        for (int64_t j = lo + 1; j <= hi; ++j) {
          double pj = srcPos(s0 + j, w1);
          if (pj < plo - 1.0) { segs.push_back({a, j}); a = j; break; }
          plo = pj;
        }
      }
      prev = p;
    }
    segs.push_back({a, n});
  }

  // classify: identity ratio + no transpose -> direct read. Freeze files are warped to the
  // song's own tempo map; tiny differences between Live's tempo-ramp integration and ours
  // (< 0.1 %, under 2 cents) are read sample-accurately instead of time-stretched.
  bool identity = transpose == 0;
  if (c.warped) {
    bool w;
    double dev = 0;
    for (int64_t k = 0; k + 1 < n; k += 512) {
      int64_t k1 = std::min(n - 1, k + 512);
      double d = srcPos(s0 + k1, w) - srcPos(s0 + k, w);
      if (w) continue;   // loop wrap
      dev = std::max(dev, std::fabs(d / double(k1 - k) - 1.0));
    }
    r->maxRatioDev = dev;
    if (dev > 1e-3) identity = false;
  }
  const bool repitch = c.warped && c.warpMode == WarpMode::RePitch;
  const bool stretch=c.sourceBpm>0 && std::abs(c.sourceBpm-fallbackBpm)>1.e-7;
  r->method = !c.warped ? (transpose == 0 && !stretch ? "unwarped" : "stretch") : identity ? "direct" : repitch ? "repitch" : "stretch";

  for (const auto& seg : segs) {
    const int64_t a = seg.first, b = seg.second;
    if (cancel && cancel->load()) { r->error = "cancelled"; return r; }
    if (r->method == "direct" || r->method == "unwarped" || r->method == "repitch") {
      bool w;
      double factor = repitch && transpose != 0 ? std::pow(2.0, transpose / 12.0) : 1.0;
      double base = srcPos(s0 + a, w);
      for (int64_t k = a; k < b; ++k) {
        double p = srcPos(s0 + k, w);
        if (factor != 1.0) p = base + (p - base) * factor;
        r->L[size_t(k)] = readAt(src->L, p);
        r->R[size_t(k)] = readAt(src->R, p);
      }
      continue;
    }
    // Signalsmith Stretch with a time-varying ratio
    signalsmith::stretch::SignalsmithStretch<float> st;
    st.presetDefault(2, float(fs));
    if (transpose != 0) st.setTransposeSemitones(float(transpose));
    const int inLat = st.inputLatency(), outLat = st.outputLatency();
    bool w;
    double p0 = srcPos(s0 + a, w);
    double p1 = srcPos(s0 + std::min(b - 1, a + 1024), w);
    double rate0 = std::max(1e-3, (p1 - p0) / std::max<int64_t>(1, std::min(b - 1, a + 1024) - a));
    auto posAt = [&](int64_t j) {   // processing position for segment output index j (may be < a or >= b)
      if (j < a) return p0 + double(j - a) * rate0;
      if (j >= b) {
        double pe = srcPos(s0 + b - 1, w);
        double pe0 = srcPos(s0 + std::max(a, b - 1025), w);
        double re = (pe - pe0) / std::max<int64_t>(1, (b - 1) - std::max(a, b - 1025));
        return pe + double(j - (b - 1)) * re;
      }
      return srcPos(s0 + j, w);
    };
    std::vector<float> inL, inR, outL, outR;
    auto feed = [&](double from, int count) {
      inL.assign(size_t(std::max(0, count)), 0.f);
      inR.assign(size_t(std::max(0, count)), 0.f);
      long i0 = long(std::llround(from));
      for (int i = 0; i < count; ++i) {
        long s = i0 + i;
        if (s >= 0 && s < long(src->frames())) { inL[size_t(i)] = src->L[size_t(s)]; inR[size_t(i)] = src->R[size_t(s)]; }
      }
    };
    feed(p0, inLat);
    float* in[2] = {inL.data(), inR.data()};
    st.seek(in, inLat, rate0);
    double fed = p0 + inLat;
    const int N = 512;
    int64_t produced = -outLat;   // output index relative to a (negative = pre-roll)
    outL.resize(N);
    outR.resize(N);
    while (produced < b - a) {
      if (cancel && cancel->load()) { r->error = "cancelled"; return r; }
      int64_t jEnd = a + produced + N;               // processing position target at chunk end
      double target = posAt(jEnd) + inLat;
      int inCount = std::max(0, int(std::llround(target - fed)));
      feed(fed, inCount);
      in[0] = inL.data(); in[1] = inR.data();
      float* out[2] = {outL.data(), outR.data()};
      st.process(in, inCount, out, N);
      fed += inCount;
      for (int i = 0; i < N; ++i) {
        int64_t j = produced + i;
        if (j >= 0 && j < b - a) { r->L[size_t(a + j)] = outL[size_t(i)]; r->R[size_t(a + j)] = outR[size_t(i)]; }
      }
      produced += N;
    }
  }

  }

  // Complementary linear ramps keep a continuous source flat through a split.
  // This is our interpolation, not a fitted model of Live's skew/slope law.
  auto [fin,fout]=fadeSamples(c,tm,rate);
  for (int64_t k=0;k<fin;++k) {
    float g=fin>1 ? fadeGain(float(k)/float(fin-1),c.curveIn) : 0;
    r->L[size_t(k)]*=g; r->R[size_t(k)]*=g;
  }
  for (int64_t k=0;k<fout;++k) {
    float g=fout>1 ? fadeGain(float(k)/float(fout-1),c.curveOut) : 0;
    r->L[size_t(n-1-k)]*=g; r->R[size_t(n-1-k)]*=g;
  }

  // waveform peaks
  size_t blocks = size_t((n + RenderedAudio::kPeakBlock - 1) / RenderedAudio::kPeakBlock);
  r->peaks.resize(blocks * 2);
  for (size_t bI = 0; bI < blocks; ++bI) {
    float lo = 0, hi = 0;
    size_t e = std::min(size_t(n), (bI + 1) * RenderedAudio::kPeakBlock);
    for (size_t k = bI * RenderedAudio::kPeakBlock; k < e; ++k) {
      float v = 0.5f * (r->L[k] + r->R[k]);
      lo = std::min(lo, v); hi = std::max(hi, v);
    }
    r->peaks[2 * bI] = lo;
    r->peaks[2 * bI + 1] = hi;
    r->peak = std::max({r->peak, -lo, hi});
  }
  return r;
}

// ---- background renderer ------------------------------------------------------------
ClipRenderer::ClipRenderer(int threads) {
  for (int i = 0; i < threads; ++i) threads_.emplace_back([this] { worker(); });
}

ClipRenderer::~ClipRenderer() {
  {
    std::lock_guard<std::mutex> lk(m_);
    stop_ = true;
    q_.clear();
  }
  cv_.notify_all();
  for (auto& t : threads_) t.join();
}

void ClipRenderer::submit(uint64_t gen, AudioClip clip, std::shared_ptr<const TempoMap> tm, int rate, Done done) {
  {
    std::lock_guard<std::mutex> lk(m_);
    q_.push_back({gen, std::move(clip), std::move(tm), rate, std::move(done)});
    ++pending_;
  }
  cv_.notify_one();
}

void ClipRenderer::cancelBefore(uint64_t gen) {
  {
    // after this returns no callback of an older generation can run (or still be running)
    std::lock_guard<std::mutex> lk(done_);
    minGen_ = gen;
  }
  std::lock_guard<std::mutex> lk(m_);
  size_t before = q_.size();
  q_.erase(std::remove_if(q_.begin(), q_.end(), [&](const Job& j) { return j.gen < gen; }), q_.end());
  pending_ -= int(before - q_.size());
}

// ---- disk cache for time-stretched renders (the only slow path) ------------------------
// Key: everything that determines the output. Stored under <data>/cache/renders, bounded.
static std::string cacheKey(const AudioClip& c, const TempoMap& tm, int rate) {
  std::error_code ec;
  auto mt = std::filesystem::last_write_time(c.path, ec).time_since_epoch().count();
  uint64_t h = 1469598103934665603ULL;
  auto mix = [&](const void* p, size_t n) {
    for (size_t i = 0; i < n; ++i) { h ^= ((const uint8_t*)p)[i]; h *= 1099511628211ULL; }
  };
  mix(c.path.data(), c.path.size());
  mix(&mt, sizeof mt);
  double v[] = {c.t.start, c.t.end, c.t.loopStart, c.t.loopEnd, c.t.startRelative, double(c.t.loopOn), double(c.warped),
                double(int(c.warpMode)), c.pitchCoarse, c.pitchFine, c.fadeIn, c.fadeOut,
                double(c.defaultFadeIn), double(c.defaultFadeOut), double(rate)};
  mix(v, sizeof v);
  if(c.sourceBpm || c.curveIn || c.curveOut) {
    double native[]={c.sourceBpm,c.curveIn,c.curveOut};
    mix(native,sizeof native);
  }
  for (auto& w : c.warp) mix(&w, sizeof w);
  for (double b = c.t.start; b <= c.t.end + 1; b += 4) { double sec = tm.seconds(b); mix(&sec, sizeof sec); }
  char buf[32];
  std::snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
  return buf;
}

static std::shared_ptr<RenderedAudio> cacheLoad(const std::string& key) {
  auto path = std::filesystem::path(dataDir()) / "cache" / "renders" / (key + ".tgpr");
  std::ifstream f(path, std::ios::binary);
  if (!f) return nullptr;
  auto r = std::make_shared<RenderedAudio>();
  uint64_t n = 0, np = 0;
  f.read((char*)&r->start, 8); f.read((char*)&n, 8); f.read((char*)&np, 8); f.read((char*)&r->peak, 4);
  std::error_code ec;
  if(!f || n>maxFrames || np!=2*((n+255)/256) ||
     std::filesystem::file_size(path,ec)!=28+n*8+np*4 || ec) return nullptr;
  r->L.resize(n); r->R.resize(n); r->peaks.resize(np);
  f.read((char*)r->L.data(), std::streamsize(n * 4)); f.read((char*)r->R.data(), std::streamsize(n * 4));
  f.read((char*)r->peaks.data(), std::streamsize(np * 4));
  if (!f) return nullptr;
  r->method = "stretch (cached)";
  return r;
}

static void cacheStore(const std::string& key, const RenderedAudio& r) {
  auto dir = std::filesystem::path(dataDir()) / "cache" / "renders";
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  // Serialise only cache writers. Never block a clip waiting for the disk cache.
  struct Lock {
    int fd;
    ~Lock() { if (fd >= 0) close(fd); }
  } lock{open(dir.c_str(), O_RDONLY)};
  if (ec || lock.fd < 0 || flock(lock.fd, LOCK_EX | LOCK_NB)) return;
  constexpr uintmax_t cap = 8ull << 30;
  uintmax_t incoming = 28 + (r.L.size() + r.R.size() + r.peaks.size()) * sizeof(float);
  auto available = std::filesystem::space(dir, ec).available;
  if (ec || incoming > cap || incoming > available || available - incoming < ScratchJob::floorBytes()) return;
  auto path = dir / (key + ".tgpr");
  if (std::filesystem::exists(path, ec) || ec) return;
  uintmax_t total = 0;
  std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
  for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
    if (e.path().extension() != ".tgpr" || !e.is_regular_file(ec)) continue;
    auto bytes = e.file_size(ec);
    if (ec) return;
    total += bytes;
    files.push_back({e.last_write_time(ec), e.path()});
    if (ec) return;
  }
  std::sort(files.begin(), files.end());
  for (auto& [t, p] : files) {
    if (total + incoming <= cap) break;
    auto bytes = std::filesystem::file_size(p, ec);
    if (ec || !std::filesystem::remove(p, ec)) return;
    total -= bytes;
  }
  if (ec || total + incoming > cap) return;
  auto tmp = path.string() + ".partial";
  std::ofstream f(tmp, std::ios::binary);
  uint64_t n = r.L.size(), np = r.peaks.size();
  f.write((const char*)&r.start, 8); f.write((const char*)&n, 8); f.write((const char*)&np, 8); f.write((const char*)&r.peak, 4);
  f.write((const char*)r.L.data(), std::streamsize(n * 4)); f.write((const char*)r.R.data(), std::streamsize(n * 4));
  f.write((const char*)r.peaks.data(), std::streamsize(np * 4));
  f.close();
  if (f) std::filesystem::rename(tmp, path, ec);
  if (!f || ec) std::filesystem::remove(tmp, ec);
}

void ClipRenderer::worker() {
  for (;;) {
    Job job;
    {
      std::unique_lock<std::mutex> lk(m_);
      cv_.wait(lk, [&] { return stop_ || !q_.empty(); });
      if (stop_) return;
      job = std::move(q_.front());
      q_.pop_front();
    }
    if (job.gen >= minGen_.load()) {
      std::atomic<bool> cancel{false};
      std::shared_ptr<RenderedAudio> r;
      try {
        std::string key = cacheKey(job.clip, *job.tm, job.rate);
        r = cacheLoad(key);
        if (!r) {
          r = renderClip(job.clip, *job.tm, job.rate, files_, &cancel);
          if (r->method == "stretch" && r->error.empty()) cacheStore(key, *r);
        }
      } catch(const std::exception& e) {
        r=std::make_shared<RenderedAudio>();
        r->error=e.what();
      }
      std::lock_guard<std::mutex> lk(done_);
      if (job.gen >= minGen_.load()) job.done(r);
    }
    --pending_;
  }
}

}  // namespace tgp
