#include "ui/mix_effects.h"
// The local assistant protocol shares the artist's Session. No file pickers,
// arbitrary bridge forwarding, application scripting or audio upload.
#include "ui/assistants.h"
#include "ui/bridge.h"
#include "ui/constellation.h"
#include "connect/tools.h"
#include "connect/endpoint.h"
#include "devices/orbit.h"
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
NSArray* unavailable(State& s) {
  NSMutableArray* notes=[NSMutableArray array];
  for(auto& t:s.song()->tracks) {
    for(auto& p:t->chain) if(!p->loaded() && notes.count<24)
      [notes addObject:[NSString stringWithFormat:@"Unavailable device · %@",stringOf(p->model->displayName)]];
    for(auto& clip:t->clips) if(auto* a=clip->audio.load();a && !a->error.empty()) {
      if(notes.count<24) [notes addObject:[NSString stringWithFormat:@"Check media on %@",stringOf(t->name)]];
      break;
    }
  }
  return notes;
}
NSDictionary* describe(State& s,NSString* question=nil) {
  if(!s.song()) return stamp(s,@{@"needsSource":@YES,@"message":@"Choose a local project, recording or aligned stems. Ask before using the Night Ferry demo."});
  NSMutableArray* tracks=[NSMutableArray array];
  auto kinds=@[@"audio",@"midi",@"group",@"return",@"master"];
  for(int i=0;auto* t=s.track(i);++i) {
    auto& m=t->mixer;
    NSMutableArray* devices=[NSMutableArray array];
    for(auto& d:t->devices) [devices addObject:stringOf(d->displayName)];
    [tracks addObject:@{@"id":@(t->id),@"name":stringOf(t->name),@"type":kinds[int(t->type)],@"devices":devices,
      @"locked":@(!m.volume || !m.pan || !m.volume->automation.empty() || !m.pan->automation.empty()),
      @"level":@(m.volume?ampToDb(m.volume->value):0),@"pan":@(m.pan?m.pan->value*100:0),
      @"mute":@(m.speaker && m.speaker->value<=.5),@"solo":@(m.solo && m.solo->value>.5)}];
  }
  auto* chosen=s.track(s.selTrack);
  NSMutableDictionary* fields=[@{@"project":stringOf(s.title()),@"format":s.set->nativeProject?@"easypants":@"als",
    @"tempo":@(s.set->tempo),@"demo":@(s.demo),@"trackCount":@(tracks.count),@"tracks":tracks,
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
  if(!plugin && model.className!="EasyPantsOrbit") return error(@"This device can only be edited in Classic.");
  int count=plugin?plugin->numParams():int(model.params.size());
  auto label=[&](int index) {return stringOf(plugin?plugin->paramName(index):model.params[index]->name);};
  auto writable=[&](int index) {
    if(!plugin) return model.params[index]->automation.empty();
    const auto slot="Plugin/"+std::to_string(plugin->paramId(index));
    auto control=plugin->control(index);
    return !control.readOnly && !control.hidden && plugin->paramIsPatchData(index) &&
      std::none_of(model.params.begin(),model.params.end(),[&](auto& p){return p && p->path==slot && !p->automation.empty();});
  };
  int offset=[a[@"offset"] intValue];
  if(a[@"value"] || a[@"index"] || a[@"name"]) {
    if(![a[@"approved"] boolValue] || !a[@"index"] || !a[@"value"] || !a[@"name"])
      return error(@"Adjustment requires an index, exact name, value and artist approval.");
    int index=[a[@"index"] intValue];
    if(index<0 || index>=count || ![label(index) isEqual:a[@"name"]] || !writable(index))
      return error(@"Control changed, automated or read-only. Inspect the device again.");
    if(s.session.busy() || s.session.proposal) return error(@"Finish reviewing or editing before adjusting a device.");
    double value=[a[@"value"] doubleValue];
    if(plugin) {
      if(!s.session.adjustPlugin(i,model,index,value)) return error(@"Control unavailable.");
      if(s.session.owns("plugin")) s.session.finish("plugin",true);
    } else {
      auto& p=model.params[index];
      double raw=p->min+(p->max-p->min)*value;
      if(p->kind!=ParamKind::Float) raw=std::round(raw);
      if(!s.session.apply(i,{{p.get(),raw}})) return error(@"Control unavailable.");
    }
    s.session.select(i);
    s.selDevice=&model;
    s.revealControl=index;
    s.show(Panel::Devices);
    offset=index;
  }
  NSMutableArray* controls=[NSMutableArray array];
  for(int j=offset;j<std::min(count,offset+32);++j) {
    auto* p=plugin?nullptr:model.params[j].get();
    double v=plugin?plugin->paramValue(j):(p->value-p->min)/(p->max-p->min);
    auto text=plugin?stringOf(plugin->paramDisplay(j)):j==0?@(patchName(Voice(int(p->value)))):
        [NSString stringWithFormat:@"%.0f%%",v*100];
    auto c=plugin?plugin->control(j):PluginInstance::Control{j?"%":"",j?0:int(Voice::Count)-1};
    [controls addObject:@{@"index":@(j),@"name":label(j),@"value":@(std::isfinite(v)?v:0),@"display":text,
        @"unit":stringOf(c.unit),@"steps":@(c.steps),@"editable":@(writable(j))}];
  }
  return stamp(s,@{@"device":stringOf(model.displayName),@"count":@(count),@"controls":controls});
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
  if([op isEqual:@"wisdom"]) {
    NSString* action=a[@"action"];
    if(![action isEqual:@"recall"] && (![a[@"approved"] boolValue] || !a[@"event"]))
      return error(@"Only record the artist’s explicit feedback, with approval and a stable event ID.");
    if([a[@"scope"] isEqual:@"track"] && index<0) return error(@"Choose a track ID for track-specific feedback.");
    if([action isEqual:@"correct"] && !a[@"lesson"]) return error(@"Choose the lesson to correct.");
    NSMutableDictionary* cmd=[a mutableCopy];
    [cmd removeObjectsForKeys:@[@"session",@"revision",@"action",@"trackId",@"approved"]];
    cmd[@"op"]=action;
    auto answer=s.wisdom.request(s.context(index>=0?index:s.selTrack),cmd);
    if(answer[@"error"]) return answer;
    if([answer[@"ok"] boolValue] && ![answer[@"duplicate"] boolValue]) ++s.wisdomEpoch;
    return stamp(s,@{@"wisdom":answer});
  }
  if([op isEqual:@"add_effect"]) {
    if(index<0 || !s.set->nativeProject || s.track(index)->frozen)
      return error(@"Choose an unfrozen track in an Easypants project.");
    if(s.engine.playing() || session.busy() || session.proposal)
      return error(@"Pause playback and finish the current edit or review first.");
    auto effects=mixEffects();
    const PluginInfo* match=nullptr;
    for(auto& p:effects) {
      if(p.name!=[a[@"name"] UTF8String] || (a[@"format"] && p.format!=[a[@"format"] UTF8String])) continue;
      if(match) return error(@"Several effects match. Specify the format or choose one in Classic.");
      match=&p;
    }
    if(!match) return error(@"Effect unavailable. Check its exact name and scan trusted bundles in Plugin Manager.");
    if(s.headless && !stockEffect(*match))
      return error(@"Show Classic before adding this effect so the artist can answer any licence prompt.");
    auto chain=s.track(index)->devices;
    int slot=int(chain.size());
    auto device=deviceForPlugin(*match);
    auto exact=PluginHost::get().findExact(device->plugin);
    if(!exact || exact->path!=match->path || exact->name!=match->name)
      return error(@"The effect changed or was skipped. Refresh Plugin Manager.");
    chain.push_back(device);
    if(auto why=session.chain(index,std::move(chain));!why.empty()) return error(stringOf(why));
    auto& processors=s.song()->tracks[index]->chain;
    if(slot>=int(processors.size()) || !processors[slot]->loaded()) {
      bool restored=session.undo();
      return stamp(s,@{@"error":restored?@"Effect failed to load. Insertion undone.":@"Check the failed insertion in Classic."});
    }
    return stamp(s,@{@"device":a[@"name"],@"slot":@(slot),@"format":stringOf(match->format)});
  }
  if([op isEqual:@"device"]) return device(s,index,a);
  if([op isEqual:@"save_copy"] || [op isEqual:@"render"]) {
    NSString* path=absolute(a[@"path"]);
    if(!path) return error(@"Choose an absolute path outside application and project packages.");
    if([op isEqual:@"save_copy"]) {
      auto reason=saveForAssistant(s,path.UTF8String);
      if(!reason.empty()) return error(stringOf(reason));
      return stamp(s,@{@"saved":path.lastPathComponent});
    }
    if(![path.pathExtension.lowercaseString isEqual:@"wav"]) return error(@"Choose an unused .wav filename.");
    if(session.busy()) return error(@"End the active audition or edit before rendering.");
    if(s.song()->clipsReady()<s.song()->clipsTotal()) return error(@"Audio is still loading. Try again when ready.");
    if(unavailable(s).count) return describe(s,@"Resolve unavailable media or devices in Classic before rendering.");
    if(s.engine.playing()) return error(@"Pause playback before rendering.");
    struct Original {
      Session& session;std::string proposal;
      ~Original() {if(!proposal.empty()) session.review(proposal,"original");}
    } original{session,{}};
    if(NSString* proposal=a[@"proposal"]) {
      if(!session.review(proposal.UTF8String,"preview")) return error(@"Proposal expired. Inspect the session.");
      original.proposal=proposal.UTF8String;
    }
    if(!exportCurrent(s,path.UTF8String,[a[@"loop"] boolValue],true)) return error(stringOf(s.notification));
    if(!original.proposal.empty()) {session.review(original.proposal,"original");original.proposal.clear();}
    return stamp(s,@{@"rendered":path.lastPathComponent,@"auditioned":a[@"proposal"]?:NSNull.null});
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
    if(unavailable(s).count) return describe(s,@"Check the unavailable devices or media before measuring a mix.");
    command[@"type"]=@"balance";
    command[@"trackId"]=@(s.track(index)->id);
    if(a[@"question"]) command[@"question"]=a[@"question"];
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
