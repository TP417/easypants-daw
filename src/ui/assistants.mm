#include "ui/mix_effects.h"
// The local assistant protocol shares the artist's Session. No file pickers,
// arbitrary bridge forwarding, application scripting or audio upload.
#include "ui/assistants.h"
#include "ui/bridge.h"
#include "ui/constellation.h"
#include "connect/tools.h"
#include "connect/endpoint.h"
#include "devices/orbit.h"
#include "model/starter.h"
#include <filesystem>
#include <chrono>
#include <thread>
#include <cmath>

namespace fs=std::filesystem;
namespace tgp::ui {
namespace {
NSDictionary* error(NSString* why) {return @{@"error":why};}
NSDictionary* stamp(State& s,NSDictionary* fields) {
  NSMutableDictionary* result=[fields mutableCopy];
  result[@"session"]=stringOf(s.session.id());
  result[@"revision"]=@(s.session.revision());
  result[@"mode"]=s.headless?@"headless":@"window";
  result[@"studioVisible"]=@(studioVisible());
  result[@"classicVisible"]=@(classicVisible());
  result[@"privateSession"]=@(s.wisdom.isPrivate());
  result[@"dirty"]=@(s.dirty);
  result[@"canUndo"]=@(s.session.canUndo());
  result[@"canRedo"]=@(s.session.canRedo());
  return result;
}
bool matches(State& s,NSDictionary* args) {
  return [args[@"session"] isEqual:stringOf(s.session.id())] && [args[@"revision"] isEqual:@(s.session.revision())];
}
NSString* absolute(NSString* value) {
  if(!value.isAbsolutePath) return nil;
  auto path=fs::path(value.UTF8String).lexically_normal();
  for(const auto& dir:path.parent_path()) if(dir.extension()==".easypants" || dir.extension()==".app" ||
    dir.extension()==".vst3" || dir.extension()==".component" || dir.extension()==".clap") return nil;
  return stringOf(path.string());
}
int findTrack(State& s,NSNumber* track) {
  if(!track) return -1;
  int index=-1;
  for(int i=0;s.track(i);++i) if(s.track(i)->id==track.intValue) {
    if(index>=0) return -1;
    index=i;
  }
  return index;
}
NSArray* unavailable(State& s,bool activeOnly=false) {
  auto notes=[NSMutableArray array];
  for(auto& t:s.song()->tracks) {
    auto speaker=t->model->mixer.speaker;
    if(activeOnly && speaker && speaker->automation.empty() && speaker->value<=.5) continue;
    if(!t->model->frozen) for(auto& root:t->chain) {
      auto visit=[&](auto&& self,Device* d)->void {
        if(!d || (activeOnly && d->on && d->on->value<=.5 && d->on->automation.empty())) return;
        auto proc=root->find(d);
        if(!proc || !proc->loaded() || (dynamic_cast<PluginProcessor*>(proc) && !proc->status().empty()))
          [notes addObject:[NSString stringWithFormat:@"%@ · %@ · %@",stringOf(t->name),stringOf(d->displayName),
            proc?stringOf(proc->status()):@"Unavailable device"]];
        for(auto& lane:d->chains) for(auto& child:lane->devices) self(self,child.get());
      };
      visit(visit,root->model);
    }
    for(auto& clip:t->clips) if(auto* audio=clip->audio.load();audio && !audio->error.empty())
      [notes addObject:[NSString stringWithFormat:@"Check media on %@ · %@",stringOf(t->name),stringOf(clip->clip->t.name)]];
  }
  return notes;
}
bool permitted(State& s,NSDictionary* a) {
  if(a[@"approved"]) return [a[@"approved"] boolValue];
  return !s.productionScope.empty() && [a[@"token"] isEqual:stringOf(s.productionScope)];
}
double duration(State& s) {
  double end=0;
  for(auto& t:s.song()->tracks) {
    for(auto& clip:t->clips) end=std::max(end,clip->clip->t.end);
    if(!t->model->frozen) for(auto& clip:t->model->midiClips) if(!clip.t.disabled) end=std::max(end,clip.t.end);
  }
  return s.song()->tempo->seconds(end);
}
NSDictionary* describe(State& s,NSString* question=nil) {
  if(!s.song()) return stamp(s,@{@"needsSource":@YES,@"message":@"Choose a local project, recording or aligned stems. Ask before using the Night Ferry demo."});
  NSMutableArray* tracks=[NSMutableArray array];
  auto kinds=@[@"audio",@"midi",@"group",@"return",@"master"];
  for(int i=0;auto* t=s.track(i);++i) {
    auto& m=t->mixer;
    NSMutableArray* devices=[NSMutableArray array];
    for(auto& d:t->devices) [devices addObject:stringOf(d->displayName)];
    auto sends=[NSMutableArray array];
    for(auto& p:m.sends) [sends addObject:p?@(ampToDb(p->value)):NSNull.null];
    auto& duck=t->duck;
    double seconds=0;
    for(auto& c:s.song()->tracks[i]->clips) seconds+=(c->s1-c->s0)/s.engine.sampleRate();
    [tracks addObject:@{@"groupId":@(t->groupId),@"sendsDb":sends,@"audioSeconds":@(seconds),
      @"duck":duck.source<0?NSNull.null:@{@"sourceId":@(duck.source),@"depth":@(duck.depth),@"threshold":@(duck.threshold),
        @"attack":@(duck.attack),@"release":@(duck.release)},
      @"id":@(t->id),@"name":stringOf(t->name),@"type":kinds[int(t->type)],@"devices":devices,
      @"locked":@(!m.volume || !m.pan || !m.volume->automation.empty() || !m.pan->automation.empty()),
      @"level":@(m.volume?ampToDb(m.volume->value):0),@"pan":@(m.pan?m.pan->value*100:0),
      @"mute":@(m.speaker && m.speaker->value<=.5),@"solo":@(m.solo && m.solo->value>.5)}];
  }
  auto* chosen=s.track(s.selTrack);
  NSMutableDictionary* fields=[@{@"project":stringOf(s.title()),@"format":s.set->nativeProject?@"easypants":@"als",
    @"tempo":@(s.set->tempo),@"rate":@(s.engine.sampleRate()),@"durationSeconds":@(duration(s)),
    @"beat":@(s.engine.beat()),@"loop":@(s.engine.loopOn()),@"outputConnected":@(s.engine.io().running()),@"demo":@(s.demo),@"trackCount":@(tracks.count),@"tracks":tracks,
    @"selected":chosen?@(chosen->id):NSNull.null,@"issues":unavailable(s),
    @"loading":@(s.song()->clipsReady()<s.song()->clipsTotal()),@"playing":@(s.engine.playing())} mutableCopy];
  if(auto& p=s.session.proposal) {
    fields[@"proposal"]=@{@"id":stringOf(p->id),@"trackId":@(s.track(p->index)->id),@"preview":@(s.session.reviewing()),
      @"level":@(p->level),@"pan":@(p->pan),@"oldLevel":@(p->oldLevel),@"oldPan":@(p->oldPan),@"title":stringOf(p->title)};
  }
  if(question) fields[@"message"]=question;
  return stamp(s,fields);
}
NSDictionary* device(State& s,int i,NSDictionary* a) {
  auto t=s.track(i);
  int slot=[a[@"slot"] intValue];
  if(!t || slot<0 || slot>=int(t->devices.size()) || slot>=int(s.song()->tracks[i]->chain.size()) || t->frozen)
    return error(@"Choose a loaded, unfrozen device slot from easypants_session.");
  auto& model=*t->devices[slot];
  auto& proc=s.song()->tracks[i]->chain[slot];
  if(!proc || !proc->loaded() || proc->model!=&model) return error(@"This device is unavailable.");
  auto* pp=dynamic_cast<PluginProcessor*>(proc.get());
  auto* plugin=pp?&pp->plugin():nullptr;
  int count=plugin?plugin->numParams():int(model.params.size());
  auto label=[&](int j) {return stringOf(plugin?plugin->paramName(j):model.params[j]->name);};
  auto info=[&](int j) {
    if(plugin) return plugin->control(j);
    auto& p=*model.params[j];
    PluginInstance::Control c;
    c.minimum=p.min;c.maximum=p.max;c.hasRange=p.max>p.min;
    c.readOnly=!c.hasRange || !p.automation.empty();
    if(p.kind!=ParamKind::Float) c.steps=int(std::clamp(p.max-p.min,0.,double(INT_MAX)));
    return c;
  };
  auto writable=[&](int j) {
    auto c=info(j);
    if(c.readOnly || c.hidden) return false;
    if(!plugin) return true;
    auto path="Plugin/"+std::to_string(plugin->paramId(j));
    return plugin->paramIsPatchData(j) && std::none_of(model.params.begin(),model.params.end(),
      [&](auto& p){return p && p->path==path && !p->automation.empty();});
  };
  bool single=a[@"value"] || a[@"realValue"] || a[@"index"] || a[@"name"];
  if(single && a[@"changes"]) return error(@"Supply a single change or a batch.");
  NSArray* changes=single?@[a]:a[@"changes"];
  std::vector<std::pair<int,double>> edits;
  Session::Values native;
  std::set<int> seen;
  if(changes) {
    if(!permitted(s,a) || s.session.busy() || s.session.proposal)
      return error(@"Use the current production token or approval and finish any open review first.");
    for(NSDictionary* change in changes) {
      int j=[change[@"index"] intValue];
      if(!change[@"index"] || j<0 || j>=count || ![label(j) isEqual:change[@"name"]] ||
          !writable(j) || !seen.insert(j).second || (change[@"value"]!=nil)==(change[@"realValue"]!=nil))
        return error(@"Use each editable index and exact name once with either value or realValue.");
      auto c=info(j);
      double v=[change[@"value"] doubleValue];
      if(change[@"realValue"]) {
        double raw=[change[@"realValue"] doubleValue];
        if(!c.hasRange || raw<c.minimum || raw>c.maximum) return error(@"Use the reported range or normalized value.");
        v=(raw-c.minimum)/(c.maximum-c.minimum);
      }
      edits.emplace_back(j,v);
      if(!plugin) {
        auto* p=model.params[j].get();
        double raw=p->min+v*(p->max-p->min);
        native.push_back({p,p->kind==ParamKind::Float?raw:std::round(raw)});
      }
    }
    if(plugin) {
      for(auto [j,v]:edits) if(!s.session.adjustPlugin(i,model,j,float(v))) {
        if(s.session.owns("plugin")) s.session.finish("plugin",false);
        return error(@"The device refused the change.");
      }
      if(s.session.owns("plugin")) s.session.finish("plugin",true);
    } else if(!s.session.apply(i,native)) return error(@"Control unavailable.");
    s.session.select(i);
    s.selDevice=&model;
    s.revealControl=edits.front().first;
    s.show(Panel::Devices);
  }
  NSMutableArray* controls=[NSMutableArray array];
  auto append=[&](int j) {
    auto c=info(j);
    auto* p=plugin?nullptr:model.params[j].get();
    double v=plugin?plugin->paramValue(j):c.hasRange?(p->value-p->min)/(p->max-p->min):0;
    double raw=p?p->value:c.current.value_or(c.minimum+v*(c.maximum-c.minimum));
    NSString* display=plugin?stringOf(plugin->paramDisplay(j)):@"";
    if(!plugin && model.className=="EasyPantsOrbit" && !j) display=@(patchName(Voice(int(raw))));
    if(!display.length) display=[NSString stringWithFormat:@"%.7g%@%@",raw,c.unit.empty()?@"":@" ",stringOf(c.unit)];
    NSMutableDictionary* item=[@{@"index":@(j),@"name":label(j),@"value":@(std::isfinite(v)?v:0),@"display":display,
        @"unit":stringOf(c.unit),@"steps":@(c.steps),@"editable":@(writable(j))} mutableCopy];
    if(c.hasRange && std::isfinite(raw)) {
      item[@"minimum"]=@(c.minimum);item[@"maximum"]=@(c.maximum);item[@"realValue"]=@(raw);
    }
    [controls addObject:item];
  };
  int next=-1;
  if(changes) {for(auto [j,v]:edits) append(j);}
  else for(int j=[a[@"offset"] intValue];j<count;++j) {
    if(a[@"search"] && ![label(j) localizedCaseInsensitiveContainsString:a[@"search"]]) continue;
    if(controls.count>=32) {next=j;break;}
    append(j);
  }
  return stamp(s,@{@"enabled":@(!model.on || model.on->value>.5),@"isolated":@(plugin && plugin->outOfProcess()),
    @"device":stringOf(model.displayName),@"count":@(count),@"controls":controls,@"nextOffset":next<0?NSNull.null:@(next),
    @"warning":plugin?stringOf(plugin->recallWarning()):@""});
}
NSDictionary* routing(State& s,int i,NSDictionary* a,bool automation) {
  auto& session=s.session;
  NSString* action=a[@"action"];
  bool group=[action isEqual:@"group"];
  if(!s.set->nativeProject && !automation && ![action isEqual:@"send"])
    return error(@"Use a native project for new buses and routing. Existing Live sends can be adjusted.");
  if(group || [action isEqual:@"return"]) {
    if(!a[@"name"]) return error(@"Name the new bus.");
    auto bus=makeTrack(*s.set,group?TrackType::Group:TrackType::Return,[a[@"name"] UTF8String]);
    if(group) {
      if(auto why=session.addTracks({bus});!why.empty()) return error(stringOf(why));
    } else {
      auto returns=s.set->returns;
      returns.push_back(bus);
      auto pre=s.set->sendsPre;
      pre.push_back([a[@"pre"] boolValue]);
      std::vector<std::vector<ParamPtr>> lanes;
      for(auto& track:s.set->tracks) {
        auto& sends=lanes.emplace_back(track->mixer.sends);
        auto p=std::make_shared<Param>();
        p->path="Mixer/Send";p->name=bus->name;p->value=p->min=.0003162;p->max=1;p->reset();
        sends.push_back(p);
      }
      session.graphEdit([&s,returns=std::move(returns),pre=std::move(pre),lanes=std::move(lanes)]() mutable {
        s.set->returns.swap(returns);s.set->sendsPre.swap(pre);
        for(size_t j=0;j<lanes.size();++j) s.set->tracks[j]->mixer.sends.swap(lanes[j]);
        s.selTrack=0;
      });
    }
    return stamp(s,@{@"trackId":@(bus->id)});
  }
  auto t=s.track(i);
  if(!t) return error(@"Select a track.");
  int dest=findTrack(s,a[@"destinationId"]);
  auto to=s.track(dest);
  auto& mixer=t->mixer;
  auto send=[&]() -> ParamPtr {
    int slot=dest-s.song()->firstReturn;
    if(i>=s.song()->firstReturn || !to || to->type!=TrackType::Return ||
       slot<0 || slot>=int(mixer.sends.size())) return {};
    return mixer.sends[slot];
  };
  if(automation) {
    bool pan=[a[@"control"] isEqual:@"pan"],isSend=[a[@"control"] isEqual:@"send"];
    auto param=isSend?send():pan?mixer.pan:mixer.volume;
    if(!param || (!s.set->nativeProject && param->automationId<0)) return error(@"No writable automation target.");
    if(!param->automation.empty() && ![a[@"approved"] boolValue])
      return error(@"Replacing existing automation requires explicit approval.");
    NSArray* points=a[@"points"];
    if(points.count%2 || points.count<2) return error(@"Supply beat/value pairs.");
    std::vector<AutoPoint> lane;
    for(NSUInteger j=0;j<points.count;j+=2) {
      double at=[points[j] doubleValue],value=[points[j+1] doubleValue];
      if(at<0 || (!lane.empty() && at<=lane.back().time) || (pan?std::abs(value)>100:value< -70 || value>(isSend?0:6)))
        return error(@"Check automation order, units and range.");
      lane.push_back({at,pan?value/100:dbToAmp(value)});
    }
    session.graphEdit([param,lane=std::move(lane)]() mutable {
      param->automation.swap(lane);param->automationChanged=true;param->reset();
    });
  } else if([action isEqual:@"send"]) {
    auto p=send();
    if(!p || !a[@"level"] || !session.apply(i,{{p.get(),dbToAmp([a[@"level"] doubleValue])}}))
      return error(@"Select a source and unlocked return send with a level in dB.");
  } else if([action isEqual:@"route"]) {
    if(i>=s.song()->firstReturn || !to || (to->type!=TrackType::Group && to->type!=TrackType::Master))
      return error(@"Route a track or group to a group or master.");
    for(int j=dest;j>=0;j=s.song()->tracks[j]->parent) if(i==j) return error(@"Routing cycle.");
    int groupId=to->type==TrackType::Master?-1:to->id;
    session.graphEdit([t,groupId]() mutable {
      std::swap(t->groupId,groupId);t->output=t->groupId<0?"AudioOut/Master":"AudioOut/Group";
    });
  } else {
    Duck settings;
    if([action isEqual:@"sidechain"]) {
      auto source=s.track(findTrack(s,a[@"sourceId"]));
      auto leaf=[](Track* track){return track && (track->type==TrackType::Audio || track->type==TrackType::Midi);};
      if(!leaf(t) || !leaf(source) || source==t || source->duck.source>=0 ||
          std::any_of(s.set->tracks.begin(),s.set->tracks.end(),[&](auto& p){return p->duck.source==t->id;}))
        return error(@"Use two distinct audio or MIDI tracks without recursive key routes.");
      settings.source=source->id;
      if(a[@"threshold"]) settings.threshold=[a[@"threshold"] doubleValue];
      if(a[@"depth"]) settings.depth=[a[@"depth"] doubleValue];
      if(a[@"attack"]) settings.attack=[a[@"attack"] doubleValue];
      if(a[@"release"]) settings.release=[a[@"release"] doubleValue];
    }
    session.graphEdit([t,settings]() mutable {std::swap(t->duck,settings);});
  }
  return stamp(s,@{@"applied":@YES});
}
struct FromAssistant {
  State& s;
  explicit FromAssistant(State& state):s(state){s.assistantCall=true;}
  ~FromAssistant(){s.assistantCall=false;}
};
} // namespace

NSDictionary* assistantRequest(State& s,EPCommands* bridge,NSDictionary* message) {
  bool bringForward=[message[@"type"] isEqual:@"reveal"];
  NSString* name=bringForward?@"easypants_show":message[@"name"];
  NSDictionary* a=bringForward?@{}:message[@"arguments"];
  if(NSString* problem=connect::validate(name,a)) return error(problem);
  if(!bringForward && !connect::enabled()) return error(@"Enable local access in Window → Connect Assistants.");
  if(!s.pendingOpen.empty() && ([name isEqual:@"easypants_session"] || [name isEqual:@"easypants_mix"]))
    return @{@"waitingForProject":@YES,@"error":@"The project is still opening. Please try again."};
  if(s.assistantCall || s.closeSession || !s.pendingOpen.empty() || s.deferredMove || !s.edits.empty() || !s.busy.empty())
    return error(@"The project is busy. Inspect the session again once loading or editing is complete.");
  FromAssistant guard(s);
  auto op=[name substringFromIndex:@"easypants_".length];
  if([op isEqual:@"show"]) {
    bool classic=[a[@"window"] isEqual:@"classic"];
    if(s.headless) { s.revealClassic=classic; s.reveal=true; }
    else if(classic) s.openClassic=true;
    else s.openConstellation=true;
    return stamp(s,@{@"opening":classic?@"Classic":@"Studio"});
  }
  if([op isEqual:@"session"]) return describe(s);
  if([op isEqual:@"close"]) {
    if(s.song() && !matches(s,a)) return error(@"Supply the current session and revision to close.");
    if(!s.headless || s.dirty || s.session.busy() || s.session.proposal || s.engine.playing())
      return error(@"Only a clean headless session can close. Resolve any proposal and save first.");
    s.closeSession=true;
    return stamp(s,@{@"closing":@YES});
  }
  const bool mix=[op isEqual:@"mix"];
  if((!mix || a[@"session"] || a[@"revision"]) && !matches(s,a))
    return error(@"Session or revision changed. Inspect easypants_session before editing.");
  if(mix) {
    if([a[@"privateSession"] boolValue] && !s.wisdom.isPrivate())
      return error(@"The current session uses Wisdom. Switch on Private session in Wisdom before continuing. No music was opened or changed.");
    bool demo=[a[@"demo"] boolValue];
    if(int(demo)+int(a[@"source"]!=nil)+int(a[@"stems"]!=nil)>1) return error(@"Choose just one project, audio source, demo or group of stems.");
    std::vector<std::string> paths;
    NSArray* sources=a[@"source"]?@[a[@"source"]]:a[@"stems"];
    std::set<std::string> seen;
    for(NSString* entry in sources) {
      auto path=absolute(entry);
      if(!path || !seen.insert(path.UTF8String).second) return error(@"Choose distinct absolute paths to local music files.");
      paths.emplace_back(path.UTF8String);
    }
    bool same=(demo && s.demo) || (paths.size()==1 && (paths.front()==s.setPath || paths.front()==s.assistantSource));
    if((demo || !paths.empty()) && !same) {
      if(s.set && (!matches(s,a) || ![a[@"switchProject"] boolValue]))
        return describe(s,@"There is already an open project. Confirm the switch with the artist, then send switchProject, session and revision.");
      auto why=openForAssistant(s,paths,demo);
      if(!why.empty()) return error(stringOf(why));
    }
  }
  if(!s.song()) return describe(s);
  auto& session=s.session;
  int index=findTrack(s,a[@"trackId"]);
  if(a[@"trackId"] && index<0) return error(@"Unknown or ambiguous track. Check easypants_session for a unique ID.");
  if(mix && a[@"scope"]) {
    if([a[@"scope"] isEqual:@"end"]) {
      if(!matches(s,a)) return error(@"Identify the current session to end scope.");
      s.productionScope.clear();return describe(s);
    }
    if(!a[@"source"] && !a[@"stems"] && !a[@"demo"] && !matches(s,a))
      return error(@"Confirm the open project with session and revision before starting production.");
    s.productionScope=NSUUID.UUID.UUIDString.UTF8String;
    NSMutableDictionary* answer=[describe(s) mutableCopy];answer[@"token"]=stringOf(s.productionScope);return answer;
  }
  if([@[@"review",@"history",@"save_copy",@"render",@"mixer",@"add_effect",@"effect",@"transport",@"routing",@"automation",@"snapshot",@"scan"] containsObject:op]
      && !permitted(s,a)) return error(@"Use the active mix/master token or obtain approval first.");
  struct ResumePlayback {
    Engine* engine;
    ~ResumePlayback() {if(engine) engine->play();}
  } resume{nullptr};
  if(s.engine.playing() && ([@[@"mixer",@"snapshot",@"routing",@"automation",@"effect",@"add_effect",@"history",@"review"] containsObject:op] ||
      ([op isEqual:@"device"] && (a[@"changes"] || a[@"index"])))) {
    s.engine.stop();resume.engine=&s.engine;
  }
  if([@[@"mixer",@"snapshot",@"routing",@"automation",@"effect"] containsObject:op] &&
      (session.busy() || session.proposal || s.engine.playing())) return error(@"Stop playback and finish the current review first.");
  if([op isEqual:@"routing"] || [op isEqual:@"automation"]) return routing(s,index,a,[op isEqual:@"automation"]);
  if([op isEqual:@"snapshot"]) {
    auto why=session.snapshot([a[@"name"] UTF8String],[a[@"action"] isEqual:@"restore"]);
    if(!why.empty()) return error(stringOf(why));
    return stamp(s,@{@"snapshot":a[@"name"]});
  }
  if([op isEqual:@"effect"]) {
    auto t=s.track(index);
    size_t slot=[a[@"slot"] unsignedIntegerValue];
    if(!t || t->frozen || slot>=t->devices.size() || ![a[@"name"] isEqual:stringOf(t->devices[slot]->displayName)])
      return error(@"Match the exact device slot and label on an unfrozen track.");
    if([a[@"action"] isEqual:@"remove"]) {
      if(![a[@"approved"] boolValue]) return error(@"Removing a device requires specific approval.");
      auto devices=t->devices;devices.erase(devices.begin()+slot);
      if(auto why=session.chain(index,std::move(devices));!why.empty()) return error(stringOf(why));
    } else {
      auto on=t->devices[slot]->on;
      if(!on || !session.apply(index,{{on.get(),[a[@"action"] isEqual:@"enable"]?1.:0.}}))
        return error(@"Device bypass is unavailable or automated.");
    }
    return stamp(s,@{@"action":a[@"action"]});
  }
  if([op isEqual:@"scan"] || [op isEqual:@"effects"]) {
    auto& host=PluginHost::get();
    if(!host.scanned()) host.scan();
    if([op isEqual:@"scan"]) {
      if(host.scanning()) return error(@"Scan already running. Check easypants_effects for progress.");
      if([a[@"all"] boolValue]) {
        if(a[@"name"] || a[@"format"]) return error(@"Choose all or one bundle.");
        if(!connect::scanConsent() && ![a[@"approved"] boolValue]) return error(@"Ask once before scanning all installed plug-ins.");
        host.scanPending();
      } else {
        std::set<std::string> picked;
        for(auto& p:host.pending()) if([a[@"name"] isEqual:stringOf(fs::path(p.path).stem().string())] &&
            [a[@"format"] isEqual:stringOf(p.format)]) picked.insert(p.path);
        if(picked.size()!=1) return error(@"Choose one unambiguous pending bundle.");
        host.scan({},picked);
      }
    }
    auto found=[NSMutableArray array];
    auto compact=[](NSString* text) {
      auto words=[text.lowercaseString componentsSeparatedByCharactersInSet:NSCharacterSet.alphanumericCharacterSet.invertedSet];
      return [[[words componentsJoinedByString:@""] stringByReplacingOccurrencesOfString:@"highpass" withString:@"hipass"]
        stringByReplacingOccurrencesOfString:@"lowcut" withString:@"hipass"];
    };
    auto search=compact(a[@"search"]);
    auto matchesSearch=[&](const std::string& text){
      return !search.length || [compact(stringOf(text)) containsString:search];
    };
    for(auto& p:host.list()) {
      auto alias=p.name=="AUDynamicsProcessor"?" compressor gate":p.name=="AUPeakLimiter"?" limiter":"";
      if(!matchesSearch(p.name+" "+p.vendor+" "+p.category+alias)) continue;
      [found addObject:@{@"name":stringOf(p.name),@"format":stringOf(p.format),@"vendor":stringOf(p.vendor),
        @"key":stringOf(p.key()),@"version":stringOf(p.version),@"category":stringOf(p.category),
        @"status":p.arm64?@"registered":p.format=="AU"?@"Intel AU · isolated host":@"Intel only · unavailable"}];
    }
    size_t failed=0;
    for(auto& p:host.pending()) {
      failed+=p.failed;
      auto name=fs::path(p.path).stem().string();
      if(matchesSearch(name)) [found addObject:@{@"name":stringOf(name),@"format":stringOf(p.format),
        @"category":@"bundle",@"status":p.failed?@"scan failed":@"needs scan"}];
    }
    NSUInteger offset=std::min(found.count,[a[@"offset"] unsignedIntegerValue]);
    return stamp(s,@{@"count":@(found.count),@"scanning":@(host.scanning()),@"scanConsent":@(connect::scanConsent()),
      @"pending":@(host.pending().size()-failed),@"failed":@(failed),@"scanError":stringOf(host.scanError()),
      @"plugins":[found subarrayWithRange:NSMakeRange(offset,std::min<NSUInteger>(40,found.count-offset))]});
  }
  if([op isEqual:@"wisdom"]) {
    NSString* action=a[@"action"];
    if(![action isEqual:@"recall"] && (![a[@"approved"] boolValue] || !a[@"event"]))
      return error(@"Only record the artist’s explicit feedback, with approval and a stable event ID.");
    if([a[@"scope"] isEqual:@"track"] && index<0) return error(@"Choose a track ID for track-specific feedback.");
    if([action isEqual:@"correct"] && !a[@"lesson"]) return error(@"Choose the lesson to correct.");
    NSMutableDictionary* cmd=[a mutableCopy];
    [cmd removeObjectsForKeys:@[@"session",@"revision",@"action",@"trackId",@"approved",@"token"]];
    cmd[@"op"]=action;
    auto answer=s.wisdom.request(s.context(index>=0?index:s.selTrack),cmd);
    if(answer[@"error"]) return answer;
    if([answer[@"ok"] boolValue] && ![answer[@"duplicate"] boolValue]) ++s.wisdomEpoch;
    return stamp(s,@{@"wisdom":answer});
  }
  if([op isEqual:@"add_effect"]) {
    if(index<0 || s.track(index)->frozen)
      return error(@"Choose an unfrozen track.");
    if(s.engine.playing() || session.busy() || session.proposal)
      return error(@"Pause playback and finish the current edit or review first.");
    auto& host=PluginHost::get();if(!host.scanned()) host.scan();
    auto effects=host.list();
    const PluginInfo* match=nullptr;
    for(auto& p:effects) {
      if(a[@"key"] && ![stringOf(p.key()) isEqual:a[@"key"]]) continue;
      if(p.name!=[a[@"name"] UTF8String] || (a[@"format"] && p.format!=[a[@"format"] UTF8String])) continue;
      if(match) return error(@"Several effects match. Specify the format or choose one in Classic.");
      match=&p;
    }
    if(!match) return error(@"Effect unavailable. Check its exact name and scan trusted bundles in Plugin Manager.");
    if(match->auSubType==kAudioUnitSubType_NetSend && ![a[@"approved"] boolValue]) return error(@"Network audio requires separate approval.");
    if(!match->arm64 && match->format!="AU") return error(@"Intel-only bundle. Check for an Audio Unit from the same maker. A new instance requires consent.");
    if(match->category!="instrument" && match->category!="effect") return error(@"Unsupported plug-in category.");
    if(!s.set->nativeProject && match->format=="CLAP") return error(@"Live Sets cannot store CLAP devices.");
    auto chain=s.track(index)->devices;
    int slot=int(chain.size());
    auto device=deviceForPlugin(*match);
    auto exact=PluginHost::get().findExact(device->plugin);
    if(!exact || exact->path!=match->path || exact->name!=match->name)
      return error(@"The effect changed or was skipped. Refresh Plugin Manager.");
    if(device->isInstrument) slot=0;
    chain.insert(chain.begin()+slot,device);
    if(auto why=session.chain(index,std::move(chain));!why.empty()) return error(stringOf(why));
    auto& processors=s.song()->tracks[index]->chain;
    if(slot>=int(processors.size()) || !processors[slot]->loaded()) {
      auto reason=slot<int(processors.size())?processors[slot]->status():"No processor";
      bool restored=session.undo();
      return stamp(s,@{@"error":restored?stringOf("Insertion undone. "+reason):@"Check the failed insertion in Classic."});
    }
    return stamp(s,@{@"device":a[@"name"],@"slot":@(slot),@"format":stringOf(match->format)});
  }
  if([op isEqual:@"device"]) return device(s,index,a);
  bool measure=[op isEqual:@"analyze"];
  if([op isEqual:@"save_copy"] || [op isEqual:@"render"] || measure) {
    NSString* path=absolute(a[@"path"]);
    if(!path && !measure) return error(@"Choose an absolute path outside application and project packages.");
    if([op isEqual:@"save_copy"]) {
      auto reason=saveForAssistant(s,path.UTF8String);
      if(!reason.empty()) return error(stringOf(reason));
      return stamp(s,@{@"saved":path.lastPathComponent,@"path":path});
    }
    if(measure && a[@"file"]) {
      NSString* file=absolute(a[@"file"]);
      std::error_code ec;
      if(!file || !fs::is_regular_file(fs::symlink_status(file.UTF8String,ec)) ||
         a[@"proposal"] || a[@"reference"] || a[@"trackId"] || a[@"otherTrackId"])
        return error(@"Choose one local audio file without project tracks or proposal.");
      return stamp(s,measureFile(file.UTF8String,[a[@"startSeconds"] doubleValue],
        a[@"endSeconds"]?[a[@"endSeconds"] doubleValue]:-1,std::max(1,[a[@"timelineBins"] intValue])));
    }
    if(!measure && ![path.pathExtension.lowercaseString isEqual:@"wav"]) return error(@"Choose an unused .wav filename.");
    if(session.busy()) return error(@"End the active audition or edit before rendering.");
    if(s.song()->clipsReady()<s.song()->clipsTotal()) return error(@"Audio is still loading. Try again when ready.");
    auto blocked=unavailable(s,true);
    if(blocked.count) return stamp(s,@{@"error":@"Resolve active unavailable processing or media before rendering.",@"issues":blocked});

    struct Original {
      Session& session;std::string proposal;
      ~Original() {if(!proposal.empty()) session.review(proposal,"original");}
    } original{session,{}};
    if(NSString* proposal=a[@"proposal"]) {
      if(!session.review(proposal.UTF8String,"preview")) return error(@"Proposal expired. Inspect the session.");
      original.proposal=proposal.UTF8String;
    }
    double from=[a[@"startSeconds"] doubleValue],to=a[@"endSeconds"]?[a[@"endSeconds"] doubleValue]:duration(s);
    bool loop=[a[@"loop"] boolValue];
    if(loop && (a[@"startSeconds"] || a[@"endSeconds"])) return error(@"Choose loop or explicit range.");
    if(!loop && (to<=from || to>duration(s)+1.e-6)) return error(@"Choose a section within the arrangement.");
    if(measure) {
      int other=findTrack(s,a[@"otherTrackId"]);
      if(a[@"otherTrackId"] && (other<0 || index<0 || other==index)) return error(@"Choose two distinct track IDs.");
      NSString* ref=absolute(a[@"reference"]);
      if(a[@"reference"] && (!ref || !fs::is_regular_file(fs::symlink_status(ref.UTF8String)))) return error(@"Choose a local reference file.");
      return stamp(s,analyze(s,from,to,index,other,std::max(1,[a[@"timelineBins"] intValue]),ref?ref.UTF8String:""));
    }
    if(a[@"tailSeconds"] && (loop || a[@"endSeconds"])) return error(@"Use tailSeconds only with a full ending.");
    if(!loop && !a[@"endSeconds"]) {
      double tail=a[@"tailSeconds"]?[a[@"tailSeconds"] doubleValue]:s.song()->tailSeconds();
      if(!std::isfinite(tail)) return error(@"Supply an explicit tailSeconds for this plug-in.");
      to+=std::max(0.,tail);
    }
    if(!exportCurrent(s,path.UTF8String,loop,true,from,loop?0:to,dbToAmp([a[@"gainDb"] doubleValue]))) return error(stringOf(s.notification));
    if(!original.proposal.empty()) {session.review(original.proposal,"original");original.proposal.clear();}
    return stamp(s,@{@"rendered":path.lastPathComponent,@"path":path,@"frames":@(s.engine.lastRender().endSample-s.engine.lastRender().startSample),@"rate":@(s.engine.sampleRate()),@"auditioned":a[@"proposal"]?:NSNull.null});
  }
  NSMutableDictionary* command=[@{@"v":@1,@"id":NSUUID.UUID.UUIDString,@"type":op,
    @"session":stringOf(session.id()),@"baseRevision":@(session.revision())} mutableCopy];
  if(mix) {
    if(session.proposal || session.busy()) return describe(s,@"Finish the active edit or review the existing proposal first.");
    if(index<0 && s.song()->firstReturn==1) index=0;
    if(index<0) return describe(s,@"Which track should I start with? Confirm the intended track ID before proposing a change.");
    if(s.engine.playing()) return describe(s,@"Pause playback before measuring this track.");
    if(s.headless) {
      for(int tick=0;tick<100 && s.song()->clipsReady()<s.song()->clipsTotal();++tick)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if(s.song()->clipsReady()<s.song()->clipsTotal()) return describe(s,@"Audio is still loading. Retry with the active session and track ID.");
    if(unavailable(s,true).count) return describe(s,@"Check the unavailable devices or media before measuring a mix.");
    command[@"type"]=@"balance";
    command[@"trackId"]=@(s.track(index)->id);
    if(a[@"question"]) command[@"question"]=a[@"question"];
  } else if([op isEqual:@"transport"]) {
    if([a[@"action"] isEqual:@"play"]) {
      if(s.song()->clipsReady()!=s.song()->clipsTotal() || unavailable(s,true).count) return error(@"Wait for loading and resolve unavailable processing.");
      if(!s.engine.io().running()) {
        std::string why;
        if(!s.engine.openDevice("",0,0,why)) return error(stringOf(why));
      }
    }
    command[@"type"]=a[@"action"];
    if(a[@"beat"]) command[@"a"]=command[@"beat"]=a[@"beat"];
    if(a[@"endBeat"]) command[@"b"]=a[@"endBeat"];
    if(a[@"on"]) command[@"on"]=a[@"on"];
  } else if([op isEqual:@"mixer"]) {
    command[@"type"]=@"mix";command[@"trackId"]=a[@"trackId"];
    auto values=[NSMutableDictionary dictionary];
    for(NSString* k in @[@"level",@"pan",@"mute",@"solo"]) if(a[k]) values[k]=a[k];
    command[@"values"]=values;
  } else if([op isEqual:@"propose"]) {
    command[@"trackId"]=a[@"trackId"];
    command[@"values"]=@{@"level":a[@"level"],@"pan":a[@"pan"]};
  } else if([op isEqual:@"review"]) {
    command[@"proposal"]=a[@"proposal"];
    command[@"action"]=a[@"decision"];
  } else if([op isEqual:@"history"]) {
    if(session.proposal) return error(@"Resolve the current proposal before moving through edit history.");
    command[@"type"]=a[@"action"];
  } else return error(@"Unsupported assistant action.");
  auto result=[bridge send:command];
  if(!result[@"error"]) {
    s.agentEvent="Assistant · "+std::string([command[@"type"] UTF8String])+" · revision "+std::to_string(session.revision());
    s.message(s.agentEvent);
  }
  return stamp(s,result);
}
} // namespace tgp::ui
