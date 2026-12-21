#include "ui/mix_effects.h"
#include "ui/bridge.h"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <filesystem>
#include <set>

using namespace tgp;
using namespace tgp::ui;

namespace {
bool number(id v, double low, double high, bool integer = false) {
  if (![v isKindOfClass:NSNumber.class] || CFGetTypeID((__bridge CFTypeRef)v) == CFBooleanGetTypeID()) return false;
  double d = [v doubleValue];
  return std::isfinite(d) && d >= low && d <= high && (!integer || std::floor(d) == d);
}
bool flag(id v) {
  return [v isKindOfClass:NSNumber.class] && CFGetTypeID((__bridge CFTypeRef)v) == CFBooleanGetTypeID();
}
bool token(id v) { return [v isKindOfClass:NSString.class] && [v length] && [v length] <= 80; }

NSArray* locks(const Track& t) {
  auto& m = t.mixer;
  NSMutableArray* out = [NSMutableArray array];
  if (!m.volume || !m.volume->automation.empty()) [out addObject:@"level"];
  if (!m.pan || !m.pan->automation.empty()) [out addObject:@"pan"];
  if (!m.speaker || !m.speaker->automation.empty() || t.type == TrackType::Master) [out addObject:@"mute"];
  if (!m.solo || !m.solo->automation.empty() || t.type == TrackType::Return || t.type == TrackType::Master)
    [out addObject:@"solo"];
  return out;
}

NSDictionary* mixState(Track& t) {
  auto read = [](const ParamPtr& p, double def) {
    return !p ? def : p->automation.empty() ? p->value : double(p->live.load());
  };
  auto& m = t.mixer;
  return @{@"id": @(t.id), @"level": @(ampToDb(read(m.volume, 1))), @"pan": @(100*read(m.pan, 0)),
           @"mute": @(read(m.speaker, 1) <= .5), @"solo": @(read(m.solo, 0) > .5)};
}

// Estimate one conservative level move from the selected passage. It is
// always an A/B proposal. A measurement cannot decide the artist's taste.
NSDictionary* balance(State& s,int index,NSString* key,NSString* instruction) {
  auto* track=s.track(index);
  if(!track || s.session.busy() || s.session.proposal || !track->mixer.volume || !track->mixer.pan ||
      !track->mixer.volume->automation.empty() || !track->mixer.pan->automation.empty())
    return @{@"error":@"Finish the current preview or choose a track with unlocked level and pan."};
  auto* song=s.song();
  if(song->clipsReady()<song->clipsTotal()) return @{@"error":@"Wait for the audio to load and try again."};
  auto range=s.session.focusRange();
  double from=range.valid()?range.from:0;
  double until=std::min({from+16.,range.valid()?range.to:from+16.,s.set->songEnd});
  if(until<=from) return @{@"error":@"Select a passage containing music first."};
  const auto rate=s.engine.sampleRate();
  const auto start=int64_t(song->tempo->seconds(from)*rate),end=int64_t(song->tempo->seconds(until)*rate);
  if(end-start>rate*60) return @{@"error":@"Select a shorter passage."};
  struct Reading {double sum=0,peak=0;};
  std::vector<Reading> readings(song->tracks.size());
  RenderOptions options;
  options.trackTap=[&](int i,int64_t pos,const float* l,const float* r,int n) {
    auto& value=readings[i];
    auto at=pos-song->tracks[i]->outLatency;
    for(int j=0;j<n;++j) if(at+j>=start && at+j<end) {
      value.sum+=.5*(l[j]*l[j]+r[j]*r[j]);
      value.peak=std::max({value.peak,double(std::abs(l[j])),double(std::abs(r[j]))});
    }
  };
  std::vector<float> left,right;
  std::string error;
  try {
    if(!s.engine.renderToBuffers(from,until,left,right,error,{},options)) return @{@"error":stringOf(error)};
  } catch(...) { return @{@"error":@"Could not measure this passage."}; }
  auto rms=[&](int i){return ampToDb(std::sqrt(readings[i].sum/std::max<int64_t>(end-start,1)));};
  double current=rms(index), peak=ampToDb(readings[song->masterIndex].peak);
  if(!std::isfinite(current) || current < -68 || !std::isfinite(peak))
    return @{@"error":@"I couldn’t measure this part. Choose a passage where it plays and check mute, solo and missing devices."};
  std::vector<double> others;
  for(int i=0;i<song->firstReturn;++i)
    if(i!=index && song->tracks[i]->type!=TrackType::Group && rms(i)>-65) others.push_back(rms(i));
  std::sort(others.begin(),others.end());
  auto context=s.context(index,from);
  auto memory=s.wisdom.request(context,@{@"op":@"recall",@"question":instruction?:@"mix track level"});
  if([memory[@"holdLevel"] boolValue])
    return @{@"error":@"I’ll leave this fader alone. Choose a different part or give me a new level direction."};
  auto role=context.role;
  double offset=(role=="vocal" || role=="kick")?3:role=="bass"?2:(role=="hats" || role=="fx")?-4:0;
  double delta=others.empty()?-1.:std::clamp((others[others.size()/2]+offset-current)*.45,-3.,3.);
  NSString* source=others.empty()?@"A little extra headroom":@"Compared with the other active parts";
  if(auto direction=[memory[@"levelBias"] intValue]) {
    delta=direction*1.5;
    source=[memory[@"current"] boolValue]?@"Following your current direction":@"Following your project brief";
  } else for(NSDictionary* lesson in memory[@"lessons"]) {
    if([lesson[@"topic"] isEqual:@"level"] && [lesson[@"direction"] intValue]) {
      delta=[lesson[@"direction"] intValue]*1.5;
      source=[NSString stringWithFormat:@"From Wisdom · %@",lesson[@"body"]];break;
    }
  }
  if(index==song->masterIndex || (delta>0 && peak+delta>-.5)) {
    delta=std::clamp(-2.-peak,-3.,1.5);
    source=@"Using the master peak to leave headroom";
  }
  double original=ampToDb(track->mixer.volume->value),pan=100*track->mixer.pan->value;
  if(std::abs(delta)<.4) {delta=-.5;source=@"The balance is close. Compare a small trim";}
  double next=std::clamp(std::round((original+delta)*2)/2,-70.,6.);
  if(std::abs(next-original)<.05) return @{@"error":@"This fader is already at the suggested limit."};
  s.session.proposal=Session::Proposal{key.UTF8String,index,next,pan,original,pan};
  s.session.offered(from);
  source=[source stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@". "]];
  auto reason=[NSString stringWithFormat:@"%@. I measured %.1f dBFS RMS on %@ and %.1f dBFS peak on the master over %.1f beats. Preview %+.1f dB on the selected fader.",source,current,stringOf(track->name),peak,until-from,next-original];
  auto effects=mixChoices(mixEffects(),instruction);
  return @{@"pending":key,@"trackId":@(track->id),@"effects":effects,@"reason":reason,@"level":@(next),@"pan":@(pan),
           @"context":memory,@"from":@(from),@"until":@(until)};
}

NSDictionary* snapshot(State& s) {
  auto& set = *s.set;
  NSMutableArray* tracks = [NSMutableArray array];
  NSMutableArray* locators = [NSMutableArray array];
  NSMutableArray* signatures = [NSMutableArray array];
  NSMutableArray* warnings = [NSMutableArray array];
  for (auto& point : set.locators) [locators addObject:@[@(point.time), stringOf(point.name)]];
  if (auto& sig = set.master->mixer.timeSignature)
    for (auto& pt : sig->automation) {
      int v = std::clamp(int(pt.value), 0, 692);
      [signatures addObject:@[@(std::max(0., pt.time)), @(1 + v % 99), @(1 << (v / 99))]];
    }
  for (auto& line : s.song()->log)
    if (warnings.count < 64) [warnings addObject:stringOf(line)];
  NSArray* kinds = @[@"audio", @"midi", @"group", @"return", @"master"];
  std::set<int> ids;
  for (auto& rt : s.song()->tracks) {
    auto& t = *rt->model;
    if (!ids.insert(t.id).second) return @{@"error": @"Duplicate track IDs. Use the native mixer."};
    NSMutableArray* devices = [NSMutableArray array];
    for (auto& p : rt->chain) {
      auto& d = *p->model;
      NSString* fmt = d.kind == DeviceKind::AU ? @"AU" : d.kind == DeviceKind::VST3 ? @"VST3" :
                      d.kind == DeviceKind::VST2 ? @"VST2" : d.kind == DeviceKind::CLAP ? @"CLAP" : @"";
      [devices addObject:@{@"name": stringOf(d.displayName), @"format": fmt, @"loaded": @(p->loaded()),
                            @"vendor": stringOf(d.plugin.vendor)}];
    }
    [tracks addObject:@{@"id": @(t.id), @"name": stringOf(t.name), @"kind": kinds[int(t.type)],
      @"group": @(t.groupId), @"output": stringOf(t.output), @"color": @(t.color), @"devices": devices,
      @"frozen": @(t.frozen), @"locked": locks(t)}];
  }
  return @{@"name": stringOf(s.title()), @"nativeProject": @(set.nativeProject), @"demo": @(s.demo),
           @"tracks": tracks, @"locators": locators, @"end": @(set.songEnd), @"sig": @[@(set.sigNum), @(set.sigDen)],
           @"signatures": signatures, @"warnings": warnings, @"tempo": @(set.tempo),
           @"operations": @[@"select",@"play",@"stop",@"locate",@"loop",@"mix",@"undo",@"range",@"move",@"note",@"trim",@"propose"]};
}

// Stable for a cursor selection, including the exact note and region handles.
// This token is local only. A provider receives summary counts, never the IDs.
NSDictionary* focusState(State& s) {
  auto& e=s.editor;
  auto range=s.session.focusRange();
  NSMutableArray *clips=[NSMutableArray array],*notes=[NSMutableArray array];
  for(auto& id:e.regions) [clips addObject:stringOf(id)];
  for(auto n:e.notes) [notes addObject:stringOf(std::to_string(n))];
  NSString* key=[NSString stringWithFormat:@"%d/%.12g/%.12g/%d/%d/%@/%@",s.selTrack,range.from,range.to,
      range.top,range.bottom,[clips componentsJoinedByString:@","],[notes componentsJoinedByString:@","]];
  return @{@"from":@(range.from),@"to":@(range.to),@"first":@(range.top),@"last":@(range.bottom),
           @"active":@(e.range.valid() || !e.regions.empty()),@"clips":clips,@"notes":notes,@"token":key};
}

NSDictionary* frame(State& s) {
  auto& engine = s.engine;
  bool playing = engine.playing();
  auto epoch = engine.meterEpoch();
  double beat = playing ? engine.audibleBeat() : engine.beat();
  auto heard = engine.audibleSample();
  NSMutableArray* values = [NSMutableArray array];
  for (auto& rt : s.song()->tracks) {
    auto f = rt->meter.read(heard, epoch, playing);
    NSMutableDictionary* value = [mixState(*rt->model) mutableCopy];
    value[@"lr"] = @[@(std::isfinite(f.left) ? f.left : 0), @(std::isfinite(f.right) ? f.right : 0)];
    value[@"routed"] = @(f.epoch == epoch ? f.routed : ![value[@"mute"] boolValue]);
    [values addObject:value];
  }
  auto* selected = s.track(s.selTrack);
  NSDictionary* proposal = @{};
  if (auto& p = s.session.proposal) {
    auto* t = s.track(p->index);
    proposal = @{@"id":stringOf(p->id), @"trackId":@(t->id), @"name":stringOf(t->name),
                 @"level":@(p->level), @"pan":@(p->pan), @"oldLevel":@(p->oldLevel),
                 @"oldPan":@(p->oldPan), @"title":stringOf(p->title), @"detail":stringOf(p->detail), @"preview":@(s.session.reviewing())};
  }
  double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - s.captureStart;
  return @{@"focus":focusState(s),@"previewEpoch":@(s.session.previewEpoch()),
           @"privateSession":@(s.wisdom.isPrivate()),@"wisdomEpoch":@(s.wisdomEpoch),
           @"noticeId":@(s.noticeId),@"notice":stringOf(s.notification),@"proposal":proposal, @"capture":stringOf(s.captureId),
           @"captureSeconds":@(s.captureId.empty() ? 0. : std::clamp(elapsed,0.,3.)), @"beat": @(beat), @"playing": @(playing), @"device": @(engine.io().running()),
           @"loop": @(engine.loopOn()), @"a": @(engine.loopStart()), @"b": @(engine.loopEnd()),
           @"bpm": @(s.song()->tempo->tempoAt(beat)), @"selected": @(selected ? selected->id : -1),
           @"structure": @(s.structure), @"end": @(s.set->songEnd), @"agent": stringOf(s.agentEvent), @"dirty": @(s.dirty), @"canUndo": @(s.session.canUndo()), @"canRedo": @(s.session.canRedo()), @"mix": values,
           @"epoch": stringOf(std::to_string(epoch)), @"ready": @(s.song()->clipsReady()), @"total": @(s.song()->clipsTotal())};
}
}  // namespace

@implementation EPCommands {
  State* _s;
  NSMutableDictionary* _receipts;
  NSMutableArray* _keys;
  NSString* _session;
  NSString* _gesture;
  int _target;
  NSString* _preview;
}
- (instancetype)initWithState:(State*)state {
  if ((self = [super init])) {
    _s = state;
    _receipts = [NSMutableDictionary dictionary];
    _keys = [NSMutableArray array];
  }
  return self;
}
- (void)disconnect {
  if (_preview && [_session isEqual:stringOf(_s->session.id())]) _s->session.review(_preview.UTF8String, "original");
  _preview = nil;
  if (_gesture) _s->session.finish(_gesture.UTF8String, false);
  _gesture = nil;
}

- (NSDictionary*)send:(NSDictionary*)m {
  State& s = *_s;
  Session& edit = s.session;
  NSString* sid = stringOf(edit.id());
  if (![_session isEqual:sid]) {
    _gesture = _preview = nil;
    [_receipts removeAllObjects];
    [_keys removeAllObjects];
    _session = sid;
  }
  if (![m isKindOfClass:NSDictionary.class] || m.count > 12 || !number(m[@"v"], 1, 1) ||
      !token(m[@"type"]) || !token(m[@"id"])) return @{@"error": @"Invalid command or version"};
  NSString *op = m[@"type"], *key = m[@"id"];
  auto result = [&](NSDictionary* data) -> NSDictionary* {
    NSMutableDictionary* r = [data mutableCopy];
    r[@"session"] = sid;
    r[@"revision"] = @(edit.revision());
    r[@"v"] = @1;
    r[@"id"] = key;
    return r;
  };
  auto fail = [&](NSString* why) { return result(@{@"error": why}); };
  if ([op isEqual:@"classic"]) { s.openClassic = true; return result(@{}); }
  if ([op isEqual:@"openSet"]) { s.openDialog = true; return result(@{}); }
  if (!s.set || !s.song() || !s.pendingOpen.empty()) return fail(@"Open a Set in Easypants");
  if (!s.edits.empty() || s.deferredMove) return fail(@"Project edit in progress");
  if (_gesture && !edit.owns(_gesture.UTF8String)) _gesture = nil;
  if ([op isEqual:@"subscribe"]) {
    [self disconnect];
    return result(@{@"project": snapshot(s), @"frame": frame(s)});
  }
  if (![sid isEqual:m[@"session"]]) return fail(@"Session changed");
  if ([op isEqual:@"describe"]) return result(@{@"project":snapshot(s), @"frame":frame(s)});
  if ([op isEqual:@"poll"]) return result(@{@"frame": frame(s)});
  if (_receipts[key]) {
    NSArray* pair = _receipts[key];
    return [pair[0] isEqual:m] ? pair[1] : fail(@"Request ID reused");
  }
  auto ack = [&](NSDictionary* data) -> NSDictionary* {
    auto response = result(data);
    _receipts[key] = @[m, response];
    [_keys addObject:key];
    if (_keys.count > 128) { [_receipts removeObjectForKey:_keys.firstObject]; [_keys removeObjectAtIndex:0]; }
    return response;
  };
  if (!number(m[@"baseRevision"], edit.revision(), edit.revision())) return fail(@"Stale revision — refreshed");
  if ([op isEqual:@"wisdom"]) {
    NSDictionary* cmd=m[@"input"];
    if(![cmd isKindOfClass:NSDictionary.class] || cmd.count>12 ||
       ![@[@"remember",@"correct",@"confirm",@"settings",@"pin",@"forget",@"finish",@"revert",@"evidence",@"recall",@"list",@"private"] containsObject:cmd[@"op"]])
      return fail(@"Choose a Wisdom action");
    NSString* action=cmd[@"op"];
    if([action isEqual:@"private"]) {
      if(!flag(cmd[@"on"])) return fail(@"Choose private or normal mode");
      s.wisdom.setPrivate([cmd[@"on"] boolValue]);
      if(edit.proposal) edit.proposal->evidence={};
      ++s.wisdomEpoch;
      return result(@{@"private":@(s.wisdom.isPrivate())});
    }
    auto c=s.context(s.selTrack);
    NSDictionary* output=s.wisdom.request(c,cmd);
    if(output[@"error"]) return fail(output[@"error"]);
    if([output[@"ok"] boolValue]) ++s.wisdomEpoch;
    return result(@{@"wisdom":output,@"role":stringOf(c.role),@"part":stringOf(c.section)});
  }
  double limit = std::max(256., s.set->songEnd + 256);
  if ([op isEqual:@"range"]) {
    if (!number(m[@"from"], 0, limit) || !number(m[@"bins"], 32, 1024, true)) return fail(@"Invalid viewport");
    return result(visibleRange(s, [m[@"from"] doubleValue], [m[@"bins"] intValue]));
  }
  if ([op isEqual:@"saveProject"]) {s.saveDialog=true;return ack(@{@"ok":@YES});}
  if ([op isEqual:@"exportSong"]) {s.exportDialog=true;s.exportLoop=false;return ack(@{@"ok":@YES});}
  if ([op isEqual:@"startBlank"] || [op isEqual:@"demo"]) {
    s.requestDemo=[op isEqual:@"demo"];s.requestBlank=!s.requestDemo;
    return ack(@{@"ok":@YES});
  }
  if ([op isEqual:@"importAudio"]) {
    if (s.importAt || edit.busy()) return fail(@"Finish editing first");
    if (!s.set->nativeProject && (!s.set->doc || std::none_of(s.set->tracks.begin(),s.set->tracks.end(),
        [](const auto& t){ return t->type == TrackType::Audio && t->xml; })))
      return fail(@"Import needs a Set with an existing audio track to save");
    s.importAt = std::max(0., s.engine.playing() ? s.engine.audibleBeat() : s.engine.beat());
  } else if ([op isEqual:@"review"]) {
    if (!token(m[@"proposal"]) || !token(m[@"action"]) ||
        (edit.reviewing() && ![_preview isEqual:m[@"proposal"]]) ||
        !edit.review([m[@"proposal"] UTF8String], [m[@"action"] UTF8String])) return fail(@"Proposal expired or busy");
    _preview = edit.reviewing() ? m[@"proposal"] : nil;
  } else if ([op isEqual:@"cancelListen"]) {
    if (!token(m[@"capture"]) || ![m[@"capture"] isEqual:stringOf(s.captureId)]) return fail(@"Capture already ended");
    s.captureId.clear();
  } else if ([op isEqual:@"play"]) {
    if (!s.engine.io().running()) return fail(@"No output device — check Audio Settings");
    s.engine.play();
  } else if ([op isEqual:@"stop"]) s.engine.stop();
  else if ([op isEqual:@"locate"]) {
    if (!number(m[@"beat"], 0, limit)) return fail(@"Outside the Set");
    s.engine.locate([m[@"beat"] doubleValue]);
  } else if ([op isEqual:@"loop"]) {
    if (!flag(m[@"on"]) || !number(m[@"a"], 0, limit) || !number(m[@"b"], [m[@"a"] doubleValue]+.25, limit))
      return fail(@"Invalid loop");
    s.engine.setLoop([m[@"on"] boolValue], [m[@"a"] doubleValue], [m[@"b"] doubleValue]);
  } else if ([op isEqual:@"redo"]) {
    if (!edit.redo()) return fail(@"No available redo");
  } else if ([op isEqual:@"undo"]) {
    if (!edit.undo()) return fail(@"No available undo");
  } else {
    if (!number(m[@"trackId"], INT_MIN, INT_MAX, true)) return fail(@"Track ID required");
    int i = 0;
    while (s.track(i) && s.track(i)->id != [m[@"trackId"] intValue]) ++i;
    auto* t = s.track(i);
    if (!t) return fail(@"Unknown track");
    if([op isEqual:@"balance"]) {
      if(m[@"question"] && (![m[@"question"] isKindOfClass:NSString.class] || [m[@"question"] length]>240))
        return fail(@"Use a short musical instruction");
      auto proposal=balance(s,i,key,m[@"question"]);
      return proposal[@"error"]?fail(proposal[@"error"]):ack(proposal);
    }
    if ([op isEqual:@"select"]) edit.select(i);
    else if ([op isEqual:@"focusClip"]) {
      NSString* clip=m[@"clip"];
      NSArray* notes=m[@"notes"];
      if(!token(clip) || ![notes isKindOfClass:NSArray.class] || notes.count>64 || edit.busy()) return fail(@"Invalid selection");
      auto selected=edit.read(i,{clip.UTF8String});
      if(selected.empty()) return fail(@"Region is no longer available");
      std::set<int64_t> chosen;
      for(NSString* n in notes) {
        if(!token(n) || selected.midi.empty() || ![n isEqual:stringOf(std::to_string(n.longLongValue))]) return fail(@"Invalid note");
        const auto& events=selected.midi.front().notes;
        if(std::none_of(events.begin(),events.end(),[&](auto& x){return x.noteId==n.longLongValue;})) return fail(@"Unknown note");
        chosen.insert(n.longLongValue);
      }
      edit.select(i);s.editor.clear();s.editor.regions={clip.UTF8String};s.editor.notes=std::move(chosen);
      s.editor.cursor=selected.first();s.revealLane=true;
    } else if ([op isEqual:@"suggest"]) {
      if(!token(m[@"action"]) || ![m[@"focus"] isEqual:focusState(s)[@"token"]]) return fail(@"Selection changed. Ask again.");
      auto why=edit.suggest(key.UTF8String,[m[@"action"] UTF8String],edit.focusRange(),i);
      if(!why.empty()) return fail(stringOf(why));
      return ack(@{@"pending":key,@"trackId":@(t->id)});
    }
    else if ([op isEqual:@"move"] || [op isEqual:@"note"] || [op isEqual:@"trim"]) {
      if (!token(m[@"clip"])) return fail(@"Clip handle required");
      std::string why;
      if ([op isEqual:@"trim"]) {
        for (NSString* k in @[@"left",@"right",@"fadeIn",@"fadeOut"])
          if (!number(m[k], 0, limit)) return fail(@"Invalid trim or fade");
        why = edit.trim(i, [m[@"clip"] UTF8String], [m[@"left"] doubleValue], [m[@"right"] doubleValue],
                        [m[@"fadeIn"] doubleValue], [m[@"fadeOut"] doubleValue]);
      } else if ([op isEqual:@"move"]) {
        if (!number(m[@"start"], 0, limit)) return fail(@"Invalid clip position");
        why = edit.move(i, [m[@"clip"] UTF8String], [m[@"start"] doubleValue]);
      } else {
        NSArray* items = m[@"notes"] ?: @[m];
        if (![items isKindOfClass:NSArray.class] || !items.count || items.count > 64) return fail(@"Invalid note selection");
        std::vector<Session::NoteEdit> changes;
        for (NSDictionary* n in items) {
          if (![n isKindOfClass:NSDictionary.class] || (n != m && n.count > 5) ||
              !number(n[@"key"], 0, 127, true) || !number(n[@"velocity"], 1, 127) || !token(n[@"noteId"]) ||
              ![n[@"noteId"] isEqual:stringOf(std::to_string([n[@"noteId"] longLongValue]))] ||
              (n[@"time"] && !number(n[@"time"], -1e7, 1e7)) ||
              (n[@"duration"] && !number(n[@"duration"], 0, 1e7))) return fail(@"Invalid note");
          Session::NoteEdit e{[n[@"noteId"] longLongValue], [n[@"key"] intValue], [n[@"velocity"] doubleValue], {}, {}};
          if (n[@"time"]) e.time = [n[@"time"] doubleValue];
          if (n[@"duration"]) e.duration = [n[@"duration"] doubleValue];
          changes.push_back(e);
        }
        why = edit.notes(i, [m[@"clip"] UTF8String], changes);
      }
      if (!why.empty()) return fail(stringOf(why));
    } else if ([op isEqual:@"mix.cancel"]) {
      if (!token(m[@"gesture"]) || ![_gesture isEqual:[@"web:" stringByAppendingString:m[@"gesture"]]] || i != _target || !edit.finish(_gesture.UTF8String, false))
        return fail(@"Gesture expired");
      _gesture = nil;
    } else {
      NSDictionary* values = m[@"values"];
      if (![values isKindOfClass:NSDictionary.class] || !values.count || values.count > 4) return fail(@"Expected mix values");
      auto& mx = t->mixer;
      Session::Values fields;
      for (NSString* k in @[@"level", @"pan", @"mute", @"solo"]) {
        id v = values[k];
        if (!v) continue;
        if ([locks(*t) containsObject:k]) return fail(@"Automated or unavailable control");
        if ([k isEqual:@"level"] && number(v,-70,6)) fields.push_back({mx.volume.get(),dbToAmp([v doubleValue])});
        if ([k isEqual:@"pan"] && number(v,-100,100)) fields.push_back({mx.pan.get(),[v doubleValue]/100});
        if ([k isEqual:@"mute"] && flag(v)) fields.push_back({mx.speaker.get(),double(![v boolValue])});
        if ([k isEqual:@"solo"] && flag(v)) fields.push_back({mx.solo.get(),double([v boolValue])});
      }
      if (fields.size() != values.count) return fail(@"Invalid mix values");
      if ([op isEqual:@"propose"]) {
        if (edit.proposal || edit.busy()) return fail(@"Review the active proposal or finish editing first");
        if (values.count != 2 || !values[@"level"] || !values[@"pan"]) return fail(@"Provide level and pan");
        edit.proposal = Session::Proposal{key.UTF8String, i, [values[@"level"] doubleValue], [values[@"pan"] doubleValue],
                                          ampToDb(mx.volume->value), mx.pan->value*100};
        edit.offered();
        return ack(@{@"pending":key, @"trackId":@(t->id)});
      } else if ([op isEqual:@"mix"]) {
        if (!edit.apply(i, fields)) return fail(@"Another edit is active");
      } else if ([op isEqual:@"mix.begin"]) {
        if (_gesture || !token(m[@"gesture"]) || !edit.begin("web:" + std::string([m[@"gesture"] UTF8String]), i, fields))
          return fail(@"Another edit is active");
        _gesture = [@"web:" stringByAppendingString:m[@"gesture"]];
        _target = i;
      } else if ([op isEqual:@"mix.preview"] || [op isEqual:@"mix.commit"]) {
        if (!token(m[@"gesture"]) || ![_gesture isEqual:[@"web:" stringByAppendingString:m[@"gesture"]]] ||
            !edit.preview(_gesture.UTF8String, i, fields)) return fail(@"Gesture expired");
        if ([op isEqual:@"mix.commit"]) { edit.finish(_gesture.UTF8String, true); _gesture = nil; }
      } else return fail(@"Unsupported command");
    }
    return ack(@{@"applied": mixState(*t)});
  }
  return ack(@{@"ok": @YES});
}
@end
