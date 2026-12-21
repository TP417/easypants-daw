#include "ui/bridge.h"
#include <algorithm>
#include <cmath>

namespace tgp::ui {
namespace {
struct Page {
  State& s;
  double from, until;
  int resolution, points = 24000, clips = 2048;
  bool pending = false;
  NSMutableArray* items;

  NSMutableDictionary* begin(Track& track, const ClipTiming& t, NSString* kind) {
    if (clips <= 0 || t.start >= until || t.end <= from) return nil;
    --clips;
    NSMutableDictionary* item = [@{@"id": stringOf(s.session.handle(t.uid)), @"trackId": @(track.id), @"kind": kind,
      @"name": stringOf(t.name), @"start": @(t.start), @"end": @(t.end), @"disabled": @(t.disabled),
      @"offset": @(t.startRelative), @"loop": @(t.loopOn), @"loopStart": @(t.loopStart),
      @"loopEnd": @(t.loopEnd), @"frozen": @(track.frozen)} mutableCopy];
    [items addObject:item];
    return item;
  }

  void midi(Track& track, const MidiClip& clip) {
    auto& t = clip.t;
    auto item = begin(track, t, @"midi");
    if (!item) return;
    NSMutableArray* notes = [NSMutableArray array];
    item[@"notes"] = notes;
    double length = t.loopEnd - t.loopStart;
    bool loop = t.loopOn && length > 0;
    double first = t.loopStart + t.startRelative;
    auto segment = [&](double start, double local, double end) {
      if (end <= from || start >= until) return;
      for (const auto& n : clip.notes) {
        if (!points) return;
        double on = start + n.time - local, off = std::min({on + n.duration, end, t.end});
        if (n.time < local - 1e-9 || on < t.start - 1e-9 || on >= until || off <= from || off <= on) continue;
        [notes addObject:@[@(on), @(off - on), @(n.key), @(n.velocity), stringOf(std::to_string(n.noteId)),
                          @(n.enabled), @(n.probability), @(n.offVelocity), @(n.time), @(n.duration)]];
        --points;
      }
    };
    double next = t.start + t.loopEnd - first;
    segment(t.start, first, loop ? next : t.end);
    if (!loop || clip.notes.empty()) return;
    next += std::max(0., std::floor((from - next) / length)) * length;
    for (int i = 0; i < 4096 && next < std::min(until, t.end) && points; ++i, next += length)
      segment(next, t.loopStart, next + length);
  }

  void audio(RtTrack& track, const AudioClip& c, bool inactive) {
    auto item = begin(*track.model, c.t, @"audio");
    if (!item) return;
    double bpm=s.song()->tempo->tempoAt(c.t.start);
    bool linked=c.crossfadeIn || std::any_of(track.clips.begin(),track.clips.end(),[&](auto& other){
      return other->clip->crossfadeIn && std::abs(other->clip->t.start-c.t.end)<1e-8;
    });
    [item addEntriesFromDictionary:@{@"warped": @(c.warped), @"unit": c.warped ? @"beats" : @"seconds",
      @"canTrim": @(!linked && !c.protectedEdges && !c.t.loopOn && !c.warped && !c.pitchCoarse && !c.pitchFine &&
          !track.model->frozen && !c.t.disabled && s.song()->tempo->constant()),
      @"gain": @(c.gain), @"fades": @(c.fadeIn>0 || c.fadeOut>0), @"crossfade": @(linked),
      @"fadeIn": @(c.fadeBeats(true,bpm)), @"fadeOut": @(c.fadeBeats(false,bpm)),
      @"warpMode": @(int(c.warpMode)), @"inactive": @(inactive)}];
    if (inactive || c.t.disabled) return;
    const RenderedAudio* audio = nullptr;
    for (auto& rc : track.clips) if (rc->clip == &c) audio = rc->audio.load(std::memory_order_acquire);
    if (!audio) { pending = true; item[@"pending"] = @YES; return; }
    if (!audio->error.empty() || audio->L.empty()) { item[@"missing"] = @YES; return; }
    // The existing worker has already applied warp, fades and looping. Reduce
    // its immutable peak blocks in beat space without decoding or copying PCM.
    double a = std::max(from, c.t.start), b = std::min(until, c.t.end);
    int n = std::min(points, std::max(1, int(std::ceil(resolution * (b-a) / (until-from)))));
    if (!n) return;
    points -= n;
    NSMutableArray* peaks = [NSMutableArray arrayWithCapacity:n];
    auto block = [&](int i) {
      double sec = s.song()->tempo->seconds(a + (b-a)*i/n);
      return std::max(0., (sec * s.song()->sampleRate - audio->start) / RenderedAudio::kPeakBlock);
    };
    for (int j = 0; j < n; ++j) {
      float peak = 0;
      size_t end = std::min(audio->peaks.size(), size_t(std::ceil(block(j+1))) * 2);
      for (size_t k = size_t(block(j))*2; k < end; ++k) peak = std::max(peak, std::abs(audio->peaks[k]));
      [peaks addObject:@(int(std::round(100 * peak / std::max(.00001f, audio->peak))))];
    }
    item[@"peaks"] = peaks;
    item[@"from"] = @(a);
    item[@"until"] = @(b);
  }
};
}  // namespace

NSDictionary* visibleRange(State& s, double from, int bins) {
  Page p{s, from, from + 32, bins, 24000, 2048, false, [NSMutableArray array]};
  for (auto& rt : s.song()->tracks) {
    Track& t = *rt->model;
    for (auto& c : t.midiClips) p.midi(t, c);
    for (auto& c : t.audioClips) p.audio(*rt, c, t.frozen);
    if (t.frozen) for (auto& c : t.frozenClips) p.audio(*rt, c, false);
  }
  return @{@"clips": p.items, @"from": @(from), @"pending": @(p.pending),
           @"limited": @(!p.points || !p.clips)};
}
}  // namespace tgp::ui
