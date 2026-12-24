// The engine: one Song at a time, the transport, the audio device, offline rendering.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "engine/audio_io.h"
#include "engine/monitor_capture.h"
#include "engine/clip_render.h"
#include "engine/song.h"

namespace tgp {
class PluginInstance;

// How an offline render reproduces the history before its range. Continuous playback hears
// notes that began earlier and tails of earlier sound; a section render plays that history
// first (and discards it) so the section sounds the same as the same slice of the song.
struct RenderOptions {
  // Seconds of history played before the range, extended back to the onset of any note
  // still held then. < 0: automatic, the longer of kDefaultHistorySeconds and the longest
  // tail the devices report (capped at kMaxHistorySeconds). Infinity: from the song start.
  // 0: no history at all, not even held notes (the old behaviour; diagnostic comparisons only).
  double historySeconds = -1;
  double outputGain = 1;
  // If set, pass each latency-compensated block to the sink instead of
  // allocating a song-sized output pair. Exceptions restore the transport.
  std::function<void(const float*,const float*,int)> sink;
  // Scoped offline observer installed only after suspending the audio callback.
  std::function<void(int,int64_t,const float*,const float*,int)> trackTap;
  static constexpr double kDefaultHistorySeconds = 8;
  static constexpr double kMaxHistorySeconds = 30;
};

// What the last offline render did (for reports and tests).
struct RenderReport {
  double historySeconds = 0;   // audio processed and discarded before the range
  int64_t fromSample = 0, startSample = 0, endSample = 0;
};

class Engine {
 public:
  MonitorCapture monitor;
  Engine();
  ~Engine();

  // ---- device
  bool openDevice(const std::string& uid, double rate, int bufferFrames, std::string& err);
  void closeDevice();
  AudioIO& io() { return io_; }
  double sampleRate() const { return rate_; }
  int maxBlock() const { return maxBlock_; }
  void setOfflineRate(double r) { if (!io_.running()) rate_ = r; }

  // ---- song (UI thread)
  bool load(std::shared_ptr<LiveSet> set, const std::function<void(const std::string&)>& progress,
            std::string& err, bool discoverPlugins=true);
  void unload();
  // Main thread, including effects hosted in nested racks.
  void visitPlugins(const std::function<void(int,Device&,PluginInstance&)>& visit);
  bool flushPluginEdits();
  bool rememberPlugins(int track=-1);
  // Structural edit (tracks, devices, clips changed in the document): rebuild the graph,
  // keeping every running plugin and every finished clip render. A short audio gap only.
  // `mutate` runs while audio is paused, before the graph is rebuilt: the only safe place
  // to change the document's structure (remove a device the audio thread is using, ...).
  void rebuild(const std::function<void(const std::string&)>& progress = {}, const std::function<void()>& mutate = {});
  Song* song() const { return songOwned_.get(); }
  std::shared_ptr<LiveSet> set() const { return songOwned_ ? songOwned_->set : nullptr; }

  // ---- transport
  void play();
  void audition(int track, int key, int velocity);
  void stop();
  bool playing() const { return playing_.load(); }
  void locate(double beat);
  double beat() const;            // transport position (what is being processed)
  double audibleBeat() const;     // position heard now (minus latency compensation + device latency)
  int64_t sample() const { return pos_.load(); }
  int64_t audibleSample() const;
  uint64_t meterEpoch() const { return meterEpoch_.load(); }
  void setLoop(bool on, double startBeat, double endBeat);
  bool loopOn() const { return loopOn_.load(); }
  double loopStart() const { return loopStartBeat_; }
  double loopEnd() const { return loopEndBeat_; }
  float cpuLoad() const { return cpu_.load(); }
  int overloads() const { return overloads_.load(); }      // callbacks that missed their deadline
  void setOutputMuted(bool m) { outMuted_ = m; }            // developer: run everything, output silence
  ClipRenderer& renderer() { return renderer_; }

  // ---- offline render (pauses live processing while it runs)
  bool renderToFile(const std::string& path, double startBeat, double endBeat, std::string& err,
                    const std::function<void(float)>& progress = {}, const RenderOptions& opt = {});
  bool renderToBuffers(double startBeat, double endBeat, std::vector<float>& L, std::vector<float>& R, std::string& err,
                       const std::function<void(float)>& progress = {}, const RenderOptions& opt = {});
  const RenderReport& lastRender() const { return lastRender_; }

  // ---- audio thread
  void audioCallback(float* L, float* R, int n);

 private:
  void waitForCallback();
  void processBlock(Song& s, float* L, float* R, int n, bool offline);

  AudioIO io_;
  ClipRenderer renderer_{4};
  std::unique_ptr<Song> songOwned_;
  std::atomic<Song*> live_{nullptr};
  std::atomic<uint64_t> callbacks_{0};
  std::atomic<bool> paused_{false};
  std::atomic<bool> playing_{false};
  std::atomic<bool> stopNotes_{false};
  std::atomic<int64_t> pos_{0};
  std::atomic<uint64_t> meterEpoch_{1};
  std::atomic<bool> wrapped_{false};
  std::atomic<int64_t> seek_{-1};
  std::atomic<bool> loopOn_{false};
  std::atomic<int64_t> loopStartS_{0}, loopEndS_{0};
  double loopStartBeat_ = 0, loopEndBeat_ = 16;
  std::atomic<float> cpu_{0};
  std::atomic<int> overloads_{0};
  std::atomic<bool> outMuted_{false};
  double rate_ = 48000;
  int maxBlock_ = 1024;
  uint64_t generation_ = 0;
  RenderReport lastRender_;
};

}  // namespace tgp
