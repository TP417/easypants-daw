// Arrangement audio clips rendered onto the song timeline at the engine rate, in the
// background. Playback is then a plain copy, so warping, tempo automation and sample-rate
// conversion never run on the audio thread.
//
//   arrangement beat -> clip-local beat (loop) -> source seconds (warp markers)
//   song sample k -> song seconds -> beat (tempo map) -> ... -> source sample
//
// Paths: "direct"   warp ratio 1 and no transposition: sample copy (bit-exact if aligned)
//        "stretch"  Signalsmith Stretch (MIT), any ratio/transposition
//        "repitch"  Re-Pitch mode: varispeed resampling (pitch follows speed)
//        "unwarped" source plays at its own speed
// Live's Beats/Tones/Texture/Complex/Complex Pro engines differ from Signalsmith; matching
// their output exactly is outside this implementation.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "engine/tempo_map.h"
#include "io/audio_file.h"
#include "model/model.h"

namespace tgp {

struct RenderedAudio {
  int64_t start = 0;          // first sample on the song timeline (song second 0 = sample 0)
  std::vector<float> L, R;
  static constexpr int kPeakBlock = 256;
  std::vector<float> peaks;   // (min, max) of (L+R)/2 per kPeakBlock samples
  std::string method, error;
  double maxRatioDev = 0;     // largest |source speed / song speed - 1| over the clip
  float peak = 0;             // largest |sample| (for waveform display scaling)
  int64_t end() const { return start + int64_t(L.size()); }
};

// Song-sample range a clip occupies.
void clipSpan(const AudioClip& c, const TempoMap& tm, int rate, int64_t& s0, int64_t& s1);
// Progress from silence to unity. -1 is a slow quadratic, 0 is linear,
// +1 is a constant-power sine when paired with the mirrored fade.
float fadeGain(float progress,double curve);
// Resolve an Arrangement join on a render copy. Source timing in the Set
// remains contiguous, and the audio thread simply sums the two render spans.
bool prepareCrossfade(const AudioClip& left, AudioClip& right, const TempoMap& tm, int rate);

std::shared_ptr<RenderedAudio> renderClip(const AudioClip& c, const TempoMap& tm, int rate,
                                          AudioFileCache& files, const std::atomic<bool>* cancel = nullptr);

class ClipRenderer {
 public:
  explicit ClipRenderer(int threads = 4);
  ~ClipRenderer();
  using Done = std::function<void(std::shared_ptr<RenderedAudio>)>;
  void submit(uint64_t generation, AudioClip clip, std::shared_ptr<const TempoMap> tm, int rate, Done done);
  void cancelBefore(uint64_t generation);   // drop queued jobs of older songs
  int pending() const { return pending_.load(); }
  AudioFileCache& files() { return files_; }

 private:
  struct Job { uint64_t gen; AudioClip clip; std::shared_ptr<const TempoMap> tm; int rate; Done done; };
  void worker();
  std::vector<std::thread> threads_;
  std::deque<Job> q_;
  std::mutex m_, done_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::atomic<uint64_t> minGen_{0};
  std::atomic<int> pending_{0};
  AudioFileCache files_;
};

}  // namespace tgp
