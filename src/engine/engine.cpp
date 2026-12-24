#include "engine/engine.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <filesystem>
#include <chrono>
#include <cmath>
#include <cstring>
#include <thread>

#include "devices/devices.h"
#include "io/audio_file.h"
#include "plugins/plugin.h"

#include "dr_wav.h"

namespace tgp {

Engine::Engine() = default;

Engine::~Engine() {
  closeDevice();
  unload();
}

bool Engine::openDevice(const std::string& uid, double rate, int bufferFrames, std::string& err) {
  closeDevice();
  // The first callback must not consume the old graph at the new sample rate.
  paused_=true;
  struct Resume {std::atomic<bool>& paused;~Resume(){paused=false;}} resume{paused_};
  bool ok = io_.open(uid, rate, bufferFrames, [this](float* L, float* R, int n) { audioCallback(L, R, n); }, err, songOwned_ && rate==0 && uid.empty()?rate_:0);
  if (!ok) return false;
  if (std::abs(io_.rate() - rate_) > 0.5 && songOwned_) {
    // A headless project can already have unsaved edits and a loop selection.
    if(!rememberPlugins()) {
      closeDevice();
      err="A plug-in could not preserve its settings for the sample rate change.";
      return false;
    }
    double where=beat(), start=loopStart(), end=loopEnd();
    bool loop=loopOn(), running=playing();
    auto s = songOwned_->set;
    rate_ = io_.rate();
    if(!load(s,{},err,false)) {closeDevice();return false;}
    setLoop(loop,start,end);
    locate(where);
    if(running) play();
  }
  rate_ = io_.rate();
  return true;
}

void Engine::closeDevice() { io_.close(); }

void Engine::visitPlugins(const std::function<void(int,Device&,PluginInstance&)>& visit) {
  if(!songOwned_) return;
  for(int index=0;index<int(songOwned_->tracks.size());++index) {
    for(auto& root:songOwned_->tracks[index]->chain) if(root && root->model) {
      auto walk=[&](auto&& self,Device& device)->void {
        if(device.kind==DeviceKind::Rack) {
          for(auto& c:device.chains) for(auto& child:c->devices) self(self,*child);
        } else if(device.kind!=DeviceKind::Native) {
          if(auto* p=dynamic_cast<PluginProcessor*>(root->find(&device))) visit(index,device,p->plugin());
        }
      };
      walk(walk,*root->model);
    }
  }
}

bool Engine::flushPluginEdits() {
  std::vector<PluginInstance*> pending;
  visitPlugins([&](int,Device&,PluginInstance& plugin) {
    if(plugin.editsPending()) pending.push_back(&plugin);
  });
  if(pending.empty()) return true;
  const bool alreadyPaused=paused_.exchange(true);
  struct Resume {std::atomic<bool>& flag;bool value;~Resume(){flag=value;}} resume{paused_,alreadyPaused};
  if(!alreadyPaused) waitForCallback();
  for(auto* plugin:pending) if(!plugin->flushEdits()) return false;
  return true;
}

bool Engine::rememberPlugins(int track) {
  if(!flushPluginEdits()) return false;
  bool ok=true;
  visitPlugins([&](int index,Device& d,PluginInstance& plugin) {
    if((track>=0 && track!=index) || plugin.info().key()!=d.plugin.key()) return;
    std::vector<uint8_t> a,b;
    if(plugin.getState(a,b)) {d.state=std::move(a);d.state2=std::move(b);}
    else ok=false;
  });
  return ok;
}

void Engine::waitForCallback() {
  if (!io_.running()) return;
  uint64_t c = callbacks_.load();
  for (int i = 0; i < 400 && callbacks_.load() < c + 2; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(2));
}

void Engine::unload() {
  playing_ = false;
  live_.store(nullptr);
  waitForCallback();
  renderer_.cancelBefore(++generation_);
  songOwned_.reset();   // plugins torn down here, on the UI thread (frees UAD DSP)
}

bool Engine::load(std::shared_ptr<LiveSet> set, const std::function<void(const std::string&)>& progress,
                  std::string& err, bool discoverPlugins) {
  unload();
  auto& plugins=PluginHost::get();
  if(discoverPlugins && (!set->nativeProject || (set->usesPlugins && !plugins.prepareAddons(*set))) &&
     !plugins.scanned()) plugins.scan(progress);
  if (io_.running()) rate_ = io_.rate();
  maxBlock_ = std::max(1024, io_.running() ? io_.bufferFrames() : 1024);
  try {
    songOwned_ = std::make_unique<Song>(set, rate_, maxBlock_, makeDeviceProcessor, progress);
  } catch (std::exception& e) {
    err = e.what();
    return false;
  }
  songOwned_->startRendering(renderer_, generation_);
  setLoop(set->loopOn, set->loopStart, set->loopStart + set->loopLength);
  seek_ = -1;
  stopNotes_ = false;
  wrapped_ = false;
  ++meterEpoch_;
  pos_ = 0;
  live_.store(songOwned_.get());
  return true;
}

void Engine::rebuild(const std::function<void(const std::string&)>& progress, const std::function<void()>& mutate) {
  if (!songOwned_) return;
  live_.store(nullptr);
  waitForCallback();
  renderer_.cancelBefore(++generation_);
  ReusePool pool;
  for (auto& t : songOwned_->tracks)
    for (auto& p : t->chain) {
      p->release(pool);
      Device* m = p->model;
      pool.emplace_back(m, std::move(p));
    }
  Song::RenderCache renders;
  songOwned_->collectRenders(renders);
  if (mutate) mutate();
  auto set = songOwned_->set;
  bool loop = loopOn_;
  setReusePool(&pool);
  auto fresh = std::make_unique<Song>(set, rate_, maxBlock_, makeDeviceProcessorReuse, progress);
  setReusePool(nullptr);
  songOwned_ = std::move(fresh);   // the old song (and any processor not reused) goes here
  songOwned_->notesOff = true;  // a deleted note may have lost its scheduled note-off
  pool.clear();
  songOwned_->startRendering(renderer_, generation_, &renders, pos_.load());
  setLoop(loop, loopStartBeat_, loopEndBeat_);
  live_.store(songOwned_.get());
}

void Engine::play() {
  if (!songOwned_) return;
  playing_ = true;
}

void Engine::audition(int track,int key,int velocity) {
  if(!songOwned_ || playing_ || paused_ || track<0 || track>=songOwned_->firstReturn || key<0 || key>127) return;
  auto& t=*songOwned_->tracks[size_t(track)];
  if(t.type!=TrackType::Midi || t.model->frozen) return;
  t.audition.store(key | (std::clamp(velocity,1,127)<<8),std::memory_order_release);
}

void Engine::stop() {
  if (playing_.exchange(false)) { stopNotes_ = true; ++meterEpoch_; }
  if (songOwned_) songOwned_->resetAutomationToManual();
}

void Engine::locate(double beat) {
  if (!songOwned_) return;
  int64_t s = int64_t(std::llround(songOwned_->tempo->seconds(std::max(0.0, beat)) * rate_));
  if (io_.running()) seek_ = s;
  else { pos_ = s; wrapped_ = false; ++meterEpoch_; }
}

double Engine::beat() const {
  if (!songOwned_) return 0;
  return songOwned_->tempo->beat(double(pos_.load()) / rate_);
}

double Engine::audibleBeat() const {
  if (!songOwned_) return 0;
  return songOwned_->tempo->beat(double(audibleSample()) / rate_);
}

int64_t Engine::audibleSample() const {
  auto pos = pos_.load();
  if (!songOwned_ || !playing_) return pos;
  pos -= songOwned_->totalLatency + io_.outputLatencyFrames();
  const auto a = loopStartS_.load(), b = loopEndS_.load();
  if (wrapped_ && loopOn_ && pos < a && b > a) pos = b - 1 - (a - pos - 1) % (b - a);
  return std::max<int64_t>(0, pos);
}

void Engine::setLoop(bool on, double a, double b) {
  wrapped_ = false;
  loopStartBeat_ = a;
  loopEndBeat_ = std::max(a + 0.25, b);
  if (songOwned_) {
    loopStartS_ = int64_t(songOwned_->tempo->seconds(loopStartBeat_) * rate_);
    loopEndS_ = int64_t(songOwned_->tempo->seconds(loopEndBeat_) * rate_);
  }
  loopOn_ = on;
}

void Engine::processBlock(Song& s, float* L, float* R, int n, bool offline) {
  TransportInfo ti;
  ti.sampleRate = rate_;
  ti.blockSize = n;
  ti.playing = playing_.load();
  ti.offline = offline;
  ti.songSample = pos_.load(std::memory_order_relaxed);
  double sec = double(ti.songSample) / rate_;
  ti.beat = s.tempo->beat(sec);
  ti.tempo = s.tempo->tempoAt(ti.beat);
  ti.sigNum = s.set->sigNum;
  ti.sigDen = s.set->sigDen;
  if (stopNotes_.exchange(false)) s.notesOff = true;
  s.process(ti, L, R, n, offline ? 0 : meterEpoch_.load());
  if (ti.playing && !offline) monitor.push(L, R, n, ti.songSample - s.totalLatency, meterEpoch_.load());
  if (ti.playing) pos_.store(ti.songSample + n, std::memory_order_relaxed);
}

void Engine::audioCallback(float* L, float* R, int n) {
  auto t0 = std::chrono::steady_clock::now();
  Song* s = live_.load(std::memory_order_acquire);
  if (!s || paused_.load()) {
    std::memset(L, 0, size_t(n) * 4);
    std::memset(R, 0, size_t(n) * 4);
    callbacks_.fetch_add(1);
    return;
  }
  int64_t sk = seek_.exchange(-1);
  if (sk >= 0) {
    pos_ = sk;
    wrapped_ = false;
    s->notesOff = true;
    ++meterEpoch_;
  }
  int done = 0;
  while (done < n) {
    int chunk = std::min(n - done, s->maxBlock);
    if (playing_ && loopOn_) {
      int64_t p = pos_.load(), le = loopEndS_.load();
      const auto ls = loopStartS_.load();
      if (le > ls && p >= le) {
        pos_ = p = ls;
        wrapped_ = true;
        s->notesOff = true;
        ++meterEpoch_;
      }
      if (p < le && p + chunk > le) chunk = int(le - p);
    }
    processBlock(*s, L + done, R + done, chunk, false);
    done += chunk;
  }
  if (outMuted_) { std::memset(L, 0, size_t(n) * 4); std::memset(R, 0, size_t(n) * 4); }
  auto dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  float load = float(dt / (double(n) / rate_));
  if (load > 1.0f) overloads_.fetch_add(1);
  cpu_.store(0.9f * cpu_.load() + 0.1f * load);
  callbacks_.fetch_add(1);
}

bool Engine::renderToBuffers(double a, double b, std::vector<float>& L, std::vector<float>& R, std::string& err,
                             const std::function<void(float)>& progress, const RenderOptions& opt) {
  Song* s = songOwned_.get();
  if (!s) { err = "no song loaded"; return false; }
  if (!std::isfinite(a) || !std::isfinite(b) || b<=a) {err="Choose a nonempty range";return false;}
  // wait for warped clips to be ready
  while (renderer_.pending() > 0) {
    if (progress) progress(-1.f);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  if (s->set->nativeProject) for(auto& t:s->tracks) {
    auto speaker=t->model->mixer.speaker;
    if(speaker && speaker->automation.empty() && speaker->value<=.5) continue;
    for(auto& p:t->chain) if(p && !p->loaded() && p->model && p->model->on && p->model->on->value>.5) {
      err="Load or bypass “"+p->model->displayName+"” on “"+t->name+"” before exporting";return false;
    }
    for(auto& rc:t->clips) {
      const auto* audio=rc->audio.load(std::memory_order_acquire);
      if(!audio || !audio->error.empty() || audio->L.empty()) {
        err="Check the audio on “"+t->name+"” before exporting";
        return false;
      }
    }
  }
  const auto fromFrame=s->tempo->seconds(a)*rate_, untilFrame=s->tempo->seconds(b)*rate_;
  if(!(fromFrame>=0 && untilFrame>=fromFrame && untilFrame<INT64_MAX/2)) {
    err="Range exceeds the engine timeline";return false;
  }
  const int64_t start=std::llround(fromFrame),end=std::llround(untilFrame);
  if(end==start) {err="Choose a longer range";return false;}
  const size_t total = size_t(end - start);
  // Allocate before interrupting live playback. An allocation failure must
  // never leave the output permanently paused.
  if(!opt.sink) { L.assign(total,0.f); R.assign(total,0.f); }
  if(!flushPluginEdits()) {err="Could not commit pending plug-in settings";return false;}
  std::vector<float> bl(size_t(s->maxBlock)), br(size_t(s->maxBlock));
  paused_ = true;
  waitForCallback();
  bool wasPlaying = playing_.exchange(true);
  int64_t savedPos = pos_.load();
  auto previous=std::move(s->tap);
  auto restore=[&](Song* song) {
    song->tap=std::move(previous);
    song->notesOff=true;
    pos_=savedPos;
    playing_=wasPlaying;
    paused_=false;
  };
  std::unique_ptr<Song,decltype(restore)> playback(s,restore);
  std::vector<std::pair<PluginInstance*,int>> plugins;
  visitPlugins([&](int,Device&,PluginInstance& p){plugins.emplace_back(&p,p.renderErrors());});
  s->tap=opt.trackTap?opt.trackTap:previous;
  const int64_t lat = s->totalLatency;
  // History: begin early enough that notes held into the range and tails of earlier sound
  // are there (continuous playback has them). Everything before `start` is discarded.
  double hist = opt.historySeconds;
  if (hist < 0) hist = std::clamp(s->tailSeconds(), RenderOptions::kDefaultHistorySeconds, RenderOptions::kMaxHistorySeconds);
  const int64_t from = std::isinf(hist) ? 0 : hist == 0 ? start : s->historyStart(start, int64_t(std::llround(hist * rate_)));
  // Every render starts from silence: a second preview in this process sounds like the first.
  // Plugin resets do not silence every instrument (Prophet V3 keeps notes that were held when
  // the last render stopped), so first one block that plays nothing carries all-sound-off,
  // all-notes-off and a note-off for every key; then every device is reset. A separate block,
  // because some instruments (Mini V3) do not keep event order within one sample: a note-off
  // beside a note-on at the history's first sample could cancel it.
  pos_ = from;
  playing_ = false;
  s->notesOff = true;
  auto tap=std::move(s->tap);
  s->tap={};
  processBlock(*s, bl.data(), br.data(), s->maxBlock, true);
  s->tap=std::move(tap);
  playing_ = true;
  s->resetPlayback();
  s->resetAutomationToManual();
  pos_ = from;
  // what is processed at position p comes out `lat` samples later: output index p - lat - start
  const int64_t first = from - lat - start;
  int64_t produced = first;
  while (produced < int64_t(total)) {
    int chunk = s->maxBlock;
    processBlock(*s, bl.data(), br.data(), chunk, true);
    int lo=int(std::clamp<int64_t>(-produced,0,chunk));
    int hi=int(std::min<int64_t>(chunk,int64_t(total)-produced));
    if(hi>lo) {
      if(opt.sink) opt.sink(bl.data()+lo,br.data()+lo,hi-lo);
      else {
        std::copy_n(bl.data()+lo,hi-lo,L.data()+(produced+lo));
        std::copy_n(br.data()+lo,hi-lo,R.data()+(produced+lo));
      }
    }
    produced += chunk;
    if (progress) progress(float(produced - first) / float(std::max<int64_t>(1, int64_t(total) - first)));
  }
  for(auto& [plugin,errors]:plugins) if(plugin->renderErrors()!=errors) {
    err=plugin->info().name+" failed while rendering"+plugin->renderErrorDetail();return false;
  }
  lastRender_ = {double(start - from) / rate_, from, start, end};
  if(io_.running()) {
    // Never play a reverb or delay tail from the end of an exported song
    // when the stopped transport resumes.
    s->resetPlayback();
    s->resetAutomationToManual();
    ++meterEpoch_;
  }
  return true;
}

bool Engine::renderToFile(const std::string& path, double a, double b, std::string& err,
                          const std::function<void(float)>& progress, const RenderOptions& opt) {
  err.clear();
  if(!songOwned_ || !(b>a && a>=0)) {err="Choose a nonempty range";return false;}
  auto& tm=*songOwned_->tempo;
  double stop=tm.seconds(b)*rate_;
  if(!std::isfinite(stop) || stop>=double(INT64_MAX/8)) {err="WAV exceeds file system range";return false;}
  const int64_t frames=std::llround(stop)-std::llround(tm.seconds(a)*rate_);
  if(frames<=0){err="Choose a longer range";return false;}
  std::error_code ec;
  auto free=std::filesystem::space(std::filesystem::absolute(path).parent_path(),ec).available;
  if(!ec && uint64_t(frames)*8+128>free) {err="Insufficient space for the full WAV";return false;}
  drwav_data_format fmt{};
  fmt.container = frames>(UINT32_MAX-44)/8 ? drwav_container_rf64 : drwav_container_riff;
  fmt.format = DR_WAVE_FORMAT_IEEE_FLOAT;
  fmt.channels = 2;
  fmt.sampleRate = drwav_uint32(rate_);
  fmt.bitsPerSample = 32;
  drwav w{};
  auto* file=std::fopen(path.c_str(),"wbx");
  if(!file) {err="Choose an unused WAV path in a writable folder";return false;}
  auto write=[](void* dest,const void* data,size_t bytes) {
    return std::fwrite(data,1,bytes,static_cast<FILE*>(dest));
  };
  bool ok=drwav_init_write_sequential_pcm_frames(&w,&fmt,frames,write,file,nullptr);
  if(ok) {
    try {
      RenderOptions stream=opt;
      std::vector<float> block(size_t(maxBlock_)*2),left,right;
      int64_t written=0;
      stream.sink=[&](const float* l,const float* r,int n) {
        for(int j=0;j<n;++j) {
          if(!std::isfinite(l[j]) || !std::isfinite(r[j]))
            throw std::runtime_error("A device produced a non-finite sample");
          block[2*j]=l[j]*opt.outputGain;block[2*j+1]=r[j]*opt.outputGain;
          if(!std::isfinite(block[2*j]) || !std::isfinite(block[2*j+1])) throw std::runtime_error("Invalid output gain");
        }
        if(drwav_write_pcm_frames(&w,n,block.data())!=unsigned(n))
          throw std::runtime_error("WAV write failed. Check free space");
        written+=n;
        if(opt.sink) opt.sink(l,r,n);
      };
      ok=renderToBuffers(a,b,left,right,err,progress,stream) && written==frames;
    } catch(const std::exception& e) {err=e.what();ok=false;}
    if(drwav_uninit(&w)!=DRWAV_SUCCESS) ok=false;
  }
  if(std::fclose(file)!=0) ok=false;
  if(!ok) {
    std::filesystem::remove(path,ec);
    if(err.empty()) err="Could not finish the WAV file. Check free space and try again.";
  }
  return ok;
}

}  // namespace tgp
