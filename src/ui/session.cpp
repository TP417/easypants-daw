#include "ui/ui.h"
#include "devices/devices.h"
#include <algorithm>
#include <cmath>
#include <uuid/uuid.h>
#include <cctype>
#include <stdexcept>

namespace tgp::ui {

namespace {
std::string lowerTag(std::string text) {
  for(char& ch:text) ch=char(std::tolower(static_cast<unsigned char>(ch)));
  return text;
}
std::string musicalRole(Track* track) {
  if(!track) return "song";
  if(track->type==TrackType::Master) return "master";
  if(track->type==TrackType::Return) return "return";
  auto name=lowerTag(track->name);
  for(auto [word,tag]:{std::pair{"kick","kick"},{"snare","snare"},{"clap","snare"},{"hat","hats"},
      {"bass","bass"},{"sub","bass"},{"vocal","vocal"},{"vox","vocal"},{"guit","guitar"},
      {"drum","drums"},{"beat","drums"},{"perc","percussion"},{"shaker","percussion"},
      {"key","keys"},{"piano","keys"},{"lead","lead"},{"glass","lead"},{"pad","pad"},
      {"drift","pad"},{"string","strings"},{"fx","fx"}})
    if(name.find(word)!=std::string::npos) return tag;
  return "other";
}
std::string sectionAt(State& s,double at) {
  if(!s.set) return {};
  auto beat=at<0?s.engine.beat():at;
  std::string name;
  double last=-1;
  for(auto& marker:s.set->locators) if(marker.time<=beat && marker.time>=last) {
    name=lowerTag(marker.name);last=marker.time;
  }
  for(auto part:{"intro","verse","chorus","break","build","drop","bridge","outro"})
    if(name.find(part)!=std::string::npos) return part;
  return {};
}
}
wisdom::Context State::context(int index,double at) {
  auto* t=track(index);
  return {projectFile.projectId,projectFile.lineage,musicalRole(t),sectionAt(*this,at),t?std::to_string(t->id):""};
}

PluginStateFn State::runningStates() {
  return [this](const Device& d,std::vector<uint8_t>& a,std::vector<uint8_t>& b) {
    // Preserve opaque settings in untouched or missing devices. A failed
    // read of an edited device must abort the staged write instead of
    // reporting success with the original, possibly much older, patch.
    const bool edited=touchedPlugins.count(&d);
    if((d.xml || !d.state.empty() || !d.state2.empty()) && !edited) return false;
    if(song()) for(auto& t:song()->tracks) for(auto& proc:t->chain) {
      auto* p=proc?dynamic_cast<PluginProcessor*>(proc->find(&d)):nullptr;
      if(p && p->loaded() && p->plugin().info().key()==d.plugin.key() && p->plugin().getState(a,b) && !a.empty())
        return true;
    }
    if(edited) throw std::runtime_error("Could not read settings from "+d.displayName+". Your edits remain open.");
    return false;
  };
}

void Session::offered(double at) {
  if(!proposal || !s_.wisdom.enabled()) return;
  auto& p=*proposal;
  p.context=s_.context(p.index,at);
  auto& e=p.evidence;
  e.id=id_+"-suggest-"+std::to_string(++offers_);
  e.kind="propose";
  if(p.action.empty()) {
    bool level=std::abs(p.level-p.oldLevel)>.05;
    e.topic=level?"level":"pan";
    e.amount=level?p.level-p.oldLevel:p.pan-p.oldPan;
    e.direction=(e.amount>.05)-(e.amount<-.05);
  } else if(p.action=="humanize" || p.action=="swing" || p.action=="tighten") {
    e.topic="timing";e.direction=p.action=="tighten"?-1:1;
  } else if(p.action=="softer") {
    e.topic="velocity";e.direction=-1;
  } else {
    p.context.role="song";p.context.track.clear();
    e.topic="density";e.direction=p.action=="repeat"?0:p.action=="breakdown"?-1:1;
  }
  s_.wisdom.observe(p.context,e);
}
void Session::observed(int track,wisdom::Event e,double at) {
  if(!s_.wisdom.enabled() || history_.empty()) return;
  history_.back().evidence=e.id=id_+"-edit-"+std::to_string(revision_);
  s_.wisdom.observe(s_.context(track,at),std::move(e));
}

void Session::reset() {
  if (busy()) finish(owner_, false);
  history_.clear();
  future_.clear();
  proposal.reset();
  handles_.clear();
  revision_ = clean_ = content_ = 0;
  uuid_t u;
  char text[37];
  uuid_generate_random(u);
  uuid_unparse_lower(u, text);
  id_ = text;
  s_.selTrack = -1;
  s_.selDevice = nullptr;
  s_.revealControl=-1;
  s_.editor = {};
  s_.demo=false;
  s_.projectFile={};
  s_.projectFile.projectId=s_.projectFile.lineage=id_;
  s_.collected.clear();
  s_.recovery={};
  s_.nextRecovery=0;
  s_.recoveryRevision=0;
  s_.notification.clear();
  s_.agentEvent.clear();
  s_.assistantSource.clear();s_.productionScope.clear();snapshots_.clear();
  s_.touchedPlugins.clear();
  s_.pluginPanels.clear();
  s_.structure = 0;
  s_.edits.clear();
  s_.importAt.reset();
  s_.deferredMove = {};
  s_.dirty = false;
}

void Session::changed() {
  snapshots_.clear();
  if (busy()) finish(owner_, false);
  history_.clear();
  future_.clear();
  proposal.reset();
  content_ = ++revision_;
  s_.dirty = true;
}

void Session::saved() {
  clean_ = content_;
  s_.dirty = false;
}

void Session::select(int index) {
  if (index == s_.selTrack || !s_.track(index)) return;
  s_.selTrack = index;
  s_.editor.clear();
  s_.revealLane = true;
  s_.selDevice = nullptr;
  s_.revealTrack = true;
  for (int p = s_.song()->tracks[index]->parent; p >= 0; p = s_.song()->tracks[p]->parent)
    s_.track(p)->folded = false;
}

// Model owners stay alive in history. In particular a mixer edit may still
// refer to a track that has subsequently been removed from the arrangement.
namespace {
// Rebuild retains processors still in use. Capture the settings of anything
// leaving the graph, including when an Undo is itself removing a device.
std::string preserveRemoved(State& s,int index,const std::vector<DevicePtr>& keep) {
  auto capture=s.runningStates();
  try {
    for(auto& d:s.track(index)->devices) {
      if(d->kind==DeviceKind::Native || std::find(keep.begin(),keep.end(),d)!=keep.end()) continue;
      if(!s.engine.flushPluginEdits()) return "Finish the plug-in edit before removing this device.";
      std::vector<uint8_t> a,b;
      if(capture(*d,a,b)) {d->state=std::move(a);d->state2=std::move(b);}
    }
  } catch(const std::exception& ex) {return ex.what();}
  return {};
}
}
std::string Session::replaceTracks(std::vector<TrackPtr> tracks,int selected,double end) {
  auto swap=[this,tracks=std::move(tracks),selected,end]() mutable -> std::string {
    for(int i=0;i<int(s_.set->tracks.size());++i)
      if(std::find(tracks.begin(),tracks.end(),s_.set->tracks[i])==tracks.end())
        if(auto why=preserveRemoved(s_,i,{});!why.empty()) return why;
    s_.engine.rebuild({},[&] {
      s_.set->tracks.swap(tracks);
      for(auto& t:s_.set->tracks) s_.relink(t->audioClips);
      std::swap(s_.set->songEnd,end);
    });
    std::swap(s_.selTrack,selected);
    ++s_.structure;
    s_.editor.clear();
    s_.selDevice=nullptr;
    s_.revealLane=s_.revealTrack=true;
    return {};
  };
  if(auto why=swap();!why.empty()) return why;
  recordChecked(std::move(swap));
  return {};
}
std::string Session::addTracks(std::vector<TrackPtr> additions) {
  if(!s_.song() || busy() || !s_.edits.empty() || additions.empty()) return "Finish editing before adding a track";
  auto next=s_.set->tracks;
  int first=int(next.size());

  double end=s_.set->songEnd;
  for(auto& track:additions) {
    if(!track) return "Missing track";
    for(auto& c:track->audioClips) end=std::max(end,c.t.end);
    for(auto& c:track->midiClips) end=std::max(end,c.t.end);
    while(s_.set->findTrack(track->id) || std::any_of(next.begin(),next.end(),[&](auto& t){return t->id==track->id;}))
      ++track->id;
    next.push_back(std::move(track));
  }
  return replaceTracks(std::move(next),first,end);
}
std::string Session::removeTrack(int index) {
  if(!s_.song() || !s_.set->nativeProject || busy() || !s_.edits.empty() ||
     index<0 || index>=s_.song()->firstReturn) return "Choose a track in an Easypants project";
  auto next=s_.set->tracks;
  for(auto& t:next) if(t->duck.source==next[index]->id || t->groupId==next[index]->id)
    return "Disconnect sends, sidechains and group members before removing their destination";
  if(next.size()<=1) return "Keep at least one track";
  next.erase(next.begin()+index);
  return replaceTracks(std::move(next),std::min(index,s_.song()->firstReturn-2),s_.set->songEnd);
}
std::string Session::chain(int index,std::vector<DevicePtr> devices) {
  auto* t=s_.track(index);
  if(!t || t->frozen || busy() || !s_.edits.empty()) return "Choose an unfrozen track";

  bool instrument=false;
  for(auto& d:devices) if(d->isInstrument) {
    if(instrument || t->type!=TrackType::Midi) return "Choose a single instrument on a MIDI track";
    instrument=true;
  }
  auto swap=[this,index,devices=std::move(devices)]() mutable -> std::string {
    auto& track=*s_.track(index);
    if(auto why=preserveRemoved(s_,index,devices);!why.empty()) return why;
    s_.engine.rebuild({},[&]{track.devices.swap(devices);});
    s_.selDevice=nullptr;
    ++s_.structure;
    return {};
  };
  if(auto why=swap();!why.empty()) return why;
  recordChecked(std::move(swap));
  observed(index,{"","manual","device",""});
  return {};
}

std::string Session::label(int index,const std::string& name,int color) {
  if(!s_.track(index) || !s_.set->nativeProject || busy() || !s_.edits.empty() ||
     name.empty() || name.size()>128 || color<0 || color>69) return "Choose a track name and colour";
  auto swap=[this,index,value=std::string(name),color]() mutable {
    auto t=s_.track(index);
    std::swap(t->name,value);
    s_.song()->tracks[index]->name=t->name;
    std::swap(t->color,color);
    ++s_.structure;
  };
  swap(); record(std::move(swap));
  return {};
}
std::string Session::tempo(double bpm) {
  if(!s_.song() || !s_.set->nativeProject || busy() || !s_.edits.empty() ||
     !std::isfinite(bpm) || bpm<40 || bpm>240) return "Choose 40 to 240 BPM in an Easypants project";
  if(std::abs(bpm-s_.set->tempo)<1.e-8) return {};
  // Unwarped audio retains its duration in seconds. Never silently overwrite
  // the next clip, or detach an edited crossfade, during a tempo change.
  std::map<int,Regions> audio;
  double end=s_.set->songEnd;
  for(int i=0;i<s_.song()->firstReturn;++i) {
    auto t=s_.track(i);
    if(t->audioClips.empty()) continue;
    auto& clips=audio[i].audio=t->audioClips;
    std::sort(clips.begin(),clips.end(),[](auto& a,auto& b){return a.t.start<b.t.start;});
    double last=0;
    for(auto& c:clips) {
      if(c.crossfadeIn || c.t.start<last-1.e-7) return "Move overlapping audio or clear crossfades before changing tempo";
      if(c.sourceBpm>0) {
        c.fadeIn*=s_.set->tempo/bpm;
        c.fadeOut*=s_.set->tempo/bpm;
      } else c.t.end=c.t.start+(c.t.end-c.t.start)*bpm/s_.set->tempo;
      last=c.t.end;
      end=std::max(end,last);
      invalidate(c.t);
    }
  }
  auto swap=[this,bpm,end,audio=std::move(audio)]() mutable {
    double beat=s_.engine.beat();
    s_.engine.rebuild({},[&] {
      std::swap(bpm,s_.set->tempo);
      std::swap(end,s_.set->songEnd);
      setParam(*s_.set->master->mixer.tempo,s_.set->tempo);
      for(auto& [index,r]:audio) {
        s_.relink(r.audio);
        r.audio.swap(s_.set->tracks[index]->audioClips);
      }
    });
    s_.engine.locate(beat);
    ++s_.structure;
  };
  swap();record(std::move(swap));
  return {};
}

void Session::graphEdit(std::function<void()> exchange) {
  auto swap=[this,exchange=std::move(exchange)] {
    s_.engine.rebuild({},exchange);
    s_.selDevice=nullptr;s_.editor.clear();++s_.structure;
  };
  swap();record(std::move(swap));
}
std::string Session::snapshot(const std::string& name,bool restore) {
  if(busy() || proposal || !s_.edits.empty()) return "Finish the active edit first";
  if(!restore) {
    if(!snapshots_.emplace(name,content_).second) return "Choose a new snapshot name";
    return {};
  }
  if(!snapshots_.contains(name)) return "Unknown session snapshot";
  auto target=snapshots_.at(name);
  if(content_==target) return {};
  auto has=[&](auto& entries) {return std::any_of(entries.begin(),entries.end(),
    [&](auto& entry){return entry.content==target;});};
  bool back=has(history_);
  if(!back && !has(future_)) return "Snapshot is on a discarded redo branch";
  while(content_!=target) if(!(back?undo():redo())) return "Restore interrupted. Inspect current revision";
  return {};
}

void Session::record(std::function<void()> restore) {
  recordChecked([restore=std::move(restore)]{restore();return std::string{};});
}

void Session::recordChecked(CheckedEdit restore) {
  proposal.reset();
  future_.clear();
  history_.push_back({content_, std::move(restore),{}});

  content_ = ++revision_;
  s_.dirty = true;
}

bool Session::undo() { return travel(history_,future_); }
bool Session::redo() { return travel(future_,history_); }

bool Session::travel(std::deque<Entry>& from, std::deque<Entry>& to) {
  if (busy() || from.empty() || !s_.edits.empty()) return false;
  if(auto why=from.back().restore();!why.empty()) {s_.notify(why);return false;}
  proposal.reset();
  auto entry = std::move(from.back());
  from.pop_back();
  std::swap(content_,entry.content);
  to.push_back(std::move(entry));
  ++revision_;
  s_.dirty = content_ != clean_;
  if(!to.back().evidence.empty()) s_.wisdom.observe(s_.context(s_.selTrack),
    {id_+"-travel-"+std::to_string(revision_),&from==&history_?"undo":"redo","",to.back().evidence});
  return true;
}

bool Session::begin(const std::string& owner, int track, const Values& fields) {
  if (busy() || fields.empty() || owner.empty() || !s_.track(track) || !s_.edits.empty()) return false;
  Values start;
  for (auto [p, v] : fields) {
    if (!p || !p->automation.empty()) return false;
    start.push_back({p, p->value});
  }
  ++previewEpoch_;
  before_ = std::move(start);
  owner_ = owner;
  target_ = track;
  return true;
}

bool Session::preview(const std::string& owner, int track, const Values& fields) {
  if (!busy() || !owns(owner) || track != target_ || fields.size() != before_.size()) return false;
  for (size_t i = 0; i < fields.size(); ++i)
    if (fields[i].param != before_[i].param || !std::isfinite(fields[i].value)) return false;
  for (auto [p, v] : fields) setParam(*p, v);
  return true;
}

namespace {
PluginInstance* activePlugin(State& s,int track,Device* device) {
  if(!device || !s.track(track)) return nullptr;
  for(auto& p:s.song()->tracks[track]->chain) if(p)
    if(auto* pp=dynamic_cast<PluginProcessor*>(p->find(device))) return &pp->plugin();
  return nullptr;
}
// Undoing the first real gesture restores the original opaque state policy.
// A second edit must keep the first marked, including over redo and removal.
void swapEdited(State& s,Device* device,bool& edited) {
  const bool current=s.touchedPlugins.count(device);
  if(edited) s.touchedPlugins.insert(device);
  else s.touchedPlugins.erase(device);
  edited=current;
}
}
void Session::pumpEditors() {
  // A separate editor may be open on another strip, even with Classic hidden.
  // Keep each completed drag together, also when it changed multiple parameters.
  s_.engine.visitPlugins([&](int track,Device& d,PluginInstance& plugin) {
    plugin.idle();
    if(busy() || !s_.edits.empty()) return;
    for(auto& gesture:plugin.takeGestures()) {
      if(gesture.empty()) continue;
      bool edited=!s_.touchedPlugins.insert(&d).second;
      record([this,track,device=&d,edited,changes=std::move(gesture)]() mutable {
        if(auto* current=activePlugin(s_,track,device)) {
          for(auto& c:changes) if(c.index>=0 && c.index<current->numParams()) {
            current->setParamValue(c.index,c.before);
            std::swap(c.before,c.after);
          }
          swapEdited(s_,device,edited);
        }
      });
      observed(track,{"","manual","device",""});
    }
  });
}

bool Session::adjustPlugin(int track,Device& device,int index,float value) {
  if(!std::isfinite(value) || !s_.edits.empty() || (busy() &&
     (!owns("plugin") || track!=target_ || editingPlugin_!=&device))) return false;
  auto* pl=activePlugin(s_,track,&device);
  if(!pl || index<0 || index>=pl->numParams()) return false;
  auto control=pl->control(index);
  if(control.readOnly || control.hidden) return false;
  auto slot="Plugin/"+std::to_string(pl->paramId(index));
  for(auto& p:device.params) if(p && p->path==slot && !p->automation.empty()) return false;
  auto old=pl->paramValue(index);
  value=std::clamp(value,0.f,1.f);
  if(control.steps>0) value=std::round(double(value)*control.steps)/control.steps;
  if(old==value) return true;
  if(!busy()) {
    ++previewEpoch_;
    owner_="plugin";
    target_=track;
    editingPlugin_=&device;
    originalPluginValues_.clear();
  }
  originalPluginValues_.try_emplace(index,old);
  pl->setParamValue(index,value);
  return true;
}

bool Session::finish(const std::string& owner, bool commit) {
  if (!busy() || !owns(owner)) return false;
  if(owns("plugin")) {
    int edited=target_;
    auto* pl=activePlugin(s_,target_,editingPlugin_);
    bool changed=pl && std::any_of(originalPluginValues_.begin(),originalPluginValues_.end(),
      [&](auto kv){return pl->paramValue(kv.first)!=kv.second;});
    bool touched=s_.touchedPlugins.count(editingPlugin_);
    if(commit && changed) s_.touchedPlugins.insert(editingPlugin_);
    auto restore=[this,track=target_,device=editingPlugin_,touched,values=std::move(originalPluginValues_)]() mutable {
      // A removed device can be reinstated by undo with a different processor.
      if(auto* current=activePlugin(s_,track,device)) {
        for(auto& [i,v]:values) if(i<current->numParams()) {
          auto previous=current->paramValue(i);
          current->setParamValue(i,v);
          v=previous;
        }
        swapEdited(s_,device,touched);
      }
    };
    editingPlugin_=nullptr;
    ++previewEpoch_;
    owner_.clear();target_=-1;
    if(!commit) restore();
    else if(changed) {record(std::move(restore));observed(edited,{"","manual","device",""});}
    return true;
  }
  if (reviewing() && proposal && proposal->exchange) {
    ++previewEpoch_;
    owner_.clear();
    if(commit) record(std::move(proposal->exchange));
    else proposal->exchange();
    return true;
  }
  bool different = false;
  for (auto [p, v] : before_) different |= p->value != v;
  int edited=target_;
  wisdom::Event event;
  if(commit && different && !reviewing() && s_.wisdom.enabled()) {
    if(auto* t=s_.track(edited)) for(auto [p,original]:before_) {
      if(p->value==original || !p->automation.empty()) continue;
      if(p==t->mixer.volume.get()) {
        event.topic="level";event.amount=ampToDb(p->value)-ampToDb(original);
      } else if(p==t->mixer.pan.get()) {
        event.topic="pan";event.amount=100*(p->value-original);
      } else {
        event.kind="manual";
        event.topic=(p==t->mixer.solo.get() || p==t->mixer.speaker.get())?"balance":"device";
        event.amount=0;
        continue;
      }
      if(std::abs(event.amount)<(event.topic=="level"?.25:3)) {event.topic.clear();continue;}
      event.kind="manual";event.direction=event.amount>0?1:-1;
      break;
    }
  }
  auto restore = [values = std::move(before_)]() mutable {
    for (auto& [p, v] : values) {
      double old = p->value;
      setParam(*p, v);
      v = old;
    }
  };
  ++previewEpoch_;
  owner_.clear();
  target_ = -1;
  if (!commit) restore();
  else if (different) {
    record(std::move(restore));
    if(!event.topic.empty()) observed(edited,std::move(event));
  }
  return true;
}

// Proposals never own live controls until the artist auditions one. Only the
// shared review flow may accept it. Any intervening edit invalidates the proposal.
bool Session::review(const std::string& id, const std::string& action) {
  if (!proposal || id != proposal->id || (busy() && !reviewing())) return false;
  if (action == "dismiss" || action == "original") {
    if (reviewing()) finish("proposal", false);
    if (action == "dismiss") {
      auto e=proposal->evidence;
      if(!e.id.empty()) {
        e.target=e.id;e.id+="-dismiss";e.kind="dismiss";
        s_.wisdom.observe(proposal->context,e);
      }
      proposal.reset();
    }
    return true;
  }
  if (action != "preview" && action != "keep") return false;
  if (!reviewing() && proposal->exchange) {
    if(!s_.edits.empty() || s_.deferredMove) return false;
    ++previewEpoch_;
    owner_="proposal";
    proposal->exchange();
  } else if (!reviewing()) {
    auto& p = *proposal;
    auto* t = s_.track(p.index);
    if (!t) return false;
    Values values{{t->mixer.volume.get(), dbToAmp(p.level)}, {t->mixer.pan.get(), p.pan/100}};
    if (!begin("proposal", p.index, values)) return false;
    if (!preview("proposal", p.index, values)) { finish("proposal", false); return false; }
  }
  if (action == "keep") {
    auto c=proposal->context;
    auto e=proposal->evidence;
    auto previous=revision_;
    finish("proposal", true);
    if(!e.id.empty() && revision_!=previous && !history_.empty() && s_.wisdom.enabled()) {
      e.target=e.id;e.id+="-keep";e.kind="keep";history_.back().evidence=e.id;
      s_.wisdom.observe(c,e);
    }
    proposal.reset();
  }
  return true;
}

bool Session::apply(int track, const Values& fields) {
  if (!begin("instant", track, fields)) return false;
  bool ok = preview("instant", track, fields);
  finish("instant", ok);
  return ok;
}

std::string Session::handle(uint64_t uid) {
  return handles_.try_emplace(uid, std::to_string(uid)).first->second;
}

// History owns model data, never references to vector elements. A render uid
// identifies exactly one version. Undo/redo restores that version and its handle.
void Session::invalidate(ClipTiming& clip) {
  auto stable = handle(clip.uid);
  clip.uid = newUid();
  handles_[clip.uid] = stable;
}

namespace {
template<class T> void swapLane(std::vector<T>& a, std::vector<T>& b) {
  if (a.size() == b.size()) std::swap_ranges(a.begin(), a.end(), b.begin());
  else a.swap(b);
}
template<class T> void copyIdentity(T& c) {
  c.t.uid = newUid();
  if (c.t.xml) c.t.cloneOf = c.t.xml;
  c.t.xml = nullptr;
}
bool intersects(const ClipTiming& a, const ClipTiming& b) {
  return a.start < b.end - 1e-8 && b.start < a.end - 1e-8;
}
bool plain(const AudioClip& c) {
  return !c.warped && !c.t.loopOn && !c.protectedEdges && !c.pitchCoarse && !c.pitchFine;
}
bool linked(const AudioClip& c,const std::vector<AudioClip>& lane) {
  return c.crossfadeIn || std::any_of(lane.begin(),lane.end(),[&](const auto& next){
    return next.crossfadeIn && std::abs(c.t.end-next.t.start)<1e-8;
  });
}
std::string audioEdges(AudioClip& c, double a, double b, double in, double out, double seconds) {
  if (!plain(c)) return "Trimming needs plain audio without warp, loops, pitch shifts or protected fades";
  if (!std::isfinite(in) || !std::isfinite(out) || in < 0 || out < 0 || in+out > b-a+1e-8)
    return "The two fades cannot overlap";
  auto& t = c.t;
  if (a != t.start || b != t.end) {
    double source = t.loopStart + t.startRelative + (a-t.start)*c.sourceStep(seconds);
    double until = source + (b-a)*c.sourceStep(seconds);
    if (source < -1e-8 || (b > t.end && (c.fileRate <= 0 || until > (c.fileFrames+1.)/c.fileRate)))
      return "Reached the end of the source audio";
    t.loopStart = std::max(0.,source);
    t.loopEnd = until;
    t.startRelative = 0;
    t.start = a;
    t.end = b;
  }
  // The editor operates in beats. An unwarped Live clip uses seconds.
  if (std::abs(c.fadeIn-in*seconds)>1e-10) { c.fadeIn=in*seconds; c.defaultFadeIn=false; }
  if (std::abs(c.fadeOut-out*seconds)>1e-10) { c.fadeOut=out*seconds; c.defaultFadeOut=false; }
  c.edgesChanged = true;
  return {};
}
void midiEdges(ClipTiming& t, double a, double b) {
  t.startRelative += a - t.start;
  double period = t.loopEnd - t.loopStart;
  if (t.loopOn && period > 0 && t.startRelative >= period) t.startRelative = std::fmod(t.startRelative,period);
  if (!t.loopOn) t.loopEnd = t.loopStart + t.startRelative + b - a;
  t.start = a;
  t.end = b;
}
}

double Session::Regions::first() const {
  double result = INFINITY;
  for (auto& c : audio) result = std::min(result,c.t.start);
  for (auto& c : midi) result = std::min(result,c.t.start);
  return result;
}
double Session::Regions::last() const {
  double result = 0;
  for (auto& c : audio) result = std::max(result,c.t.end);
  for (auto& c : midi) result = std::max(result,c.t.end);
  return result;
}

Session::Regions Session::read(int index, const Selection& selected) {
  Regions r;
  if (auto* t = s_.track(index)) {
    for (auto& c : t->audioClips) if (selected.count(handle(c.t.uid))) r.audio.push_back(c);
    for (auto& c : t->midiClips) if (selected.count(handle(c.t.uid))) r.midi.push_back(c);
  }
  return r;
}

std::string Session::checkLane(int index, bool desktop) {
  auto* t = s_.track(index);
  if (!t || index >= s_.song()->firstReturn || t->frozen || busy() || !s_.edits.empty()) return "Busy or frozen track";
  LiveSet lane;
  lane.tracks.push_back(s_.set->tracks.at(index));
  if (!desktop || !s_.editor.lockEnvelopes)
    for (auto* p : lane.allParams()) if (p && !p->automation.empty())
      return desktop ? "Automated track. Enable Lock envelopes to leave automation in place." : "Automated track — use a section edit";
  if (t->type == TrackType::Audio && !s_.song()->tempo->constant()) return "Audio edit needs constant tempo";
  return {};
}

void Session::commit(std::map<int, Regions> lanes, int target, Selection selection, double at) {
  int edited=target>=0?target:lanes.begin()->first;
  double end = s_.set->songEnd;
  for (auto& [i,lane] : lanes) end = std::max(end,lane.last());
  auto exchange = [this, lanes=std::move(lanes), target, selection=std::move(selection), end]() mutable {
    s_.engine.rebuild({}, [&] {
      for (auto& [i,lane] : lanes) {
        auto& t = *s_.set->tracks.at(i);
        s_.relink(lane.audio);
        swapLane(t.audioClips,lane.audio);
        swapLane(t.midiClips,lane.midi);
      }
      std::swap(end,s_.set->songEnd);
    });
    if (target >= 0) {
      if (target != s_.selTrack) {
        s_.selDevice = nullptr;
        s_.revealLane = s_.revealTrack = true;
      }
      std::swap(s_.selTrack,target);
      s_.editor.range={};
      s_.editor.regions.swap(selection);
      s_.editor.notes.clear();
      s_.editor.piano = false;
    }
  };
  exchange();
  record(std::move(exchange));
  observed(edited,{"","manual","region",""},at);
}

// Only the selected lane and (for a vertical drag) its destination change.
// Validate every neighbour before pausing the graph or publishing any edits.
std::string Session::place(int source, const Selection& selected, int target, double start, const Regions* paste) {
  if (!paste) if (auto why = checkLane(source); !why.empty()) return why;
  if (target >= 0) if (auto why = checkLane(target); !why.empty()) return why;
  auto group = paste ? *paste : read(source,selected);
  if (group.empty() || (!paste && group.audio.size()+group.midi.size() != selected.size())) return "Select a region";
  for (auto& c:group.audio) {
    if (c.crossfadeIn && std::none_of(group.audio.begin(),group.audio.end(),[&](const auto& other){
        return std::abs(other.t.end-c.t.start)<1e-8;})) return "Select both sides of the crossfade or clear it first";
    if (!paste) for (const auto& other:s_.track(source)->audioClips)
      if (other.crossfadeIn && std::abs(other.t.start-c.t.end)<1e-8 && !selected.count(handle(other.t.uid)))
        return "Select both sides of the crossfade or clear it first";
  }
  if (target >= 0 && (!std::isfinite(start) || start < 0 || start > s_.set->songEnd+128)) return "Outside the editable range";
  double first=group.first();
  double delta = start-first;
  if (!paste && source == target && std::abs(delta)<1e-8) return {};
  if (!paste && source==target && selected.size()==1 && !s_.editor.lockEnvelopes && !s_.set->nativeProject)
    return move(source,*selected.begin(),start);
  std::map<int,Regions> lanes;
  for (int i : {paste ? -1 : source, target}) if (i >= 0 && !lanes.count(i)) {
    auto* t = s_.track(i);
    lanes.emplace(i,Regions{t->audioClips,t->midiClips});
  }
  Selection result;
  auto transfer = [&](auto& clips, auto field, TrackType kind) -> std::string {
    if (clips.empty()) return {};
    if (target >= 0 && s_.track(target)->type != kind) return "Choose a track of the same type";
    if (!paste) std::erase_if(lanes.at(source).*field,[&](auto& c){ return selected.count(handle(c.t.uid)); });
    if(target>=0) std::sort(clips.begin(),clips.end(),[](auto& a,auto& b){return a.t.start<b.t.start;});
    double last=0;
    for (auto& c : clips) {
      if (c.t.disabled) return "Disabled regions are protected";
      if (target < 0) continue;
      c.t.start += delta;
      c.t.end += delta;
      if(c.t.start<last-1.e-8) return "Choose regions that do not overlap each other";
      last=c.t.end;
      auto& into = lanes.at(target).*field;
      if(std::any_of(into.begin(),into.end(),[&](auto& other){return intersects(other.t,c.t);})) {
        auto why=makeRoom(lanes.at(target),c.t,kind);
        if(!why.empty()) return why;
      }
      if (paste) copyIdentity(c);
      else invalidate(c.t);
      result.insert(handle(c.t.uid));
      into.push_back(std::move(c));
    }
    if(target>=0 && s_.set->nativeProject) {
      auto& into=lanes.at(target).*field;
      std::sort(into.begin(),into.end(),[](auto& a,auto& b){return a.t.start<b.t.start;});
    }
    return {};
  };
  if (auto why = transfer(group.audio,&Regions::audio,TrackType::Audio); !why.empty()) return why;
  if (auto why = transfer(group.midi,&Regions::midi,TrackType::Midi); !why.empty()) return why;
  commit(std::move(lanes), target < 0 ? source : target, std::move(result),target<0?first:start);
  return {};
}

// A bridge move targets one handle without changing the desktop selection.
std::string Session::move(int index, const std::string& id, double start) {
  if (auto why = checkLane(index,false); !why.empty()) return why;
  if (!std::isfinite(start) || start < 0 || start > s_.set->songEnd+128) return "Outside the editable range";
  auto* t = s_.track(index);
  Regions lane{t->audioClips,t->midiClips};
  auto shift = [&](auto& clips) -> std::string {
    for (auto& c : clips) if (handle(c.t.uid) == id && !c.t.disabled) {
      if (std::abs(c.t.start-start)<1e-8) return {};
      if constexpr (std::is_same_v<std::decay_t<decltype(c)>,AudioClip>)
        if (linked(c,clips)) return "Select both sides of the crossfade or clear it first";
      c.t.end += start-c.t.start;
      c.t.start = start;
      for (auto& other : clips) if (&other != &c && intersects(c.t,other.t)) return "That would overlap another region";
      invalidate(c.t);
      commit({{index,std::move(lane)}},-1,{},start);
      return {};
    }
    return "Unknown or disabled clip";
  };
  return t->type == TrackType::Audio ? shift(lane.audio) : shift(lane.midi);
}

std::string Session::resize(int index, const std::string& id, double a, double b, double in, double out) {
  if (auto why = checkLane(index); !why.empty()) return why;
  if (!std::isfinite(a) || !std::isfinite(b) || a < 0 || b-a < 1./64 || b > s_.set->songEnd+128)
    return "Keep the region inside the arrangement and at least 1/64 beat long";
  auto* t = s_.track(index);
  Regions lane{t->audioClips,t->midiClips};
  auto adjust = [&](auto& clips) -> std::string {
    for (auto& c : clips) if (!c.t.disabled && handle(c.t.uid)==id) {
      bool same = a==c.t.start && b==c.t.end;
      if constexpr (std::is_same_v<std::decay_t<decltype(c)>,AudioClip>) {
        if (linked(c,clips)) return "Adjust the crossfade at the join, or clear it before trimming";
        double bpm=s_.song()->tempo->tempoAt(a);
        if (same && in==c.fadeBeats(true,bpm) && out==c.fadeBeats(false,bpm)) return {};
        if (auto why = audioEdges(c,a,b,in,out,60./s_.song()->tempo->tempoAt(a)); !why.empty()) return why;
      } else {
        if (same) return {};
        midiEdges(c.t,a,b);
      }
      for (auto& other : clips) if (&c!=&other && intersects(c.t,other.t)) return "That would overlap another region";
      invalidate(c.t);
      commit({{index,std::move(lane)}},-1,{},a);
      return {};
    }
    return "Unknown or disabled clip";
  };
  return t->type == TrackType::Audio ? adjust(lane.audio) : adjust(lane.midi);
}

std::string Session::trim(int index, const std::string& id, double left, double right, double in, double out) {
  if (auto why=checkLane(index,false); !why.empty()) return why;
  if (left < 0 || right < 0) return "Use non-negative beats";
  if (auto* t = s_.track(index)) for (auto& c : t->audioClips) if (handle(c.t.uid)==id)
    return resize(index,id,c.t.start+left,c.t.end-right,in,out);
  return "Unknown clip";
}

std::string Session::split(int index, const std::string& id, double at) {
  if (auto why = checkLane(index); !why.empty()) return why;
  auto* t = s_.track(index);
  Regions lane{t->audioClips,t->midiClips};
  auto divide = [&](auto& clips) -> std::string {
    for (auto& c : clips) if (handle(c.t.uid)==id && !c.t.disabled) {
      double a=c.t.start, b=c.t.end;
      if (!std::isfinite(at) || at-a < 1./64 || b-at < 1./64) return "Click inside the region to set the split point";
      auto right = c;
      copyIdentity(right);
      if constexpr (std::is_same_v<std::decay_t<decltype(c)>,AudioClip>) {
        double seconds = 60./s_.song()->tempo->tempoAt(at);
        if (linked(c,clips)) return "Clear the crossfade before splitting";
        if (auto why=audioEdges(c,a,at,c.fadeIn/seconds,0,seconds); !why.empty()) return why;
        if (auto why=audioEdges(right,at,b,0,right.fadeOut/seconds,seconds); !why.empty()) return why;
        c.defaultFadeOut=right.defaultFadeIn=s_.automaticFades;
        c.curveOut=right.curveIn=0;
      } else {
        const double first=c.t.loopStart+c.t.startRelative;
        midiEdges(c.t,a,at);
        midiEdges(right.t,at,b);
        double cut=right.t.loopStart+right.t.startRelative;
        double pass=c.t.loopOn && first+at-a>=c.t.loopEnd ? c.t.loopStart : first;
        for (auto& note:right.notes) {
          if (!note.enabled || note.time<pass || note.time>=cut || note.time+note.duration<=cut) continue;
          if (c.t.loopOn && cut+b-at>c.t.loopEnd)
            return "Split this repeating pattern between held notes";
          note.duration-=cut-note.time;
          note.time=cut;
          right.notesChanged=true;
        }
      }
      invalidate(c.t);
      auto newId = handle(right.t.uid);
      clips.push_back(std::move(right));
      commit({{index,std::move(lane)}},index,{newId},at);
      return {};
    }
    return "Choose an active region";
  };
  return t->type == TrackType::Audio ? divide(lane.audio) : divide(lane.midi);
}

std::string Session::followTempo(int index,const std::string& id,bool follow) {
  if(auto why=checkLane(index);!why.empty()) return why;
  auto t=s_.track(index);
  if(!s_.set->nativeProject || t->type!=TrackType::Audio) return "Choose Easypants audio";
  Regions lane{t->audioClips,{}};
  for(auto& c:lane.audio) if(handle(c.t.uid)==id && !c.t.disabled) {
    if((c.sourceBpm>0)==follow) return {};
    if(!plain(c) || linked(c,lane.audio)) return "Choose a plain region without a manual crossfade";
    if(!follow) {
      double ratio=s_.set->tempo/c.sourceBpm;
      c.t.end=c.t.start+(c.t.end-c.t.start)*ratio;
      c.fadeIn*=ratio;c.fadeOut*=ratio;
      for(auto& other:lane.audio) if(&other!=&c && intersects(c.t,other.t))
        return "Make space after this region before restoring its original speed";
    }
    c.sourceBpm=follow?s_.set->tempo:0;
    invalidate(c.t);
    const double at=c.t.start;
    commit({{index,std::move(lane)}},-1,{},at);
    return {};
  }
  return "Choose an active audio region";
}

std::string Session::curve(int index,const std::string& id,bool incoming,double amount) {
  if(auto why=checkLane(index);!why.empty()) return why;
  if(!s_.set->nativeProject || !std::isfinite(amount) || std::abs(amount)>1) return "Choose Easypants audio";
  auto t=s_.track(index);
  Regions lane{t->audioClips,t->midiClips};
  for(auto& c:lane.audio) if(handle(c.t.uid)==id && !c.t.disabled) {
    if(!plain(c)) return "Choose plain audio";
    if(incoming && c.crossfadeIn) return "Shape the crossfade on the previous region";
    auto& value=incoming?c.curveIn:c.curveOut;
    if(value==amount) return {};
    value=amount;
    invalidate(c.t);
    // A linked incoming render uses the mirror of the outgoing curve.
    if(!incoming) for(auto& other:lane.audio)
      if(std::abs(other.t.start-c.t.end)<1.e-8) invalidate(other.t);
    const double at=incoming?c.t.start:c.t.end;
    commit({{index,std::move(lane)}},-1,{},at);
    return {};
  }
  return "Choose an active audio region";
}

std::string Session::fades(int index,const Selection& ids,Fade action,double beats) {
  if (auto why=checkLane(index); !why.empty()) return why;
  auto* t=s_.track(index);
  Regions lane{t->audioClips,t->midiClips};
  std::vector<AudioClip*> clips;
  for (auto& c:lane.audio) if (!c.t.disabled) clips.push_back(&c);
  std::sort(clips.begin(),clips.end(),[](auto* a, auto* b){return a->t.start<b->t.start;});
  std::set<AudioClip*> changed;
  auto selected=[&](AudioClip& c){return ids.count(handle(c.t.uid));};
  bool reset=action==Fade::Reset || action==Fade::Clear;
  bool automatic=action==Fade::Reset && s_.automaticFades;
  for (size_t i=0;i<clips.size();++i) {
    auto& b=*clips[i];
    if (reset && selected(b)) {
      b.defaultFadeIn=b.defaultFadeOut=automatic;
      b.fadeIn=b.fadeOut=0;
      b.curveIn=b.curveOut=0;
      changed.insert(&b);
    }
    if (!i) continue;
    auto& a=*clips[i-1];
    if (std::abs(a.t.end-b.t.start)>1e-8) continue;
    if (reset) {
      if (!b.crossfadeIn || (!selected(a) && !selected(b))) continue;
      a.fadeOut=b.fadeIn=0;
      a.curveOut=b.curveIn=0;
      b.crossfadeIn=0;
      a.defaultFadeOut=b.defaultFadeIn=automatic;
    } else {
      if (ids.size()>1 ? !(selected(a) && selected(b)) :
          !selected(action==Fade::JoinBefore?b:a)) continue;
      double seconds=60./s_.song()->tempo->tempoAt(b.t.start);
      double duration=beats>0?beats*seconds:AudioClip::defaultFadeSeconds;
      if (!std::isfinite(duration) || duration+a.fadeIn>(a.t.end-a.t.start)*seconds+1e-8)
        return "The crossfade would overlap the first fade";
      if (duration*b.sourceStep(seconds)/seconds>b.t.loopStart+b.t.startRelative+1e-8)
        return "Trim the start of the right clip to leave more source audio before the join";
      a.fadeOut=duration;
      b.fadeIn=0;
      b.crossfadeIn=1;
      a.defaultFadeOut=b.defaultFadeIn=false;
    }
    changed.insert(&a);
    changed.insert(&b);
  }
  if (changed.empty()) return "Choose adjacent audio regions on one track";
  for (auto* clip:changed) {
    if (!plain(*clip)) return "This action needs plain audio without warp, loops, pitch or protected edges";
    invalidate(clip->t);
    clip->edgesChanged=true;
  }
  double at=INFINITY;
  for(auto* clip:changed) at=std::min(at,clip->t.start);
  commit({{index,std::move(lane)}},-1,{},at);
  return {};
}

std::string Session::createMidi(int index, double start, double end) {
  if (auto why = checkLane(index); !why.empty()) return why;
  if (!std::isfinite(end) || end-start < 1./64 || end > s_.set->songEnd+128) return "Invalid MIDI region length";
  MidiClip c;
  c.t.name = "MIDI";
  c.t.color = s_.track(index)->color;
  c.t.end = c.t.loopEnd = end-start;
  Regions group;
  group.midi.push_back(c);
  return place(index,{},index,start,&group);
}

// Validate against the final positions, so neighbouring notes can move together.

std::string Session::notes(int index, const std::string& id, const std::vector<NoteEdit>& edits) {
  Track* t = s_.track(index);
  if (!t || t->frozen || busy() || !s_.edits.empty()) return "Busy or frozen track";
  if (edits.empty()) return "Select notes in one clip";
  for (auto& c : t->midiClips) {
    if (handle(c.t.uid) != id || c.t.disabled) continue;
    using Changes = std::map<size_t, MidiNote>;
    Changes before, after;
    const auto& timing = c.t;
    const double first = timing.loopStart + timing.startRelative;
    const double end = first + timing.end - timing.start;
    for (auto& e : edits) {
      if (e.id < 0 || e.key < 0 || e.key > 127 || !std::isfinite(e.velocity) || e.velocity < 1 || e.velocity > 127)
        return "Invalid MIDI value";
      size_t i = c.notes.size();
      for (size_t j = 0; j < c.notes.size(); ++j) if (c.notes[j].noteId == e.id) {
        if (i != c.notes.size()) return "Ambiguous note";
        i = j;
      }
      if (i == c.notes.size() || !c.notes[i].enabled) return "Unknown or disabled note";
      if (before.count(i)) return "Duplicate note edit";
      const auto& old = before[i] = c.notes[i];
      auto& n = after[i] = old;
      n.key = e.key;
      n.velocity = float(e.velocity);
      n.time = e.time.value_or(old.time);
      n.duration = e.duration.value_or(old.duration);
      if (n.time == old.time && n.duration == old.duration) continue;
      if (!std::isfinite(n.time) || !std::isfinite(n.duration) || n.duration < 1./960)
        return "Invalid note length or start";
      // A pickup before the loop and its repeating body have different bounds.
      double lo = first, hi = end;
      if (timing.loopOn) {
        if (timing.loopEnd <= timing.loopStart) return "Invalid loop";
        if (old.time < timing.loopStart) hi = std::min(end, timing.loopStart);
        else {
          lo = std::max(first, timing.loopStart);
          hi = std::min(end, timing.loopEnd);
          if (end > timing.loopEnd && old.time < first) {
            lo = timing.loopStart;
            hi = std::min(first, timing.loopStart + end - timing.loopEnd);
          }
        }
      }
      if (n.time < lo - 1e-9 || n.time + n.duration > hi + 1e-9)
        return "Keep the note within its clip or loop";
    }
    bool changed = false;
    for (auto& [i, n] : after) {
      const auto& old = before.at(i);
      if (n.key == old.key && n.time == old.time && n.duration == old.duration) {
        changed |= n.velocity != old.velocity;
        continue;
      }
      changed = true;
      for (size_t j = 0; j < c.notes.size(); ++j) if (i != j) {
        const auto pos = after.find(j);
        const auto& other = pos == after.end() ? c.notes[j] : pos->second;
        if (other.key == n.key && other.time < n.time + n.duration - 1e-9 && other.time + other.duration > n.time + 1e-9)
          return "Overlapping note";
      }
    }
    if (!changed) return {};
    auto updated = c;
    for (auto& [i,n] : after) updated.notes[i] = n;
    changeMidi(index, size_t(&c-t->midiClips.data()), std::move(updated), s_.editor.notes);
    return {};
  }
  return "Unknown or disabled clip";
}

void Session::changeMidi(int index, size_t slot, MidiClip clip, std::set<int64_t> selection) {
  // One gesture is one observation. Only infer a preference when every
  // velocity change goes the same way. Never store the notes themselves.
  const auto& before=s_.track(index)->midiClips[slot].notes;
  double at=clip.t.start;
  wisdom::Event event{"","manual","notes",""};
  if(s_.wisdom.enabled() && before.size()==clip.notes.size()) {
    size_t count=0;
    double sum=0, first=INFINITY;
    for(size_t i=0;i<before.size();++i) {
      const auto& n=clip.notes[i];
      double delta=n.velocity-before[i].velocity;
      if(n.noteId!=before[i].noteId || sum*delta<0) {count=0;break;}
      if(delta==0) continue;
      sum+=delta;++count;
      first=std::min(first,n.time-clip.t.loopStart-clip.t.startRelative);
    }
    if(count && std::abs(sum)>=count) {
      event.topic="velocity";event.direction=sum>0?1:-1;event.amount=sum/count;
      if(first>=0 && first<clip.t.end-at) at+=first;
    }
  }
  clip.notesChanged = true;
  invalidate(clip.t);
  auto exchange = [this,index,slot,clip=std::move(clip),selection=std::move(selection)]() mutable {
    s_.engine.rebuild({}, [&] { std::swap(s_.set->tracks[index]->midiClips[slot], clip); });
    if (index==s_.selTrack && s_.editor.regions.count(handle(clip.t.uid))) s_.editor.notes.swap(selection);
  };
  exchange();
  record(std::move(exchange));
  observed(index,std::move(event),at);
}

std::string Session::eraseNotes(int index, const std::string& id, const std::set<int64_t>& ids) {
  auto* t = s_.track(index);
  if (!t || t->frozen || busy() || !s_.edits.empty() || ids.empty()) return "Choose editable notes";
  for (auto& c : t->midiClips) if (!c.t.disabled && handle(c.t.uid)==id) {
    auto copy = c;
    auto count = std::erase_if(copy.notes,[&](auto& n){return n.enabled && n.noteId>=0 && ids.count(n.noteId);});
    if (count != ids.size()) return "Unknown or disabled note";
    changeMidi(index,size_t(&c-t->midiClips.data()),std::move(copy),{});
    return {};
  }
  return "Unknown or disabled region";
}

std::string Session::insertNotes(int index, const std::string& id, std::vector<MidiNote> add) {
  auto* t = s_.track(index);
  if (!t || t->frozen || busy() || !s_.edits.empty() || add.empty()) return "Choose an editable MIDI region";
  for (auto& c : t->midiClips) if (!c.t.disabled && handle(c.t.uid)==id) {
    auto updated = c;
    std::set<int64_t> used, selected;
    for (auto& n : c.notes) if (n.noteId<0 || !used.insert(n.noteId).second) return "Ambiguous note identities";
    int64_t next = used.empty() ? 0 : *used.rbegin();
    if (next > INT64_MAX - int64_t(add.size())) return "No free note IDs";
    auto& timing = c.t;
    double first = timing.loopStart+timing.startRelative, end = first+timing.end-timing.start;
    for (auto& n : add) {
      if (!std::isfinite(n.time) || !std::isfinite(n.duration) || n.duration<1./960 ||
          n.key<0 || n.key>127 || !std::isfinite(n.velocity) || n.velocity<1 || n.velocity>127)
        return "Invalid note";
      bool visible = n.time >= first-1e-9 && n.time+n.duration <= end+1e-9;
      if (timing.loopOn) {
        visible |= n.time>=timing.loopStart-1e-9 && n.time+n.duration <= timing.loopStart+end-timing.loopEnd+1e-9;
        visible &= n.time+n.duration<=timing.loopEnd+1e-9;
      }
      if (!visible) return "Keep notes within the region or loop";
      for (auto& other : updated.notes)
        if (other.key==n.key && other.time<n.time+n.duration-1e-9 && other.time+other.duration>n.time+1e-9)
          return "Overlapping note";
      selected.insert(n.noteId = ++next);
      updated.notes.push_back(n);
    }
    changeMidi(index,size_t(&c-t->midiClips.data()),std::move(updated),std::move(selected));
    return {};
  }
  return "Unknown or disabled region";
}
}  // namespace tgp::ui
