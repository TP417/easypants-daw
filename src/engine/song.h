// A LiveSet compiled for playback: processing order, buffers, device processors, routing
// and plugin delay compensation. Built on the UI thread; process() runs on the audio
// thread (or offline) and never allocates.
//
// Signal flow per track:
//   clips / instrument -> device chain -> volume, pan, track on, solo
//     -> sends (pre/post fader) to returns, -> output to its group or the Master
// Delay compensation: every summing input (group, return, Master) is delayed so all its
// inputs arrive aligned with the latest one; bypassed devices keep their latency.
#pragma once
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "engine/clip_render.h"
#include "engine/processor.h"
#include "engine/tempo_map.h"
#include "engine/track_meter.h"
#include "model/model.h"

namespace tgp {

struct RtClip {
  const AudioClip* clip = nullptr;
  std::unique_ptr<AudioClip> extended;
  int64_t s0 = 0, s1 = 0;               // song samples
  std::atomic<const RenderedAudio*> audio{nullptr};
  std::shared_ptr<RenderedAudio> keep;  // owner (guarded by Song::renderMutex)
};

struct RtMidi { int64_t sample; uint8_t status, d1, d2; };

struct RtTrack {
  TrackMeter meter;
  Track* model = nullptr;
  TrackType type = TrackType::Audio;
  std::string name;
  std::vector<std::unique_ptr<RtClip>> clips;    // by start
  std::vector<RtMidi> midi;                      // song-sample stamped, sorted
  std::vector<ProcessorPtr> chain;               // one per model device
  std::vector<DelayLine> bypass;                 // latency-keeping bypass per device
  int parent = -1;                               // index of group track, or -1 = Master
  int depth = 0;
  std::vector<float> L, R, inL, inR, tmpL, tmpR;
  int chainLatency = 0, outLatency = 0;
  DelayLine toParent, keyAlign, signalAlign;
  int duckKey=-1;
  std::vector<float> keyL,keyR;
  double reduction=0;
  std::vector<DelayLine> toReturn;
  float lastGainL = -1, lastGainR = -1;          // < 0: no block yet, start at the target (a muted track
                                                 // ramped in from 0 dB and leaked its first block)
  std::vector<float> lastSend;
  bool audible = true;                           // after solo logic (computed per block)
  std::vector<MidiEvent> blockEvents;
  // UI writes a single packed key and velocity. Only the audio thread owns
  // the current voice and its deadline.
  std::atomic<int> audition{-1};
  int auditionKey=-1, auditionLeft=0;
};

class Song {
 public:
  using Factory = std::function<ProcessorPtr(Device&, double sampleRate, int maxBlock, std::string& log)>;
  Song(std::shared_ptr<LiveSet> set, double sampleRate, int maxBlock, const Factory& factory,
       const std::function<void(const std::string&)>& progress);
  ~Song();

  void process(TransportInfo& ti, float* outL, float* outR, int n, uint64_t meterEpoch = 0);

  // background clip rendering
  using RenderCache = std::map<uint64_t, std::pair<std::pair<int64_t, int64_t>, std::shared_ptr<RenderedAudio>>>;
  void startRendering(ClipRenderer& r, uint64_t generation, const RenderCache* reuse = nullptr, int64_t nearSample = 0);
  void collectRenders(RenderCache& out);
  int clipsTotal() const { return clipsTotal_; }
  int clipsReady() const { return clipsReady_.load(); }

  std::shared_ptr<LiveSet> set;
  std::shared_ptr<const TempoMap> tempo;
  double sampleRate;
  int maxBlock;
  std::vector<std::unique_ptr<RtTrack>> tracks;   // set->tracks, then returns, then master (last)
  std::vector<int> order;                         // processing order
  int masterIndex = -1;
  int firstReturn = 0;
  int totalLatency = 0;
  std::vector<std::string> log;
  std::mutex renderMutex;
  void recomputeLatency();                        // after a plugin changes its latency (UI thread)
  void resetAutomationToManual();                 // when transport stops
  // Offline previews. resetPlayback() forgets every device's and delay line's history, so a
  // render does not depend on what was rendered before it in this process. historyStart()
  // is where processing must begin so that [start, ...) sounds as in continuous playback:
  // `tail` samples earlier, or earlier still at the first note-on of any note still held
  // then (a held note's onset cannot be recovered later). tailSeconds() is the longest
  // tail any device reports, along its track's chain and the returns and Master after it.
  void resetPlayback();   // (Engine::renderToBuffers first sends every instrument note-offs: see there)
  int64_t historyStart(int64_t start, int64_t tail) const;
  double tailSeconds() const;
  std::atomic<bool> notesOff{false};              // send all-notes-off to instruments next block
  // Offline only (stems): each track's post-fader output, every block, before it is summed.
  // `songSample` is the block's processing position: the audio is late there by the
  // track's own outLatency, so it belongs at song sample songSample - outLatency.
  std::function<void(int track, int64_t songSample, const float* L, const float* R, int n)> tap;

 private:
  void buildTrack(RtTrack& t, Track& m, const Factory& f);
  void processChain(RtTrack& t, const TransportInfo& ti, int n);
  int clipsTotal_ = 0;
  std::atomic<int> clipsReady_{0};
  std::vector<Param*> automated_;
  std::vector<float> sendL_, sendR_;
};

}  // namespace tgp
