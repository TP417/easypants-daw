// Time edits are prepared entirely against snapshots. The same exchange
// implements a direct edit, preview, rollback, undo and redo.
#include "ui/ui.h"
#include "devices/orbit.h"
#include "model/starter.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace tgp::ui {
namespace {
constexpr double eps=1.e-8;
using Range=Session::Range;
using Regions=Session::Regions;
using Lanes=std::map<int,Regions>;

bool drum(const Track& t) {
  for(auto& d:t.devices) if(d->className=="EasyPantsOrbit" && d->params.size()==4 &&
                            d->params[0]->value==int(Voice::Kit)) return true;
  auto name=t.name;
  for(auto& c:name) c=char(std::tolower(static_cast<unsigned char>(c)));
  for(auto word:{"kick","clap","drum","snare","hats","percussion","shaker"})
    if(name.find(word)!=std::string::npos) return true;
  return false;
}

void slice(AudioClip& c,double a,double b,double seconds,bool automatic) {
  if(c.warped || c.t.loopOn || c.protectedEdges || c.pitchCoarse || c.pitchFine)
    throw std::runtime_error("Choose whole regions for warped, looped, pitched or protected audio");
  auto& t=c.t;
  double start=t.loopStart+t.startRelative+(a-t.start)*c.sourceStep(seconds);
  double len=(b-a)*seconds;
  if(a>t.start+eps) {c.fadeIn=c.curveIn=0;c.defaultFadeIn=automatic;c.crossfadeIn=0;}
  if(b<t.end-eps) {c.fadeOut=c.curveOut=0;c.defaultFadeOut=automatic;}
  c.fadeIn=std::min(c.fadeIn,len);
  c.fadeOut=std::min(c.fadeOut,len-c.fadeIn);
  c.edgesChanged=true;
  t.loopStart=start;t.loopEnd=start+(b-a)*c.sourceStep(seconds);t.startRelative=0;
}

void slice(MidiClip& c,double a,double b,double,bool) {
  auto& t=c.t;
  if(t.loopOn) throw std::runtime_error("Choose a whole repeating MIDI region");
  double lo=t.loopStart+t.startRelative+a-t.start,hi=lo+b-a;
  std::erase_if(c.notes,[&](auto& n){return n.time+n.duration<=lo+eps || n.time>=hi-eps;});
  for(auto& n:c.notes) {
    const double start=std::max(lo,n.time);
    n.duration=std::min(hi,n.time+n.duration)-start;
    n.time=start;
  }
  t.loopStart=lo;t.loopEnd=hi;t.startRelative=0;
  c.notesChanged=true;
}

struct Loop {
  bool on;
  double a,b;
};

// A passage preview can temporarily replace the selection in Classic.
// Keep the live selection on each side of the A/B switch, including notes.
struct Focus {
  int track;
  Range range;
  double cursor;
  Session::Selection regions;
  std::set<int64_t> notes;
  bool piano=false;
  void exchange(State& s) {
    if(track!=s.selTrack) {
      s.selDevice=nullptr;
      s.revealLane=s.revealTrack=true;
    }
    std::swap(track,s.selTrack);
    std::swap(range,s.editor.range);
    std::swap(cursor,s.editor.cursor);
    regions.swap(s.editor.regions);
    notes.swap(s.editor.notes);
    std::swap(piano,s.editor.piano);
  }
};

std::function<void()> transaction(State& s,Lanes lanes,Range result,double end,
                                  std::optional<std::vector<Locator>> markers,
                                  std::optional<Loop> loop,std::optional<double> seek) {
  return [&s,lanes=std::move(lanes),end,markers=std::move(markers),loop,seek,
          changed=true,focus=Focus{s.selTrack,result,result.from}]() mutable {
    s.engine.rebuild({},[&] {
      for(auto& [i,lane]:lanes) {
        auto& t=*s.set->tracks.at(i);
        s.relink(lane.audio);
        t.audioClips.swap(lane.audio);t.midiClips.swap(lane.midi);
      }
      if(markers) {
        markers->swap(s.set->locators);
        std::swap(changed,s.set->locatorsChanged);
        ++s.structure;
      }
      std::swap(s.set->songEnd,end);
    });
    if(loop) {
      auto old=Loop{s.engine.loopOn(),s.engine.loopStart(),s.engine.loopEnd()};
      s.engine.setLoop(loop->on,loop->a,loop->b);
      loop=old;
    }
    if(seek) {
      double old=s.engine.beat();
      s.engine.locate(*seek);
      seek=old;
    }
    focus.exchange(s);
  };
}
}

// Classic native placement replaces only the incoming material. Leave the
// gaps between selected regions alone, and keep both tails of a longer take.
std::string Session::makeRoom(Regions& lane,const ClipTiming& incoming,TrackType type) {
  if(!s_.set->nativeProject || !s_.editor.replaceOverlaps) return "That would overlap another region";
  auto cut=[&](auto& clips) {
    std::decay_t<decltype(clips)> result;
    result.reserve(clips.size()+1);
    for(auto& clip:clips) {
      auto& t=clip.t;
      if(t.end<=incoming.start+eps || t.start>=incoming.end-eps) {
        result.push_back(std::move(clip));
        continue;
      }
      if(t.disabled) throw std::runtime_error("Disabled regions are protected");
      if constexpr(std::is_same_v<std::decay_t<decltype(clip)>,AudioClip>) {
        if(clip.crossfadeIn || std::any_of(clips.begin(),clips.end(),[&](auto& c){
          return c.crossfadeIn && std::abs(c.t.start-t.end)<eps;
        })) throw std::runtime_error("Clear the destination crossfade before replacing its regions");
      }
      auto keep=[&](double a,double b,bool first) {
        auto tail=clip;
        slice(tail,a,b,60./s_.set->tempo,s_.automaticFades);
        tail.t.start=a;tail.t.end=b;
        if(first) invalidate(tail.t);
        else tail.t.uid=newUid();
        result.push_back(std::move(tail));
      };
      bool left=t.start<incoming.start-eps;
      if(left) keep(t.start,incoming.start,true);
      if(t.end>incoming.end+eps) keep(incoming.end,t.end,!left);
    }
    clips=std::move(result);
  };
  try {
    if(type==TrackType::Audio) cut(lane.audio);
    else cut(lane.midi);
  } catch(const std::exception& e) {return e.what();}
  return {};
}

std::string Session::arrange(Time op,Range r,const std::string& pending) {
  if(busy() || !s_.song() || !s_.edits.empty() || (!pending.empty() && proposal))
    return "Finish the current preview or edit first";
  auto& editor=s_.editor;
  const int count=s_.song()->firstReturn;
  const bool paste=op==Time::Paste,copy=op==Time::Copy || op==Time::Cut;
  const bool insert=op==Time::Insert,remove=op==Time::Remove,repeat=op==Time::Repeat;
  const bool duplicate=op==Time::Duplicate || op==Time::Breakdown;
  const bool ripple=duplicate || remove || insert;
  if(paste) {
    if(editor.copiedTime.lanes.empty()) return "Copy a time selection first";
    r.to=r.from+editor.copiedTime.length;
    r.bottom=r.top+int(editor.copiedTime.lanes.size())-1;
  }
  if(!r.valid() || r.bottom>=count || !std::isfinite(r.to) || r.to>s_.set->songEnd+128)
    return "Choose a time range across compatible tracks";
  if(!s_.song()->tempo->constant()) return "Section editing needs constant tempo";
  if(ripple && !s_.set->nativeProject)
    return "Insert, duplicate time and delete time work in Easypants projects. On a Live Set use Copy and Paste.";
  const double seconds=60./s_.set->tempo,span=r.length();
  // [a,b) is removed or replaced. Insertion is a zero-width cut.
  const double a=duplicate || repeat?r.to:r.from;
  const double b=duplicate || insert?a:repeat?r.to+span:r.to;
  const double delta=remove?-span:duplicate || insert?span:0;
  if(a+std::max(0.,delta)>262144 || s_.set->songEnd+delta>262144) return "Outside the editable range";
  Section buffer;
  buffer.length=span;
  Lanes lanes;
  int omitted=0,added=0;
  bool any=false;
  double end=0;
  try {
    for(int i=0;i<count;++i) {
      auto& t=*s_.track(i);
      bool in=i>=r.top && i<=r.bottom;
      if(!ripple && !in) {
        for(auto& c:t.audioClips) end=std::max(end,c.t.end);
        for(auto& c:t.midiClips) end=std::max(end,c.t.end);
        continue;
      }
      if(auto why=checkLane(i);!why.empty()) return why;
      if(t.type!=TrackType::Audio && t.type!=TrackType::Midi) return "Select audio or MIDI tracks only";
      if(paste && editor.copiedTime.lanes[i-r.top].first!=t.type) return "Match audio and MIDI tracks when pasting";
      Regions piece;
      auto& out=lanes[i];
      bool omit=op==Time::Breakdown && drum(t);
      auto process=[&](auto& src,auto field) {
        auto& dest=out.*field;
        for(auto& c:src) {
          auto& x=c.t;
          bool grab=in && (duplicate || repeat || copy) && x.start<r.to-eps && x.end>r.from+eps;
          bool affected=x.end>a+eps && (ripple || x.start<b-eps);
          if((grab || affected) && x.disabled) throw std::runtime_error("Disabled regions are protected");
          if constexpr (std::is_same_v<std::decay_t<decltype(c)>,AudioClip>) {
            if(c.crossfadeIn && (grab || affected || std::abs(x.start-a)<eps || std::abs(x.start-b)<eps))
              throw std::runtime_error("Clear manual crossfades in this passage before a time edit");
          }
          auto part=[&](auto& bucket,double from,double until,double shift,bool clone) {
            if(until-from<=eps) return;
            auto v=c;
            bool trim=from>x.start+eps || until<x.end-eps;
            if(trim) slice(v,from,until,seconds,s_.automaticFades);
            v.t.start=from+shift;v.t.end=until+shift;
            if(clone) {
              v.t.uid=newUid();
              if(v.t.xml) v.t.cloneOf=v.t.xml;
              v.t.xml=nullptr;
            } else if(trim || shift!=0) invalidate(v.t);
            bucket.push_back(std::move(v));
          };
          if(grab) {
            if(omit) ++omitted;
            else part(piece.*field,std::max(x.start,r.from),std::min(x.end,r.to),-r.from,true);
          }
          if(op==Time::Copy) continue;
          if(!affected) {dest.push_back(c);continue;}
          any=true;
          if(x.start<a-eps) part(dest,x.start,a,0,false);
          if(x.end>b+eps) part(dest,std::max(b,x.start),x.end,delta,x.start<a-eps);
        }
        if(in && (paste || duplicate || repeat)) {
          const auto& source=paste?editor.copiedTime.lanes[i-r.top].second:piece;
          for(auto v:source.*field) {
            v.t.start+=a;v.t.end+=a;
            if(paste) v.t.uid=newUid();
            dest.push_back(std::move(v));++added;
          }
        }
        std::sort(dest.begin(),dest.end(),[](auto& l,auto& r){return l.t.start<r.t.start;});
      };
      process(t.audioClips,&Regions::audio);
      process(t.midiClips,&Regions::midi);
      if(copy) buffer.lanes.emplace_back(t.type,std::move(piece));
      end=std::max(end,out.last());
    }
  } catch(const std::exception& e) {return e.what();}
  if(copy) {
    if(std::none_of(buffer.lanes.begin(),buffer.lanes.end(),[](auto& lane){return !lane.second.empty();}))
      return "Select a passage containing music";
    editor.copiedTime=std::move(buffer);
    editor.clipboard={};
    if(op==Time::Copy) return {};
  }
  if(op==Time::Breakdown && !omitted) return "No drum parts found in the selected tracks";
  if((duplicate || repeat) && !added) return "Choose a passage with material to repeat";
  if(!any && !added && !ripple) return "No regions in that selection";
  std::optional<std::vector<Locator>> markers;
  std::optional<Loop> loop;
  std::optional<double> seek;
  Range result{a,a+(remove?0:span),r.top,r.bottom};
  if(ripple) {
    markers.emplace();
    for(auto point:s_.set->locators) {
      if(remove && point.time>=a && point.time<b) continue;
      if(duplicate && point.time>=r.from && point.time<r.to) markers->push_back({point.time+span,point.name});
      if(point.time>=b) point.time+=delta;
      markers->push_back(point);
    }
    std::stable_sort(markers->begin(),markers->end(),[](auto& l,auto& r){return l.time<r.time;});
    auto shift=[&](double x,bool right){return x>b || (x==b && (right || duplicate)) ? x+delta : remove && x>=a?a:x;};
    double la=shift(s_.engine.loopStart(),true),lb=shift(s_.engine.loopEnd(),false);
    loop=Loop{s_.engine.loopOn() && lb-la>=.25,la,std::max(lb,la+.25)};
    if(!pending.empty()) {loop=Loop{true,a,a+span};seek=a;}
    end=std::max(end,s_.set->songEnd+delta);
  }
  end=std::max(4.,end);
  auto swap=transaction(s_,std::move(lanes),result,end,std::move(markers),loop,seek);
  if(!pending.empty()) {
    Proposal p{pending,s_.selTrack};
    p.title=op==Time::Breakdown?"Drum-free repeat":"Repeat passage";
    p.detail="Insert "+std::to_string(added)+" regions after the selection"+(omitted?" and leave out "+std::to_string(omitted)+" drum regions":"")+". Preview loops the new passage.";
    p.exchange=std::move(swap);
    p.action=op==Time::Breakdown?"breakdown":"repeat";
    proposal=std::move(p);
    offered(r.from);
  } else {
    swap();record(std::move(swap));
    observed(r.top==r.bottom?r.top:-1,{"","manual","region",""},a);
  }
  return {};
}

std::string Session::gain(int i,const std::string& id,double db) {
  if(auto why=checkLane(i);!why.empty()) return why;
  if(!std::isfinite(db) || db< -60 || db>24) return "Choose a gain from −60 to +24 dB";
  auto* t=s_.track(i);
  Regions next{t->audioClips,t->midiClips};
  for(auto& c:next.audio) if(!c.t.disabled && handle(c.t.uid)==id) {
    if(std::abs(c.gain-dbToAmp(db))<1.e-8) return {};
    c.gain=dbToAmp(db);
    const double at=c.t.start;
    commit({{i,std::move(next)}},-1,{},at);
    return {};
  }
  return "Choose an active audio region";
}

Session::Range Session::focusRange() {
  if(!s_.song()) return {};
  if(s_.editor.range.valid()) return s_.editor.range;
  if(auto* t=s_.track(s_.selTrack);t && !s_.editor.regions.empty()) {
    // WebKit polls this even for a stopped transport. Do not copy the
    // selected regions and all their notes just to compute two bounds.
    Range r{INFINITY,0,s_.selTrack,s_.selTrack};
    auto include=[&](const auto& clips) {
      for(auto& c:clips) if(s_.editor.regions.count(handle(c.t.uid))) {
        r.from=std::min(r.from,c.t.start);
        r.to=std::max(r.to,c.t.end);
      }
    };
    include(t->audioClips);include(t->midiClips);
    if(r.to>r.from) return r;
  }
  if(s_.engine.loopOn()) return {s_.engine.loopStart(),s_.engine.loopEnd(),0,s_.song()->firstReturn-1};
  double start=std::floor(s_.engine.beat()/32.)*32;
  return {start,start+32,0,s_.song()->firstReturn-1};
}

// Studio only offers named musical operations. The client never supplies
// executable code, file paths or arbitrary edits. All values are resolved here.
std::string Session::suggest(const std::string& id,const std::string& action,Range range,int i) {
  if(busy() || proposal || !s_.song() || !s_.track(i) || !s_.edits.empty()) return "Finish the current edit or proposal";
  if(!range.valid() || range.bottom>=s_.song()->firstReturn || range.length()>256) return "Choose up to 64 bars";
  if(action=="breakdown" || action=="repeat") {
    if(!s_.editor.notes.empty()) return "Select a passage instead of individual notes";
    return arrange(action=="breakdown"?Time::Breakdown:Time::Duplicate,range,id);
  }
  Proposal p{id,i};
  if(action=="beat" || action=="bass" || action=="chords") {
    if(!s_.set->nativeProject) return "Add an instrument in a new Easypants project";
    if(s_.set->tracks.size()>=256) return "This project already has 256 tracks";
    if(range.length()<1 || range.to>262144) return "Choose at least one beat";
    auto next=s_.set->tracks;
    auto kit=action=="beat",bass=action=="bass";
    auto track=makeTrack(*s_.set,TrackType::Midi,kit?"Studio beat":bass?"Studio bass":"Studio keys");
    track->devices.push_back(orbitDevice(kit?Voice::Kit:bass?Voice::Bass:Voice::Keys));
    setParam(*track->mixer.volume,dbToAmp(kit?-4:bass?-3:-5));
    // Four-bar phrases remain editable. Respect exact selection length.
    auto source=makeProject(true);
    for(double a=range.from;a<range.to-eps;a+=16) {
      auto& c=track->midiClips.emplace_back();
      c.t.start=a;c.t.end=std::min(range.to,a+16);c.t.loopEnd=c.t.end-a;
      c.t.name=kit?"Night beat":bass?"E minor bass":"E minor keys";
      c.t.color=track->color;
      for(int part=kit?0:bass?3:4;part<=(kit?2:bass?3:4);++part) {
        auto& ref=source->tracks.at(part)->midiClips.at(int((a-range.from)/16)%2);
        for(auto n:ref.notes) if(n.time<c.t.loopEnd-eps) {
          n.duration=std::min(n.duration,c.t.loopEnd-n.time);
          n.noteId=int64_t(c.notes.size())+1;c.notes.push_back(n);
        }
      }
    }
    int target=int(next.size());next.push_back(track);
    p.title=kit?"Add a house beat":bass?"Add an E minor bassline":"Add E minor keys";
    p.detail="One editable Orbit track, "+std::to_string(int(range.length()))+" beats. Your other tracks stay in place.";
    p.exchange=[this,next=std::move(next),end=std::max(range.to,s_.set->songEnd),
                focus=Focus{target,{range.from,range.to,target,target},range.from},point=range.from,
                loop=Loop{true,range.from,range.to}]() mutable {
      s_.engine.rebuild({},[&] {
        s_.set->tracks.swap(next);
        for(auto& t:s_.set->tracks) s_.relink(t->audioClips);
        std::swap(s_.set->songEnd,end);
      });
      auto old=Loop{s_.engine.loopOn(),s_.engine.loopStart(),s_.engine.loopEnd()};
      s_.engine.setLoop(loop.on,loop.a,loop.b);loop=old;
      double beat=s_.engine.beat();s_.engine.locate(point);point=beat;
      focus.exchange(s_);
      ++s_.structure;
    };
  } else {
    bool human=action=="humanize",swing=action=="swing",softer=action=="softer",tight=action=="tighten";
    if(!human && !swing && !softer && !tight) return "Unknown Studio operation";
    if(auto why=checkLane(i,false);!why.empty()) return why;
    auto& t=*s_.track(i);
    if(t.type!=TrackType::Midi) return "Select a MIDI track to change its notes";
    Regions lane{t.audioClips,t.midiClips};
    size_t count=0;
    for(auto& c:lane.midi) {
      auto& x=c.t;
      if(x.disabled || x.start>=range.to || x.end<=range.from) continue;
      if(!s_.editor.regions.empty() && i==s_.selTrack && !s_.editor.regions.count(handle(x.uid))) continue;
      if(x.loopOn) return "Edit the repeating pattern directly in the piano roll";
      if(c.notes.size()>4096) return "Choose a shorter MIDI region";
      bool changed=false;
      double first=x.loopStart+x.startRelative;
      for(auto& n:c.notes) {
        if(!n.enabled || (!s_.editor.notes.empty() && i==s_.selTrack && !s_.editor.notes.count(n.noteId))) continue;
        double beat=x.start+n.time-first;
        if(beat<x.start-eps || beat>=x.end-eps || beat<range.from-eps || beat>=range.to-eps) continue;
        auto old=n;
        uint32_t seed=uint32_t(n.noteId)*2654435761u+uint32_t(n.key)*1103515245u;
        double offset=0;
        if(softer) n.velocity=std::max(1.f,std::round(n.velocity*.78f));
        if(human) {
          n.velocity=std::clamp(n.velocity+float(int(seed%15)-7),1.f,127.f);
          offset=(int((seed>>8)%21)-10)*.0015;
        }
        if(swing && int(std::lround(beat*4))%2) offset=.042;
        if(tight) offset=(std::round(beat*4)*.25-beat)*.8;
        // Preserve note length, order, surrounding pitches and clip bounds.
        double lo=std::max(first,first+range.from-x.start);
        double hi=first+std::min(x.end,range.to)-x.start-n.duration;
        if(offset!=0) {
          for(auto& other:c.notes) if(&other!=&n && other.key==n.key) {
            if(other.time<n.time) lo=std::max(lo,other.time+other.duration);
            else hi=std::min(hi,other.time-n.duration);
          }
          if(lo<=hi && lo<=n.time+eps && n.time<=hi+eps) n.time=std::clamp(n.time+offset,lo,hi);
        }
        if(n.time!=old.time || n.velocity!=old.velocity) {++count;changed=true;}
      }
      if(changed) {c.notesChanged=true;invalidate(c.t);}
    }
    if(!count) return "No notes need this change. Try a different MIDI passage.";
    p.title=human?"Humanize":softer?"Soften velocities":tight?"Tighten timing":"Add swing";
    p.detail=t.name+" · "+std::to_string(count)+(count==1?" note":" notes")+
             (human?" with subtle timing and velocity changes.":softer?" at 78% velocity.":tight?" moved 80% toward the nearest 16th.":" with delayed offbeat 16ths.");
    // The identity of the selected notes is unchanged by this preview.
    p.exchange=[this,i,lane=std::move(lane)]() mutable {
      s_.engine.rebuild({},[&] {s_.set->tracks.at(i)->midiClips.swap(lane.midi);});
    };
  }
  p.action=action;
  proposal=std::move(p);
  offered(range.from);
  return {};
}
}
