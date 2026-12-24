// The native project format owns its media. No Live document, installed
// templates, absolute source paths or auxiliary database are required.
#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>
#include "io/project.h"
#include "io/audio_file.h"
#include "model/starter.h"
#include "plugins/plugin.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <set>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>

namespace fs=std::filesystem;
namespace tgp {
std::string externalProjectId(const std::string& path) {
  std::ifstream input(path,std::ios::binary);
  CC_SHA256_CTX context;
  CC_SHA256_Init(&context);
  char data[65536];
  while(input) {
    input.read(data,sizeof data);
    if(input.gcount()) CC_SHA256_Update(&context,data,CC_LONG(input.gcount()));
  }
  if(!input.eof() || input.bad()) return {};
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256_Final(digest,&context);
  digest[6]=(digest[6]&0x0f)|0x80; // custom UUID, RFC 9562 variant
  digest[8]=(digest[8]&0x3f)|0x80;
  return [[NSUUID alloc] initWithUUIDBytes:digest].UUIDString.UTF8String;
}
namespace {
const char* manifest="Project.plist";
const size_t maxManifest=physicalMemory()/16;
constexpr double maxBeat=double(INT64_MAX/4)/768000/3; // 20 BPM at the highest supported rate
void require(bool ok,const char* why="Invalid Easypants project") {
  if(!ok) throw std::runtime_error(why);
}
NSString* str(const std::string& s) {
  NSString* result=[NSString stringWithUTF8String:s.c_str()];
  require(result!=nil,"Invalid text in project");
  return result;
}
std::string uuid() {return NSUUID.UUID.UUIDString.UTF8String;}
std::string text(id x) {
  require([x isKindOfClass:NSString.class] && [x length]<=4096);
  std::string v=[x UTF8String];
  require([str(v) isEqual:x]);
  return v;
}
NSDictionary* object(id x) {
  require([x isKindOfClass:NSDictionary.class]);
  return x;
}
NSArray* list(id x,NSUInteger max=INT_MAX) {
  require([x isKindOfClass:NSArray.class] && [x count]<=max);
  return x;
}
double number(id x,double low=0,double high=1) {
  require([x isKindOfClass:NSNumber.class]);
  double v=[x doubleValue];
  require(std::isfinite(v) && v>=low && v<=high);
  return v;
}
long long integer(id x,double low=0,double high=1) {
  double v=number(x,low,high);
  require(v==std::trunc(v));
  return static_cast<long long>(v);
}
std::vector<uint8_t> bytes(id x) {
  require([x isKindOfClass:NSData.class] && [x length]<=maxManifest);
  std::vector<uint8_t> a([x length]);
  [x getBytes:a.data() length:a.size()];
  return a;
}
NSData* blob(const std::vector<uint8_t>& v) {return [NSData dataWithBytes:v.data() length:v.size()];}
NSDictionary* readManifest(const fs::path& p) {
  require(fs::is_regular_file(fs::symlink_status(p)) && fs::file_size(p)<=maxManifest,"Missing or oversized project manifest");
  auto data=[NSData dataWithContentsOfFile:str(p.string())];
  require(data!=nil && data.length<=maxManifest,"Could not read project manifest");
  return object([NSPropertyListSerialization propertyListWithData:data options:NSPropertyListImmutable format:nil error:nil]);
}
bool validMedia(const fs::path& name) {
  static const std::set<std::string> formats={".wav",".aif",".aiff",".aifc",".mp3",".flac",".m4a",".caf"};
  auto ext=name.extension().string();
  for(char& c:ext) c=char(std::tolower(static_cast<unsigned char>(c)));
  return name.filename()==name && formats.count(ext) && [[NSUUID alloc] initWithUUIDString:str(name.stem().string())];
}
DevicePtr parseDevice(id entry,LiveSet& set) {
  auto m=object(entry);
  DevicePtr d;
  auto format=text(m[@"type"]);
  if(format=="Orbit") {
    d=orbitDevice(Voice(integer(m[@"voice"],0,int(Voice::Count)-1)));
    d->params[1]->value=number(m[@"tone"]);
    d->params[2]->value=number(m[@"decay"]);
    d->params[3]->value=number(m[@"echo"]);
  } else {
    require(format=="AU" || format=="VST3" || format=="CLAP","Unknown device type");
    PluginInfo info;
    info.format=format;info.vendor=text(m[@"vendor"]);info.name=text(m[@"name"]);
    info.category=integer(m[@"instrument"])?"instrument":"effect";
    info.auType=integer(m[@"auType"],0,UINT32_MAX);
    info.auSubType=integer(m[@"auSubType"],0,UINT32_MAX);
    info.auManufacturer=integer(m[@"auManufacturer"],0,UINT32_MAX);
    auto uid=bytes(m[@"uid"]);
    require(uid.size()==info.vst3Uid.size());
    std::copy(uid.begin(),uid.end(),info.vst3Uid.begin());
    info.clapId=text(m[@"clapId"]);
    d=deviceForPlugin(info);
    d->state=bytes(m[@"state"]);d->state2=bytes(m[@"controller"]);
    set.usesPlugins=true;
  }
  d->on->value=integer(m[@"on"]);
  return d;
}
NSDictionary* device(const Device& d,const PluginStateFn& state) {
  if(d.className=="EasyPantsOrbit" && d.params.size()==4)
    return @{@"type":@"Orbit",@"on":@(d.on->value),@"voice":@(d.params[0]->value),
             @"tone":@(d.params[1]->value),@"decay":@(d.params[2]->value),@"echo":@(d.params[3]->value)};
  auto& p=d.plugin;
  require(d.kind==DeviceKind::AU || d.kind==DeviceKind::CLAP || d.kind==DeviceKind::VST3,"Unsupported device in project");
  std::vector<uint8_t> a,b;
  if(!state || !state(d,a,b)) {a=d.state;b=d.state2;}
  return @{@"type":d.kind==DeviceKind::AU?@"AU":d.kind==DeviceKind::CLAP?@"CLAP":@"VST3",
    @"name":str(p.name),@"vendor":str(p.vendor),@"instrument":@(d.isInstrument),
    @"on":@(d.on->value),@"auType":@(p.auType),@"auSubType":@(p.auSubType),@"auManufacturer":@(p.auManufacturer),
    @"uid":[NSData dataWithBytes:p.vst3Uid.data() length:p.vst3Uid.size()],@"clapId":str(p.clapId),
    @"state":blob(a),@"controller":blob(b)};
}
NSDictionary* timing(const ClipTiming& c) {
  return @{@"name":str(c.name),@"color":@(c.color),@"start":@(c.start),@"end":@(c.end),@"loop":@(c.loopOn),
    @"loopStart":@(c.loopStart),@"loopEnd":@(c.loopEnd),@"offset":@(c.startRelative),@"disabled":@(c.disabled)};
}
ClipTiming parseTiming(id value) {
  auto m=object(value);
  ClipTiming c;
  c.name=text(m[@"name"]);c.color=integer(m[@"color"],0,69);
  c.start=number(m[@"start"],0,maxBeat);c.end=number(m[@"end"],0,maxBeat);
  c.loopOn=integer(m[@"loop"]);c.disabled=integer(m[@"disabled"]);
  c.loopStart=number(m[@"loopStart"],-maxBeat,maxBeat);c.loopEnd=number(m[@"loopEnd"],-maxBeat,maxBeat);
  c.startRelative=number(m[@"offset"],-maxBeat,maxBeat);
  require(c.end>c.start && (!c.loopOn || c.loopEnd-c.loopStart>=1./64));
  return c;
}
std::shared_ptr<LiveSet> parse(NSDictionary* root,const fs::path& folder,ProjectFile& file) {
  require(([root[@"format"] isEqual:@"Easypants"] || [root[@"format"] isEqual:@"Easy Pants"]) &&
          ([root[@"version"] isEqual:@1] || [root[@"version"] isEqual:@2]),"This project needs a different version of Easypants");
  file.revision=text(root[@"revision"]);
  require(!file.revision.empty());
  // Prior manifests only contain a revision UUID. It is stable until the
  // first write with this app, at which point we persist it as the identity.
  file.projectId=root[@"projectId"]?text(root[@"projectId"]):file.revision;
  file.lineage=root[@"lineage"]?text(root[@"lineage"]):file.projectId;
  require([[NSUUID alloc] initWithUUIDString:str(file.projectId)] &&
          [[NSUUID alloc] initWithUUIDString:str(file.lineage)],"Invalid project identity");
  auto set=std::make_shared<LiveSet>();
  set->nativeProject=true;set->creator="Easypants";set->tempo=number(root[@"bpm"],20,999);
  set->loopOn=integer(root[@"loop"]);set->loopStart=number(root[@"from"],0,maxBeat);
  set->loopLength=number(root[@"length"],.25,maxBeat);
  set->songEnd=number(root[@"end"],0,maxBeat);
  for(id item in list(root[@"markers"])) {
    auto m=object(item);
    set->locators.push_back({number(m[@"beat"],0,maxBeat),text(m[@"name"])});
  }
  std::set<int> ids;
  size_t events=0;
  for(id item in list(root[@"tracks"])) {
    auto m=object(item);
    auto kind=text(m[@"kind"]);
    require(kind=="audio" || kind=="midi" || kind=="master" || kind=="group" || kind=="return");
    auto t=makeTrack(*set,kind=="master"?TrackType::Master:kind=="audio"?TrackType::Audio:
      kind=="group"?TrackType::Group:kind=="return"?TrackType::Return:TrackType::Midi,text(m[@"name"]));
    t->id=integer(m[@"id"],0,INT_MAX);
    require(ids.insert(t->id).second);
    t->color=integer(m[@"color"],0,69);
    t->mixer.volume->value=number(m[@"level"],0,2);
    t->mixer.pan->value=number(m[@"pan"],-1,1);
    t->mixer.speaker->value=integer(m[@"active"]);t->mixer.solo->value=integer(m[@"solo"]);
    if(m[@"group"]) {
      t->groupId=integer(m[@"group"],-1,INT_MAX);
      if(t->groupId>=0) t->output="AudioOut/Group";
    }
    if(m[@"duck"]) {
      auto d=object(m[@"duck"]);
      t->duck={int(integer(d[@"source"],-1,INT_MAX)),number(d[@"threshold"],-70,0),number(d[@"depth"],0,60),
               number(d[@"attack"],.01,1000),number(d[@"release"],1,5000)};
      require(t->duck.source<0 || kind=="audio" || kind=="midi");
    }
    auto readLane=[](const ParamPtr& p,id points) {
      if(!points) return;
      double last=-1;
      for(id raw in list(points)) {
        auto point=list(raw,2);require(point.count==2);
        double beat=number(point[0],0,maxBeat);
        require(beat>last,"Automation points must be ordered");
        p->automation.push_back({beat,number(point[1],-1,2)});last=beat;
      }
    };
    readLane(t->mixer.volume,m[@"volumeLane"]);readLane(t->mixer.pan,m[@"panLane"]);
    if(m[@"sends"]) {
      t->mixer.sends.clear();
      for(id raw in list(m[@"sends"])) {
        auto entry=object(raw);
        auto p=std::make_shared<Param>();p->path="Mixer/Send";p->name="Send "+std::to_string(t->mixer.sends.size()+1);
        p->value=number(entry[@"level"],0,1);p->min=.0003162;p->max=1;
        readLane(p,entry[@"lane"]);t->mixer.sends.push_back(p);
      }
    }
    for(id x in list(m[@"devices"])) {
      t->devices.push_back(parseDevice(x,*set));
    }
    for(id y in list(m[@"regions"])) {
      require(kind=="audio" || kind=="midi","Only audio and MIDI tracks can contain regions");
      auto clip=object(y);
      ClipTiming c=parseTiming(clip[@"timing"]);
      set->songEnd=std::max(set->songEnd,c.end);
      if(kind=="midi") {
        auto& mc=t->midiClips.emplace_back();
        mc.t=c;
        auto notes=list(clip[@"notes"]);
        double repetitions=c.loopOn ? 1+std::ceil((c.end-c.start+std::max(0.,c.startRelative))/(c.loopEnd-c.loopStart)):1;
        require(repetitions*notes.count+events<=physicalMemory()/(4*sizeof(MidiNote)),"Insufficient memory to expand MIDI events");
        events+=size_t(repetitions)*notes.count;
        std::set<int64_t> keys;
        for(id raw in notes) {
          auto n=list(raw,8);require(n.count==8);
          auto& x=mc.notes.emplace_back();
          x.time=number(n[0],-maxBeat,maxBeat);
          x.duration=number(n[1],1.e-8,maxBeat);
          x.key=integer(n[2],0,127);x.velocity=number(n[3],1,127);x.offVelocity=number(n[4],0,127);
          x.probability=number(n[5]);x.enabled=integer(n[6]);x.noteId=integer(n[7],0,9007199254740991.);
          require(keys.insert(x.noteId).second);
        }
      } else {
        auto& a=t->audioClips.emplace_back();
        a.t=c;
        auto name=text(clip[@"file"]);
        auto p=folder/"Media"/name;
        require(validMedia(name) && fs::is_directory(fs::symlink_status(folder/"Media")) &&
                fs::is_regular_file(fs::symlink_status(p)),"A collected audio file is missing or invalid");
        a.path=p.string();file.media[a.sourceId]=name;
        a.fileRate=number(clip[@"rate"],1000,768000);
        a.fileFrames=integer(clip[@"frames"],1,INT64_MAX/2);
        a.gain=number(clip[@"gain"],0,64);
        a.fadeIn=number(clip[@"in"],0,maxBeat);a.fadeOut=number(clip[@"out"],0,maxBeat);
        a.defaultFadeIn=integer(clip[@"autoIn"]);a.defaultFadeOut=integer(clip[@"autoOut"]);
        a.crossfadeIn=integer(clip[@"join"]);
        if(clip[@"sourceBpm"]) {
          a.sourceBpm=number(clip[@"sourceBpm"],0,999);
          require(a.sourceBpm==0 || a.sourceBpm>=20);
        }
        if(clip[@"curveIn"]) a.curveIn=number(clip[@"curveIn"],-1,1);
        if(clip[@"curveOut"]) a.curveOut=number(clip[@"curveOut"],-1,1);

      }
    }
    if(kind=="master") {require(!set->master);set->master=t;}
    else if(kind=="return") {set->returns.push_back(t);set->sendsPre.push_back(m[@"pre"] && integer(m[@"pre"]));}
    else set->tracks.push_back(t);
  }
  require(set->master && !set->tracks.empty());
  for(auto& t:set->tracks) {
    require(t->mixer.sends.size()==set->returns.size(),"Return/send mismatch");
    std::set<int> route{t->id};
    for(auto p=t;p->groupId>=0;) {
      p=set->findTrack(p->groupId);
      require(p && p->type==TrackType::Group && route.insert(p->id).second,"Invalid group route");
    }
    if(t->duck.source>=0) {
      auto key=set->findTrack(t->duck.source);
      require(key && key!=t && key->duck.source<0 && (key->type==TrackType::Audio || key->type==TrackType::Midi),"Invalid sidechain");
    }
  }
  set->syncLiveToSaved();
  return set;
}
struct FolderLock {
  int fd=-1;
  ~FolderLock(){if(fd>=0) close(fd);}
};
}
std::shared_ptr<LiveSet> openProject(const std::string& path,ProjectFile& file) {
  fs::path root=fs::absolute(path);
  require(fs::is_directory(fs::symlink_status(root)),"Select an Easypants project package");
  ProjectFile result;
  result.path=root.string();
  auto project=parse(readManifest(root/manifest),root,result);
  project->path=result.path;
  file=std::move(result);
  return project;
}
bool writeProject(const LiveSet& set,const std::string& path,const PluginStateFn& state,
                  ProjectFile& file,std::string& error) {
  fs::path staging,partial;
  std::vector<fs::path> newMedia;
  try {
    require(set.nativeProject && !set.doc && set.master,"Use Save Set As for Live projects");
    auto destination=fs::absolute(path);
    require(destination.extension()==".easypants","Choose a .easypants name");
    const bool update=destination.string()==file.path && !file.revision.empty();
    ProjectFile next=update?file:ProjectFile{};
    next.projectId=file.projectId.empty() || (!update && !file.path.empty()) ? uuid() : file.projectId;
    next.lineage=file.lineage.empty()?next.projectId:file.lineage;
    next.path=destination.string();
    next.revision=uuid();
    fs::path folder=destination;
    FolderLock lock;
    if(update) {
      require(fs::is_directory(fs::symlink_status(folder)) && fs::is_directory(fs::symlink_status(folder/"Media")),
              "Project moved or missing. Use Save As.");
      lock.fd=open(folder.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
      require(lock.fd>=0 && !flock(lock.fd,LOCK_EX|LOCK_NB),"Project is busy. Try saving again.");
      require(text(readManifest(folder/manifest)[@"revision"])==file.revision,"Project changed on disk. Use Save As.");
    } else {
      require(!fs::exists(fs::symlink_status(destination)),"Choose an unused project name");
      folder=destination.parent_path()/(".easypants-"+next.revision);
      require(fs::create_directory(folder),"Cannot create project");
      staging=folder;
      fs::create_directory(folder/"Media");
    }
    std::map<std::string,std::string> copied;
    auto collect=[&](const AudioClip& clip) {
      const auto& source=clip.path;
      auto& name=next.media[clip.sourceId];
      if(name.empty()) name=copied[source];
      if(name.empty()) {
        name=uuid()+fs::path(source).extension().string();
        require(validMedia(name),"Unsupported audio format");
        auto target=folder/"Media"/name;
        require(fs::is_regular_file(source),"Source audio is missing. Restore it before saving.");
        require(fs::copy_file(source,target),"Could not collect audio");
        newMedia.push_back(target);
        copied[source]=name;
      }
      return str(name);
    };
    NSMutableArray *tracks=[NSMutableArray array],*markers=[NSMutableArray array];
    for(auto& m:set.locators) [markers addObject:@{@"beat":@(m.time),@"name":str(m.name)}];
    bool advanced=false;
    auto add=[&](const Track& t,bool pre=false) {
      require(!t.frozen);
      auto lane=[](const ParamPtr& p) {
        auto out=[NSMutableArray array];
        for(auto& point:p->automation) [out addObject:@[@(point.time),@(point.value)]];
        return out;
      };
      auto sends=[NSMutableArray array];
      for(auto& p:t.mixer.sends) [sends addObject:@{@"level":@(p->value),@"lane":lane(p)}];
      auto& d=t.duck;
      advanced|=t.type==TrackType::Group || t.type==TrackType::Return || t.groupId>=0 || d.source>=0 ||
                !t.mixer.volume->automation.empty() || !t.mixer.pan->automation.empty();
      NSMutableArray *regions=[NSMutableArray array],*devices=[NSMutableArray array];
      for(auto& d:t.devices) [devices addObject:device(*d,state)];
      for(auto& c:t.audioClips) {
        require(!c.warped && !c.pitchCoarse && !c.pitchFine,"This audio mode needs a Live Set");
        [regions addObject:@{@"timing":timing(c.t),@"file":collect(c),@"rate":@(c.fileRate),
          @"frames":@(c.fileFrames),@"gain":@(c.gain),@"in":@(c.fadeIn),@"out":@(c.fadeOut),
          @"curveIn":@(c.curveIn),@"curveOut":@(c.curveOut),@"sourceBpm":@(c.sourceBpm),
          @"autoIn":@(c.defaultFadeIn),@"autoOut":@(c.defaultFadeOut),@"join":@(c.crossfadeIn)}];
      }
      for(auto& c:t.midiClips) {
        NSMutableArray* notes=[NSMutableArray array];
        for(auto& n:c.notes) [notes addObject:@[@(n.time),@(n.duration),@(n.key),@(n.velocity),@(n.offVelocity),
                                                @(n.probability),@(n.enabled),@(n.noteId)]];
        [regions addObject:@{@"timing":timing(c.t),@"notes":notes}];
      }
      [tracks addObject:@{@"kind":t.type==TrackType::Master?@"master":t.type==TrackType::Midi?@"midi":
        t.type==TrackType::Group?@"group":t.type==TrackType::Return?@"return":@"audio",
        @"sends":sends,@"pre":@(pre),@"group":@(t.groupId),
        @"volumeLane":lane(t.mixer.volume),@"panLane":lane(t.mixer.pan),
        @"duck":@{@"source":@(d.source),@"depth":@(d.depth),@"threshold":@(d.threshold),@"attack":@(d.attack),@"release":@(d.release)},
        @"id":@(t.id),@"name":str(t.name),@"color":@(t.color),@"level":@(t.mixer.volume->value),
        @"pan":@(t.mixer.pan->value),@"active":@(t.mixer.speaker->value),@"solo":@(t.mixer.solo->value),
        @"devices":devices,@"regions":regions}];
    };
    for(auto& t:set.tracks) add(*t);
    for(size_t i=0;i<set.returns.size();++i) add(*set.returns[i],i<set.sendsPre.size() && set.sendsPre[i]);
    add(*set.master);
    NSDictionary* root=@{@"format":@"Easypants",@"version":@(advanced?2:1),@"revision":str(next.revision),
      @"projectId":str(next.projectId),@"lineage":str(next.lineage),
      @"bpm":@(set.tempo),@"loop":@(set.loopOn),@"from":@(set.loopStart),@"length":@(set.loopLength),
      @"end":@(set.songEnd),@"tracks":tracks,@"markers":markers};
    NSData* data=[NSPropertyListSerialization dataWithPropertyList:root format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil];
    require(data && data.length<=maxManifest,"Project manifest is too large");
    auto temp=folder/("."+next.revision+".plist");
    require([data writeToFile:str(temp.string()) options:NSDataWritingWithoutOverwriting error:nil],"Cannot write project");
    partial=temp;
    ProjectFile check;
    parse(readManifest(temp),folder,check); // validate the bytes a future Open will read
    if(rename(temp.c_str(),(folder/manifest).c_str())!=0) throw std::runtime_error("Cannot replace project manifest");
    if(!update && renamex_np(folder.c_str(),destination.c_str(),RENAME_EXCL)!=0)
      throw std::runtime_error("Cannot create project. Choose an unused name in a writable folder.");
    file=std::move(next);
    return true;
  } catch(const std::exception& e) {
    error=e.what();
    std::error_code ignored;
    if(!partial.empty()) fs::remove(partial,ignored);
    for(auto& p:newMedia) fs::remove(p,ignored);
    if(!staging.empty()) fs::remove_all(staging,ignored);
    return false;
  }
}
}
