// Easypants main window: menus, layout, loading, keyboard shortcuts, file drops.
#include "ui/app.h"
#include "ui/mix_effects.h"
#include "model/starter.h"
#include "ui/constellation.h"
#include "ui/agents.h"
#include "connect/endpoint.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <unistd.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "io/als_reader.h"
#include "io/editable_copy.h"
#include "devices/devices.h"
#include "io/audio_file.h"
#include "io/paths.h"
#include "ui/dialogs.h"
#include "ui/ui.h"

namespace fs = std::filesystem;

namespace tgp::ui {

struct App::Impl {
  State s;
};

App::App() : d(std::make_unique<Impl>()) {}
App::~App() = default;

static void openAudio(State& s) {
  std::string err;
  // Default output device at its current sample rate and buffer: nothing on the
  // interface (e.g. UA Console) is changed unless the user picks it in Audio settings.
  if (s.engine.openDevice("", 0, 0, err))
    s.message("Audio: " + s.engine.io().name() + " at " + std::to_string(int(s.engine.io().rate())) + " Hz, buffer " +
              std::to_string(s.engine.io().bufferFrames()));
  else
    s.message("No audio output: " + err);
}

static void startProject(State& s,bool demo);
static void clearRecovery(State& s);
static void processProject(State& s);
static void startWisdom(State& s) {
  if(!s.checking || getenv("TGP_DATA")) {
    auto root=fs::path(dataDir());
    s.wisdom.configure((root/"Wisdom"/"Default").string(),(root/"learning"/"memory.json").string());
  }
}

bool App::initHeadless(bool privateSession) {
  auto& s=d->s;
  s.headless=true;
  if(!connect::enabled() || !startAgents(s)) return false;
  s.wisdom.setPrivate(privateSession);
  startWisdom(s);
  return true;
}

void App::reveal() {
  if(d->s.headless) d->s.reveal=true;
  else d->s.openConstellation=true;
}
bool App::pumpHeadless() {
  auto& s=d->s;
  if(s.song() && !s.reveal) processProject(s);
  pumpAgents(s);
  if((s.closeSession || (!s.dirty && !s.session.proposal && agentsIdle(900))) && agentsIdle(0)) quit_=true;
  return s.reveal && agentsIdle(0);
}

void App::init(int argc, char** argv, void* window) {
  applyTheme();
  State& s = d->s;
  if(std::getenv("TGP_SCREENSHOT")) s.engine.setOutputMuted(true);
  s.openConstellation = !std::getenv("TGP_SCREENSHOT");
  bool agents = false;
  for (int i = 1; i < argc; ++i) if (std::string(argv[i]) == "--agents") agents = true;
  if (agents) s.engine.monitor.prepare();
  if(s.headless) {
    s.headless=s.reveal=false;
    s.openConstellation=!s.revealClassic;
    openAudio(s);
    if(!s.set) startProject(s,false);
    setupWindows(s,window);
    return;
  }
  openAudio(s);
  if (agents || connect::enabled()) startAgents(s,agents);
  bool demo=true;
  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    if (a=="--blank") demo=false;
    else if (a=="--private") s.wisdom.setPrivate(true);
    else if (fs::path(a).extension()==".als" || fs::path(a).extension()==".easypants") s.pendingOpen = fs::absolute(a).string();
    else if (a == "--classic") s.openConstellation = false;
    else if (a == "--constellation") s.openConstellation = true;
    else if (a == "--loop-at" && i + 1 < argc) s.initialLoop = std::atof(argv[++i]);
    else if (a=="--preview-check") {s.previewCheck=s.checking=true;s.engine.setOutputMuted(true);s.openConstellation=true;}
    else if (a == "--constellation-check") { s.checking = true; s.engine.setOutputMuted(true); s.openConstellation = true; }
    else if (a == "--check-next" && i + 1 < argc) s.checkNext = argv[++i];
    else if (a == "--editor") s.show(Panel::Editor);
    else if (a == "--mixer") s.show(Panel::Mixer);
    else if (a == "--select" && i + 1 < argc) s.initialSelect = std::atoi(argv[++i]);
    else if (a == "--zoom" && i + 1 < argc) {
      double value=std::atof(argv[++i]);
      if (std::isfinite(value)) {s.pxPerBeat=std::clamp(value,1.,600.);s.initialZoom=true;}
    }
    else if (a == "--scroll" && i + 1 < argc) s.scrollBeat = std::atof(argv[++i]);
    else if (a == "--plugins") s.showPluginManager = true;
    else if (a == "--open-editors") s.openEditorsAt = 1;
    else if (a == "--silent-play" && i + 1 < argc) { s.silentPlayAt = std::atof(argv[++i]); s.engine.setOutputMuted(true); }
  }
  startWisdom(s);
  setupWindows(s,window);
  if (s.pendingOpen.empty()) startProject(s,demo);
  if(auto warning=dataDirWarning(); !warning.empty()) s.notify(warning);
}

bool App::confirmQuit() { d->s.session.pumpEditors();return confirmDiscard(d->s); }

void App::pump() {
  auto& s = d->s;
  s.session.pumpEditors();
  processProject(s);
  if (s.openConstellation && s.pendingOpen.empty()) {
    s.openConstellation = false;
    showConstellation(s);
  }
  pumpConstellation(s);
  pumpAgents(s);
  if (s.checkDone) quit_ = true;
}

void App::shutdown() {
  if(std::getenv("TGP_SCREENSHOT") && d->s.song()) {
    auto& s=d->s;
    bool eq=false;
    if(s.track(s.selTrack)) for(auto& p:s.song()->tracks[s.selTrack]->chain)
      if(auto* pp=dynamic_cast<PluginProcessor*>(p.get())) eq|=pp->loaded() && pp->plugin().info().key()==dynamicEQKey;
    std::fprintf(stderr,"CLASSIC panel=%s playing=%d eq=%d scanned=%d\n",
      s.panel==Panel::Mixer?"mixer":s.panel==Panel::Devices?"devices":"editor",
      s.engine.playing(),eq,PluginHost::get().scanned());
  }
  clearRecovery(d->s);
  stopAgents();
  closeConstellation();
  d->s.wisdom.close();
  d->s.engine.unload();
  d->s.engine.closeDevice();
}

static void clearRecovery(State& s) {
  if(!s.recovery.path.empty()) {
    std::error_code ignored;
    auto dir=fs::path(dataDir())/"Recovery";
    // Only remove the private draft owned by this run of this session.
    if(fs::path(s.recovery.path)==dir/(s.session.id()+".easypants") && !fs::is_symlink(dir,ignored))
      fs::remove_all(s.recovery.path,ignored);
  }
  s.recovery={};s.nextRecovery=0;s.recoveryRevision=0;
}

static bool failed(State& s,const std::string& title,const std::string& why) {
  s.notify(title+": "+why);
  if(!s.checking && !s.assistantCall && !s.headless) alertFailure(title,why);
  return false;
}

static void focusProject(State& s) {
    s.fitSong=s.set->nativeProject && !s.initialZoom && s.initialLoop<0 && !s.scrollBeat;
    if (s.initialLoop >= 0) {
      s.engine.setLoop(true, s.initialLoop, s.initialLoop + 32);
      s.engine.locate(s.initialLoop);
      s.scrollBeat = s.initialLoop;
      s.initialLoop = -1;
    }
    if (s.panel==Panel::Editor) {
      auto focus=[&](auto& c) {
        if (c.t.start<=s.scrollBeat && c.t.end>s.scrollBeat && !c.t.disabled)
          selectRegion(s,s.selTrack,s.session.handle(c.t.uid),false,true);
      };
      if (auto t=s.track(s.selTrack)) {
        for (auto& c : t->midiClips) focus(c);
        for (auto& c : t->audioClips) focus(c);
        if(s.editor.regions.empty() && !t->devices.empty()) s.show(Panel::Devices);
      }
    }
    if(auto t=s.track(s.selTrack);t && s.panel==Panel::Devices &&
       std::any_of(t->devices.begin(),t->devices.end(),[](auto& d){return d->plugin.key()==dynamicEQKey;}))
      s.bottomHeight=std::max(350.f,s.bottomHeight);
    s.switchPanel=true;
    s.editor.cursor = s.scrollBeat;
    s.revealLane = true;
    if (s.silentPlayAt >= 0) { s.engine.locate(s.silentPlayAt); s.engine.play(); }
}

static void startProject(State& s,bool demo) {
  bool initial=!s.set;
  auto set=makeProject(demo,resourceFile("Sand","wav"));
  std::string err;
  if(s.session.busy()) {s.notify("Finish editing or discard the preview first");return;}
  if(!s.engine.load(set,{},err)) {failed(s,"Cannot start project",err);return;}
  clearRecovery(s);
  s.session.reset();
  s.set=std::move(set);
  s.demo=demo;
  // Save As preserves lineage. Replaying Night Ferry on three launches
  // should still count as a single piece of music for Wisdom.
  if(demo) s.projectFile.lineage="d730253a-4529-4908-92c5-4836d63b410d";
  s.setPath.clear();
  s.selTrack=demo?3:0;
  s.scrollY=0;
  if(!initial) s.scrollBeat=0;
  if(!initial || s.panel==Panel::Devices) s.show(Panel::Mixer);
  if(demo) {s.trackHeight=46;s.bottomHeight=262;}
  if(s.initialSelect>=0 && s.track(s.initialSelect)) s.selTrack=s.initialSelect;
  focusProject(s);
  s.message(demo?"Night Ferry   /   Space to play   /   Double-click a region to edit":"Double-click a MIDI lane to draw notes, or drop audio here");
}

void addTrack(State& s,bool midi) {
  if(!s.set || (midi && !s.set->nativeProject)) {s.message("Create instrument tracks in a new Easypants project");return;}
  editLater(s,[&s,midi] {
    auto t=makeTrack(*s.set,midi?TrackType::Midi:TrackType::Audio,(midi?"Keys ":"Audio ")+std::to_string(s.set->tracks.size()+1));
    if(midi) t->devices.push_back(orbitDevice(Voice::Keys));
    return s.session.addTracks({t});
  });
}

void importSound(State& s,const std::string& path,std::optional<double> newLaneAt) {
  Song* sg=s.song();
  if(!sg || s.session.busy() || !s.edits.empty()) {s.notify("Finish editing before importing");return;}
  if(!s.set->nativeProject && std::none_of(s.set->tracks.begin(),s.set->tracks.end(),
     [](auto& t){return t->type==TrackType::Audio && t->xml;})) {
    failed(s,"Cannot import","This Live Set has no source audio track. Open a new Easypants project to import audio.");
    return;
  }
  std::string err;
  auto a=decodeFile(path,&err);
  if(!a || a->rate<=0 || !a->frames()) {failed(s,"Cannot import audio",err.empty()?"No audio samples":err);return;}
  double dur=double(a->frames())/a->rate;
  double at=std::max(0.,newLaneAt.value_or(s.engine.beat()));
  AudioClip c;
  c.path=fs::absolute(path).string();
  c.t.name=fs::path(path).stem().string();
  c.t.end=sg->tempo->beat(sg->tempo->seconds(at)+dur)-at;
  c.t.loopEnd=dur;
  c.fileRate=a->rate;c.fileFrames=int64_t(a->frames());
  c.defaultFadeIn=c.defaultFadeOut=s.automaticFades;
  c.edgesChanged=!s.automaticFades;
  Track* target=!newLaneAt && s.selTrack>=0 && s.selTrack<sg->firstReturn ? s.track(s.selTrack) : nullptr;
  if(target && target->type==TrackType::Audio && !target->frozen && sg->tempo->constant() &&
      std::none_of(target->audioClips.begin(),target->audioClips.end(),[&](auto& other) {
        return at<other.t.end-1.e-8 && at+c.t.end>other.t.start+1.e-8;
      })) {
    c.t.color=target->color;
    Session::Regions group;group.audio.push_back(c);
    err=s.session.place(s.selTrack,{},s.selTrack,at,&group);
  } else {
    auto track=makeTrack(*s.set,TrackType::Audio,c.t.name);
    c.t.start=at;c.t.end+=at;c.t.color=track->color;
    track->audioClips.push_back(c);
    err=s.session.addTracks({track});
  }
  if(!err.empty()) {failed(s,"Cannot import",err);return;}
  s.notify("Imported "+fs::path(path).filename().string());
}

void App::onFileDropped(const std::string& path) {
  State& s=d->s;
  std::string ext=fs::path(path).extension().string();
  std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return char(std::tolower(c));});
  if(ext==".als" || ext==".easypants") s.pendingOpen=path;
  else if(ext==".wav" || ext==".aif" || ext==".aiff" || ext==".flac" || ext==".mp3" || ext==".m4a") importSound(s,path);
  else s.notify("Drop an Easypants project, Live Set or audio file");
}

static void reportSave(State& s, const std::string& file, const SaveReport& rep, const std::string& extra) {
  s.message("Saved " + file + ": " + std::to_string(rep.params) + " values, " + std::to_string(rep.states) + " plugin states, " +
            std::to_string(rep.removed) + " removals, " + std::to_string(rep.clipsMoved) + " clip moves" + extra +
            (rep.notSaved.empty() ? "" : "; NOT saved: " + std::to_string(rep.notSaved.size()) + " additions (see Log)"));
  for (auto& n : rep.idsRepaired) s.log.push_back("Repaired in new Set: " + n);
  for (auto& n : rep.notSaved) s.log.push_back("Not saved: " + n);
}

bool saveNative(State& s,const std::string& path,bool recovery) {
  if(!s.engine.flushPluginEdits()) {s.notify("Could not commit plug-in edits. Your changes remain open.");return false;}
  auto& set=*s.set;
  auto source=s.context(s.selTrack);
  set.loopOn=s.engine.loopOn();set.loopStart=s.engine.loopStart();set.loopLength=s.engine.loopEnd()-set.loopStart;
  std::string err;
  auto& file=recovery?s.recovery:s.projectFile;
  if(recovery && file.path.empty()) {
    file.projectId=s.projectFile.projectId;
    file.lineage=s.projectFile.lineage;
  }
  if(!writeProject(set,path,s.runningStates(),file,err)) {
    if(recovery) {s.notify("Recovery copy failed. Save your work. "+err);return false;}
    return failed(s,"Could not save project",err);
  }
  if(recovery) return true;
  if(source.project!=file.projectId) {
    s.wisdom.copyProjectContext(source,s.context(s.selTrack));
    ++s.wisdomEpoch;
  }
  s.setPath=set.path=file.path;
  // Subsequent changes and Save As can now use the collected copy, even
  // after the source has gone offline. The real-time thread reads gain only.
  for(auto& [id,name]:file.media) s.collected[id]=(fs::path(file.path)/"Media"/name).string();
  for(auto& t:set.tracks) s.relink(t->audioClips);
  ++s.structure;
  s.session.saved();
  s.wisdom.milestone();
  clearRecovery(s);
  s.notify("Saved "+s.title());
  if(!s.checking && !s.assistantCall && !s.headless) rememberDocument(path);
  return true;
}

// A Live Set has no Easypants metadata. Link the new file locally only
// after a complete, successful write. Never patch the original or add a sidecar.
static void savedSetCopy(State& s,const std::string& path) {
  auto parent=s.context(s.selTrack);
  auto id=externalProjectId(path);
  if(!id.empty() && id!=parent.project) {
    s.projectFile.projectId=id;
    s.wisdom.copyProjectContext(parent,s.context(s.selTrack));
    ++s.wisdomEpoch;
  }
  ++s.structure;
  s.set->path=s.setPath=path;
  s.session.saved();
  s.wisdom.milestone();
}

bool saveCurrent(State& s,bool saveAs) {
  if(!s.set) return false;
  s.session.pumpEditors();
  if(s.session.busy() || !s.edits.empty() || s.deferredMove) {s.notify("Finish the edit or preview before saving");return false;}
  std::string folder=s.setPath.empty()?"":fs::path(s.setPath).parent_path().string();
  if(s.set->nativeProject) {
    auto output=s.setPath;
    if(saveAs || output.empty()) {
      output=saveFileDialog("Save Easypants Project",s.title()+(output.empty()?"":" copy")+".easypants",folder);
      if(output.empty()) return false;
      if(fs::path(output).extension()!=".easypants") output+=".easypants";
      if(output==s.setPath) return failed(s,"Choose a different name","Use Save to update the open project.");
    }
    return saveNative(s,output);
  }
  auto p=saveFileDialog("Save a New Live Set",s.title()+" (Easypants).als",folder);
  if(p.empty()) return false;
  if(fs::path(p).extension()!=".als") p+=".als";
  if(!s.engine.flushPluginEdits()) {s.notify("Could not commit plug-in edits. Your changes remain open.");return false;}
  SaveReport rep;
  std::string err;
  if(!saveEditableCopy(*s.set,p,s.runningStates(),rep,err)) return failed(s,"Could not save Set",err);
  reportSave(s,fs::path(p).filename().string(),rep,"");
  if(!rep.notSaved.empty()) return failed(s,"Some changes could not be written","The new Set is incomplete. Your edits remain open. See View > Log in Classic.");
  savedSetCopy(s,p);
  s.notify("Saved a new Set · "+s.title());
  return true;
}

void recoveryTick(State& s,double now) {
  if(!s.set || !s.set->nativeProject || s.session.busy() || !s.edits.empty() || !s.pendingOpen.empty()) return;
  if(!s.dirty) {if(s.nextRecovery || !s.recovery.path.empty()) clearRecovery(s);return;}
  if(s.session.revision()==s.recoveryRevision) return;
  if(!s.nextRecovery) s.nextRecovery=now+20;
  if(now<s.nextRecovery) return;
  s.nextRecovery=now+30;
  auto dir=fs::path(dataDir())/"Recovery";
  std::error_code ec;
  fs::create_directories(dir,ec);
  if(ec || fs::is_symlink(dir,ec)) {s.notify("Recovery unavailable. Use Save.");return;}
  if(saveNative(s,(dir/(s.session.id()+".easypants")).string(),true))
    s.recoveryRevision=s.session.revision();
}

bool exportCurrent(State& s,const std::string& path,bool loop,bool allowPreview) {
  if(!s.song() || (s.session.busy() && !(allowPreview && s.session.reviewing())) || !s.edits.empty())
    return failed(s,"Cannot export","Finish the current edit or preview first.");
  double a=loop?s.engine.loopStart():0,b=loop?s.engine.loopEnd():0;
  if(!loop) {
    for(auto& t:s.set->tracks) {
      for(auto& c:t->midiClips) if(!c.t.disabled) b=std::max(b,c.t.end);
      for(auto& c:(t->frozen?t->frozenClips:t->audioClips)) if(!c.t.disabled) b=std::max(b,c.t.end);
    }
  }
  auto tempo=s.song()->tempo;
  if(b<=a) return failed(s,"Nothing to export","Import audio or add a MIDI region first.");
  if(tempo->seconds(b)-tempo->seconds(a)>1800 || (tempo->seconds(b)-tempo->seconds(a))*s.engine.sampleRate()>120000000)
    return failed(s,"Export too long","Choose a shorter loop for this preview.");
  std::error_code ec;
  if(fs::exists(fs::symlink_status(path,ec))) return failed(s,"Choose a new name","This preview protects existing audio files.");
  auto folder=(fs::path(path).parent_path()/".easy-export-XXXXXX").string();
  if(!mkdtemp(folder.data())) return failed(s,"Export unavailable","Choose a writable folder.");
  auto temp=fs::path(folder)/"Audio.wav";
  std::string err;
  s.busy="Exporting WAV…";
  bool ok=s.engine.renderToFile(temp.string(),a,b,err);
  s.busy.clear();
  if(ok && renamex_np(temp.c_str(),path.c_str(),RENAME_EXCL)==0) {
    fs::remove(folder,ec);
    s.notify("Exported "+fs::path(path).filename().string());
    return true;
  }
  fs::remove(temp,ec);
  fs::remove(folder,ec);
  return failed(s,"Could not export",err.empty()?"Choose a new name in a writable folder.":err);
}

static void adoptProject(State& s,const std::string& path,std::shared_ptr<LiveSet> set,ProjectFile file,bool recover) {
  std::string err;
    if (s.session.busy()) {s.notify("Finish the edit or preview before changing projects");return;}
    if (!s.engine.load(set, [&](const std::string& m) { s.busy = m; }, err,!s.assistantCall)) {
      if(s.set) {std::string why;s.engine.load(s.set,{},why,false);}
      failed(s,"Open failed",err);
      return;
    }
    if(recover && path==s.recovery.path) s.recovery={};
    clearRecovery(s);
    s.session.reset();
    s.set = set;
    if(recover) {s.setPath.clear();set->path.clear();file.path.clear();file.revision.clear();}
    else {s.setPath=path;if(!s.checking && !s.headless && !s.assistantCall) rememberDocument(path);}
    if(set->nativeProject && !file.projectId.empty()) s.projectFile=std::move(file);
    if(!set->nativeProject) {
      auto identity=externalProjectId(path);
      if(!identity.empty()) s.projectFile.projectId=s.projectFile.lineage=identity;
    }
    s.selTrack = -1;

    s.initialScroll = s.scrollBeat;
    s.scrollBeat = 0;
    s.scrollY = 0;
    if(recover) s.session.changed();
    s.message("Opened " + fs::path(path).filename().string() + ": " + std::to_string(set->tracks.size()) + " tracks, " +
              std::to_string(s.song()->log.size()) + " device notes (see Log)");
    if (!set->tracks.empty() && s.song()) s.selTrack = s.track(s.initialSelect) ? s.initialSelect : 0;
    if (s.initialScroll) s.scrollBeat = s.initialScroll;
    focusProject(s);
}

static void doOpen(State& s, const std::string& path, bool recover=false) {
  try {
    ProjectFile file;
    auto set = fs::path(path).extension()==".easypants" ? openProject(path,file) : loadSet(path);
    adoptProject(s,path,set,std::move(file),recover);
  } catch (std::exception& e) {
    failed(s,"Open failed",e.what());
    if(!s.set && !s.assistantCall && !s.headless) startProject(s,true);
  }
}

// Connected clients cannot answer a licence window. Only preflighted
// plug-ins load unattended. A session already opened by the artist can
// include any installed plug-in.
static void preflightDevices(const std::vector<DevicePtr>& devices) {
  for(auto& d:devices) {
    if(d->kind==DeviceKind::Rack) {
      for(auto& chain:d->chains) preflightDevices(chain->devices);
    } else if(d->kind!=DeviceKind::Native) {
      if(d->kind==DeviceKind::AU && d->plugin.auManufacturer==kAudioUnitManufacturer_Apple) {
        auto& host=PluginHost::get();
        if(!host.scanned()) host.scan();
        if(auto* p=host.findExact(d->plugin);p && stockEffect(*p)) continue;
      }
      PluginInfo plugin;
      if(PluginHost::get().findAddon(d->plugin.key(),plugin)) continue;
      throw std::runtime_error("Check installation or authorisation for "+d->displayName+
        ". Open this project in Classic, then reconnect to the active session.");
    }
  }
}
std::string openForAssistant(State& s,const std::vector<std::string>& sources,bool demo) {
  if(s.dirty || s.session.busy() || s.session.proposal || s.engine.playing())
    return "Stop playback, resolve any preview and save the current work before switching projects.";
  auto before=s.session.id();
  if(demo) {
    startProject(s,true);
  } else {
    if(sources.empty()) return "Choose a project or audio file.";
    auto ext=fs::path(sources.front()).extension().string();
    std::shared_ptr<LiveSet> set;
    ProjectFile file;
    std::string path;
    if(ext==".easypants" || ext==".als") {
      if(sources.size()!=1) return "Choose one project at a time.";
      path=sources.front();
      set=ext==".easypants"?openProject(path,file):loadSet(path);
      preflightDevices(set->master->devices);
      for(auto& track:set->tracks) preflightDevices(track->devices);
      for(auto& track:set->returns) preflightDevices(track->devices);
    } else {
      set=makeProject(false,{});
      set->tracks.clear();
      set->songEnd=0;
      double duration=0;
      for(auto& source:sources) {
        auto p=fs::path(source);
        auto format=p.extension().string();
        for(char& c:format) c=char(std::tolower((unsigned char)c));
        static const std::set<std::string> formats={".wav",".aif",".aiff",".aifc",".flac",".m4a",".mp3",".caf"};
        if(!formats.count(format) || !fs::is_regular_file(fs::symlink_status(p)))
          return "Choose an accessible Easypants project, Live Set, audio file or set of aligned audio stems.";
        std::string reason;
        auto audio=decodeFile(source,&reason);
        if(!audio || !audio->frames() || audio->rate<=0) return "Could not decode "+p.filename().string()+". "+reason;
        double seconds=double(audio->frames())/audio->rate;
        duration+=seconds;
        if(duration>7200) return "Choose at most two hours of combined audio.";
        auto t=makeTrack(*set,TrackType::Audio,p.stem().string());
        auto& clip=t->audioClips.emplace_back();
        clip.t.name=t->name;clip.t.color=t->color;
        clip.t.end=seconds*set->tempo/60;
        clip.t.loopEnd=seconds;clip.fileRate=audio->rate;clip.fileFrames=audio->frames();
        clip.path=source;clip.defaultFadeIn=clip.defaultFadeOut=s.automaticFades;
        set->songEnd=std::max(set->songEnd,clip.t.end);
        set->tracks.push_back(t);
      }
      set->syncLiveToSaved();
    }
    adoptProject(s,path,set,std::move(file),false);
    s.busy.clear();
    if(path.empty() && s.session.id()!=before) {
      s.session.changed();
      if(sources.size()==1) s.assistantSource=sources.front();
    }
  }
  return s.session.id()==before?s.status:"";
}

std::string saveForAssistant(State& s,const std::string& path) {
  if(s.session.busy() || s.session.proposal || !s.edits.empty()) return "Review the proposal and finish editing before saving.";
  if(fs::exists(fs::symlink_status(path))) return "Choose a new name. Existing projects are protected.";
  if(s.set->nativeProject) {
    if(fs::path(path).extension()!=".easypants") return "Use a new .easypants project name.";
    return saveNative(s,path)?"":s.notification;
  }
  if(fs::path(path).extension()!=".als") return "Save this Live Set to a new .als file.";
  if(!s.engine.flushPluginEdits()) return "Could not commit plug-in edits. Your changes remain open.";
  SaveReport rep;
  std::string why;
  if(!saveEditableCopy(*s.set,path,s.runningStates(),rep,why)) return why;
  if(!rep.notSaved.empty()) return "Some edits could not be saved to this Live Set. The copy is incomplete.";
  savedSetCopy(s,path);
  return {};
}

// Project work must also run when the Metal window is hidden or minimised.
static void processProject(State& s) {
  if (s.deferredMove) { auto edit = std::move(s.deferredMove); s.deferredMove = {}; edit(); }
  if (s.openDialog) {
    s.openDialog = false;
    auto path = openFileDialog("Open Project or Live Set", {"easypants","als"});
    if (!path.empty()) s.pendingOpen = path;
  }
  if (s.requestBlank || s.requestDemo) {
    if(confirmDiscard(s)) startProject(s,s.requestDemo);
    s.requestBlank=s.requestDemo=false;
  }
  if(s.saveDialog) {s.saveDialog=false;saveCurrent(s,s.saveAs);s.saveAs=false;}
  if(s.recoverDialog) {
    s.recoverDialog=false;
    auto path=openFileDialog("Recover a Draft",{"easypants"},(fs::path(dataDir())/"Recovery").string());
    if(!path.empty() && confirmDiscard(s)) doOpen(s,path,true);
  }
  if(s.exportDialog) {
    s.exportDialog=false;
    auto p=saveFileDialog("Export Stereo WAV",s.title()+(s.exportLoop?" loop.wav":".wav"),"");
    if(!p.empty()) {
      if(fs::path(p).extension()!=".wav") p+=".wav";
      exportCurrent(s,p,s.exportLoop);
    }
  }
  if(s.scanRequested) {
    s.scanRequested=false;
    auto& host=PluginHost::get();
    auto picked=std::move(s.requestedBundles);
    s.requestedBundles.clear();
    host.scan([&](const std::string& label){s.busy=label;},picked);
    if(!picked.empty() && std::any_of(host.pending().begin(),host.pending().end(),[&](auto& entry){return picked.contains(entry.path);}))
      s.notify("This plug-in could not be loaded. Try again in Plugin Manager after checking its licence.");
    s.busy.clear();
    s.message("Found "+std::to_string(PluginHost::get().list().size())+" plug-ins");
  }

  // ---- pending open: draw one "Loading" frame first, then load (plugins load on this thread)
  if (!s.pendingOpen.empty()) {
    if (s.loadFrames++ >= 1) {
      std::string p = s.pendingOpen;
      s.pendingOpen.clear();
      s.loadFrames = 0;
      if (confirmDiscard(s)) doOpen(s, p);
      s.busy.clear();
    } else {
      s.busy = "Loading " + fs::path(s.pendingOpen).filename().string() + " (plugins load now)...";
    }
  }
  // ---- queued structural edits (audio paused while they apply)
  if (!s.edits.empty() && s.song()) {
    auto edits = std::move(s.edits);
    s.edits.clear();
    s.engine.rebuild([&](const std::string& m) { s.busy = m; }, [&] { for (auto& e : edits) e(); });
    s.busy.clear();
  }
  if (s.importAt) {
    auto at = s.importAt;
    s.importAt.reset();
    if (s.pendingOpen.empty() && s.song() && !s.session.busy()) {
      auto path = openFileDialog("Import on a new track at the captured playhead", {"wav", "aif", "aiff", "flac", "mp3", "m4a"});
      if (!path.empty()) importSound(s,path,at);
    }
  }
  // Classic's ImGui clock stops when only Studio is open.
  if(!s.checking) recoveryTick(s,std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

void App::frame() {
  State& s = d->s;
  ImGuiIO& io = ImGui::GetIO();
  runPluginTests(s);
  // developer: open every plugin editor on the selected track (and its racks), report state
  if (s.openEditorsAt > 0 && s.song() && ++s.openEditorsAt == 30) {
    Song* sg = s.song();
    if (s.selTrack >= 0 && s.selTrack < int(sg->tracks.size())) {
      std::function<void(const std::vector<DevicePtr>&, Processor*)> walk = [&](const std::vector<DevicePtr>& devs, Processor* root) {
        for (auto& d : devs) {
          Processor* p = root ? root->find(d.get()) : nullptr;
          if (!p) for (auto& c : sg->tracks[size_t(s.selTrack)]->chain) if (c && (p = c->find(d.get()))) break;
          if (auto* pp = dynamic_cast<PluginProcessor*>(p)) pp->plugin().openEditor(d->displayName);
          for (auto& ch : d->chains) walk(ch->devices, p);
        }
      };
      walk(s.track(s.selTrack)->devices, nullptr);
    }
  }
  if (s.openEditorsAt == 600 && s.song()) {
    Song* sg = s.song();
    std::function<void(const std::vector<DevicePtr>&)> report = [&](const std::vector<DevicePtr>& devs) {
      for (auto& d : devs) {
        for (auto& c : sg->tracks[size_t(s.selTrack)]->chain)
          if (Processor* p = c ? c->find(d.get()) : nullptr)
            if (auto* pp = dynamic_cast<PluginProcessor*>(p))
              std::printf("EDITOR %-32s %s\n", d->displayName.c_str(), pp->plugin().editorOpen() ? "open" : "NOT open");
        for (auto& ch : d->chains) report(ch->devices);
      }
    };
    report(s.track(s.selTrack)->devices);
    std::fflush(stdout);
  }

  // ---- shortcuts
  bool typing = io.WantTextInput;
  if (!typing && ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
    if (s.engine.playing()) s.engine.stop(); else s.engine.play();
  }
  bool cmd = io.KeySuper || io.KeyCtrl;
  if (s.session.owns("mixer") && !ImGui::IsMouseDown(0)) s.session.finish("mixer", true);
  if (s.session.owns("plugin")) {
    if(ImGui::IsKeyPressed(ImGuiKey_Escape,false)) s.session.finish("plugin",false);
    else if(!ImGui::IsMouseDown(0) && !typing) s.session.finish("plugin",true);
  }
  if (!typing && s.song() && ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)) editorKeys(s);
  if (!typing && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) s.show(s.panel == Panel::Mixer ? Panel::Devices : Panel::Mixer);
  if (!typing && cmd && ImGui::IsKeyPressed(ImGuiKey_T, false) && s.set) addTrack(s,io.KeyShift);
  if (!typing && ImGui::IsKeyPressed(ImGuiKey_Home, false)) s.engine.locate(0);

  // ---- menu
  if (ImGui::BeginMainMenuBar()) {
    if (ImGui::BeginMenu("File")) {
      if (ImGui::MenuItem("New Project","Cmd+N")) s.requestBlank=true;
      if (ImGui::MenuItem("Open Night Ferry Demo")) s.requestDemo=true;
      if (ImGui::MenuItem("Open Project or Live Set...", "Cmd+O")) s.openDialog=true;
      if (ImGui::MenuItem("Recover Draft...")) s.recoverDialog=true;
      if (ImGui::MenuItem("Import Audio...", "Cmd+I", false, s.set != nullptr)) s.importAt=s.engine.beat();
      ImGui::Separator();
      if (ImGui::MenuItem(s.set && s.set->nativeProject?"Save Project":"Save Live Set As...", "Cmd+S", false, s.set != nullptr)) s.saveDialog=true;
      if (s.set && s.set->nativeProject && ImGui::MenuItem("Save Project As...", "Shift+Cmd+S")) s.saveDialog=s.saveAs=true;
      if (ImGui::MenuItem("Export Song as WAV...", "Shift+Cmd+R",false,s.song()!=nullptr)) {s.exportDialog=true;s.exportLoop=false;}
      if (ImGui::MenuItem("Export Loop as WAV...",nullptr,false,s.song()!=nullptr)) s.exportDialog=s.exportLoop=true;
      ImGui::Separator();
      if (ImGui::MenuItem("Quit", "Cmd+Q") && confirmQuit()) quit_ = true;
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
      editorMenu(s);
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Create")) {
      if (ImGui::MenuItem("Audio Track","Cmd+T",false,s.set!=nullptr)) addTrack(s,false);
      if (ImGui::MenuItem("MIDI Track","Shift+Cmd+T",false,s.set && s.set->nativeProject)) addTrack(s,true);
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
      if (ImGui::MenuItem("Region Editor","E")) s.show(Panel::Editor);
      if (ImGui::MenuItem("Constellation","Cmd+2")) s.openConstellation = true;
      if (ImGui::MenuItem("Connect AI...")) s.connectAI();
      if (ImGui::MenuItem("Connect Assistants...")) s.openConstellation=s.openAssistants=true;
      ImGui::MenuItem("Browser", nullptr, &s.showBrowser);
      if (ImGui::MenuItem("Mixer / Devices", "Tab")) s.show(s.panel == Panel::Mixer ? Panel::Devices : Panel::Mixer);
      ImGui::MenuItem("Plugin Manager", nullptr, &s.showPluginManager);
      ImGui::MenuItem("Log", nullptr, &s.showLog);

      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Options")) {
      if (ImGui::MenuItem("Audio Settings...")) s.showAudio = true;
      if (ImGui::MenuItem("Refresh Plug-in List")) s.scanRequested=s.showPluginManager=true;
      ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
      if (ImGui::MenuItem("About Easypants")) s.showAbout = true;
      ImGui::EndMenu();
    }
    ImGui::TextDisabled("   %s%s", s.title().c_str(),
                        s.dirty ? "  (edited)" : "");
    ImGui::EndMainMenuBar();
  }

  // ---- main window
  const ImGuiViewport* vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 4));
  ImGui::Begin("##main", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
  ImGui::PopStyleVar();
  drawTransport(s);
  ImGui::Separator();
  float statusH = ImGui::GetFrameHeightWithSpacing() + 6;
  ImVec2 avail = ImGui::GetContentRegionAvail();
  float browserW = s.showBrowser ? (avail.x<1090?210.f:236.f) : 0.f;
  if (s.showBrowser) {
    ImGui::BeginChild("browser", ImVec2(browserW, avail.y - statusH), ImGuiChildFlags_Borders);
    drawBrowser(s);
    ImGui::EndChild();
    ImGui::SameLine();
  }
  ImGui::BeginGroup();
  drawEditBar(s);
  ImVec2 area = ImGui::GetContentRegionAvail();
  area.y -= statusH;
  float bottomH = std::clamp(s.bottomHeight, s.panel==Panel::Editor ? 215.f : 120.f, std::max(215.f,area.y-120.f));
  if(s.fitSong && s.panel==Panel::Mixer) bottomH=s.bottomHeight=std::clamp(area.y*.37f,194.f,282.f);
  ImVec2 arrPos = ImGui::GetCursorScreenPos();
  ImVec2 arrSize(area.x, area.y - bottomH - 6);
  ImGui::BeginChild("arrangement", arrSize, ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  drawArrangement(s, ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  // splitter
  ImGui::InvisibleButton("##split", ImVec2(area.x, 6));
  if (ImGui::IsItemActive()) s.bottomHeight -= io.MouseDelta.y;
  if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  ImGui::GetWindowDrawList()->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), IM_COL32(20, 20, 22, 255));
  (void)arrPos;
  ImGui::BeginChild("bottom", ImVec2(area.x, bottomH), ImGuiChildFlags_Borders);
  if (ImGui::BeginTabBar("bottomtabs")) {
    auto tab = [&](const char* title,Panel panel,void (*draw)(State&)) {
      auto flags = s.switchPanel && s.panel==panel ? ImGuiTabItemFlags_SetSelected : 0;
      if (ImGui::BeginTabItem(title,nullptr,flags)) {
        if (!s.switchPanel && s.panel!=panel) {
          s.panel=panel;
          s.editor.piano = panel==Panel::Editor;
        }
        draw(s);
        ImGui::EndTabItem();
      }
    };
    tab("Devices",Panel::Devices,drawDevices);
    tab("Mixer",Panel::Mixer,drawMixer);
    tab("Region Editor",Panel::Editor,drawEditor);
    s.switchPanel = false;
    ImGui::EndTabBar();
  }
  ImGui::EndChild();
  ImGui::EndGroup();
  // status bar
  ImGui::Separator();
  if (!s.busy.empty()) ImGui::TextColored(ImVec4(1, 0.75f, 0.3f, 1), "%s", s.busy.c_str());
  else if (ImGui::GetTime() < s.statusUntil) ImGui::TextUnformatted(s.status.c_str());
  else ImGui::TextDisabled("Double-click a region to edit   /   Option-drag to copy   /   Cmd-scroll to zoom   /   Shift-drag ruler to loop   /   Cmd+2 Constellation");
  ImGui::End();

  // busy overlay
  if (!s.busy.empty()) {
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), 0, ImVec2(0.5f, 0.5f));
    ImGui::Begin("##busy", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs);
    ImGui::Text("%s", s.busy.c_str());
    ImGui::End();
  }
  drawPluginManager(s);
  drawLog(s);
  drawAudioSettings(s);
  if (s.showDemo) ImGui::ShowDemoWindow(&s.showDemo);
  if (s.showAbout) {
    ImGui::Begin("About Easypants", &s.showAbout, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::Text("Easypants " EP_VERSION "   /   Early preview");
    ImGui::TextDisabled("One project. Two windows. Classic (Cmd+1) and Constellation (Cmd+2).");
    ImGui::TextDisabled("Orbit instruments   /   AU, VST3 and CLAP");
    ImGui::TextDisabled("Native projects include audio. Imported Live Sets save as copies.");
    ImGui::End();
  }
}

}  // namespace tgp::ui
