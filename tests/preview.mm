#import <Foundation/Foundation.h>
#include "engine/engine.h"
#include "io/project.h"
#include "io/paths.h"
#include "io/audio_file.h"
#include "dr_wav.h"
#include "model/starter.h"
#include "plugins/plugin.h"
#include "../plugins/dynamic-eq-pro/params.h"
#include <atomic>
#include <cstring>
#include <future>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace fs=std::filesystem;
using namespace tgp;
namespace tgp {
std::vector<PluginInfo> vst3Classes(const std::string&,std::string&);
}
namespace eq=easypants::dynamic_eq;
static int checks=0;
static void check(bool ok,const char* name) {
  if(!ok) throw std::runtime_error(name);
  std::printf("PASS %s\n",name);
  ++checks;
}
static std::vector<float> render(Engine& engine) {
  std::vector<float> l,r;
  std::string error;
  check(engine.renderToBuffers(0,32,l,r,error) && l.size()==768000 && r.size()==l.size(),"eight bars of stereo at 48 kHz");
  double rms=0,peak=0,side=0;
  for(size_t i=0;i<l.size();++i) {
    rms+=l[i]*l[i]+r[i]*r[i];side+=std::abs(l[i]-r[i]);
    peak=std::max<double>(peak,std::max(std::abs(l[i]),std::abs(r[i])));
  }
  rms=std::sqrt(rms/l.size()/2);
  std::printf("Peak %.2f dBFS, RMS %.2f dBFS, mean absolute side %.4f\n",ampToDb(peak),ampToDb(rms),side/l.size());
  check(std::isfinite(rms) && rms>.055 && peak<.96 && side/l.size()>.002,"audible stereo signal with headroom");
  l.insert(l.end(),r.begin(),r.end());return l;
}
static void checkAddon(const std::string& file,const fs::path& temp,const char* example) {
  std::string err;
  auto list=vst3Classes(file,err);
  check(list.size()==1 && list[0].name=="Dynamic EQ Pro" && list[0].category=="effect","recognise the packaged EQ");
  auto& host=PluginHost::get();
  auto plugin=host.create(list.front(),err);
  check(plugin && plugin->prepare(48000,256,err) && plugin->numParams()==eq::kParams &&
        !plugin->latency() && !host.scanned(),"host the actual effect without scanning the user's library");
  for(int i=0;i<eq::kParams;++i) if(plugin->paramId(i)!=unsigned(i)) throw std::runtime_error("changed EQ parameter IDs");
  TransportInfo ti;
  ti.playing=true;ti.blockSize=256;
  auto level=[&] {
    double in=0,out=0;
    for(int k=0;k<96;++k) {
      float l[256],r[256];
      for(int j=0;j<256;++j) {
        l[j]=r[j]=float(.1*std::sin(2*M_PI*(ti.songSample+j)/48.));
        if(k>=72) in+=l[j]*l[j];
      }
      plugin->process(ti,l,r,256,nullptr,0);
      ti.songSample+=256;
      for(int j=0;j<256;++j) {
        if(!std::isfinite(l[j]) || l[j]!=r[j]) throw std::runtime_error("EQ stereo signal");
        if(k>=72) out+=l[j]*l[j];
      }
    }
    return 10*std::log10(out/in);
  };
  check(std::abs(level())<.001,"default EQ is transparent");
  plugin->setParamValue(eq::Enabled,1);
  plugin->setParamValue(eq::StaticGain,float(eq::toNormalized(eq::StaticGain,6)));
  double measured=level();
  check(std::abs(measured-6)<.01,"host control produces +6 dB at 1 kHz");
  auto band=eq::Core::Band{};
  band.staticDb=6;band.dynamicRangeDb=-9;band.enabled=true;
  eq::Core response;
  response.prepare(48000);
  response.setBand(0,band);
  check(std::abs(response.responseDb(0,1000)-measured)<.01 && std::abs(response.responseDb(0,1000,true)+3)<.01,
        "EQ plot matches measured gain and configured dynamic range");
  auto doc=makeProject(true);
  doc->master->devices.push_back(deviceForPlugin(list.front()));
  auto path=(temp/"With EQ.easypants").string();
  ProjectFile ticket;
  auto state=[&](const Device&,auto& a,auto& b){return plugin->getState(a,b);};
  check(writeProject(*doc,path,state,ticket,err),"save real EQ state in a native project");
  auto d=openProject(path,ticket)->master->devices.at(0);
  plugin=host.create(list.front(),err);
  check(plugin && d->plugin.key()==list.front().key() && !d->state.empty() &&
        plugin->setState(d->state,d->state2,err) && plugin->prepare(48000,256,err) &&
        std::abs(plugin->paramValue(eq::StaticGain)-.6)<.0001 && std::abs(level()-6)<.01,
        "recreated EQ restores both control and measured gain");
  if(example) {
    plugin->setParamValue(eq::DynamicRange,float(eq::toNormalized(eq::DynamicRange,-9)));
    level();
    ProjectFile separate;
    check(writeProject(*doc,example,state,separate,err),"portable EQ demo");
  }
  // Two parameters always move together. A state request made during a
  // render must see a whole block, never one value from each side.
  auto process=[&](float v) {
    float l[256]{},r[256]{};
    for(int band:{0,1}) plugin->setParamFromAudio(eq::kPerBand*band+eq::StaticGain,v,0);
    plugin->process(ti,l,r,256,nullptr,0);ti.songSample+=256;
  };
  process(.5f);
  auto render=std::async(std::launch::async,[&] {
    for(int i=0;i<2400;++i) process(i%2?.6f:.4f);
  });
  int snapshots=0;
  do {
    std::vector<uint8_t> a,b;
    if(!plugin->getState(a,b) || a.size()!=4+eq::kParams*sizeof(double) ||
       std::memcmp(a.data()+4+eq::StaticGain*sizeof(double),a.data()+4+(eq::kPerBand+eq::StaticGain)*sizeof(double),sizeof(double)))
      throw std::runtime_error("inconsistent EQ state while rendering");
    ++snapshots;
  } while(render.wait_for(std::chrono::microseconds(25))!=std::future_status::ready);
  render.get();
  check(snapshots>0,"concurrent host snapshots keep parameter pairs together");
}
int main(int argc,char** argv) {
  @autoreleasepool {
    if(argc<2) return 2;
    fs::path temp=fs::temp_directory_path()/NSUUID.UUID.UUIDString.UTF8String;
    try {
      fs::create_directory(temp);
      setenv("TGP_DATA",(temp/"Profile").c_str(),1);
      setenv("TGP_PLUGIN_TEST_ROOT",(temp/"Plugins").c_str(),1);
      if((argc==3||argc==4) && std::string(argv[1])=="--eq") {
        checkAddon(argv[2],temp,argc==4?argv[3]:nullptr);
        fs::remove_all(temp);
        return 0;
      }
      auto src=temp/"Shader test.wav";
      fs::copy_file(argv[1],src);
      auto project=makeProject(true,src.string());
      Engine engine;
      std::string error;
      auto old=temp/"Easy Pants", current=temp/"Easypants";
      fs::create_directories(old/"Recovery");
      std::ofstream(old/"plugin-cache-VST3.tsv")<<"cache";
      ProjectFile draft;
      check(writeProject(*project,(old/"Recovery"/"Draft.easypants").string(),{},draft,error),"legacy recovery fixture");
      check(applicationDataDir(temp.string(),error)==current.string() && error.empty() &&
        fs::exists(current/"plugin-cache-VST3.tsv") && !fs::exists(old) &&
        openProject((current/"Recovery"/"Draft.easypants").string(),draft)->tracks.size()==8,"move old settings and recover a draft");
      fs::create_directory(old);
      std::ofstream(old/"keep")<<"preserve";
      check(applicationDataDir(temp.string(),error)==current.string() && !error.empty() && fs::exists(old/"keep"),
        "do not merge or replace existing data folders");
      auto foreign=temp/"Example.als",renamed=temp/"Renamed.als";
      std::ofstream(foreign)<<std::string(65536,'x');
      auto sourceId=externalProjectId(foreign.string());
      fs::rename(foreign,renamed);
      check(sourceId.size()==36 && sourceId==externalProjectId(renamed.string()) && externalProjectId(foreign.string()).empty(),
            "foreign project identity survives a rename without storing a path");
      std::ofstream(renamed,std::ios::app)<<"a";
      check(sourceId!=externalProjectId(renamed.string()),"different foreign document receives a new identity");
      check(engine.load(project,{},error) && !PluginHost::get().scanned(),"no plug-in discovery during startup");
      auto before=render(engine);
      check(render(engine)==before,"instrument reset is deterministic");
      engine.audition(3,52,91);
      check(render(engine)==before,"pending audition never enters export");
      engine.audition(3,52,91);
      float auditionL[512]{},auditionR[512]{};
      engine.audioCallback(auditionL,auditionR,512);
      auto& bass=*engine.song()->tracks[3];
      check(!engine.playing() && engine.sample()==0 && bass.auditionKey==52 &&
        *std::max_element(auditionL,auditionL+512)>.001,"audition through instrument and mixer without transport");
      for(int k=0;k<25;++k) engine.audioCallback(auditionL,auditionR,512);
      check(bass.auditionKey==-1 && engine.sample()==0,"audition sends a timed note-off");
      engine.audition(3,60,80);engine.audioCallback(auditionL,auditionR,512);engine.play();engine.audioCallback(auditionL,auditionR,512);
      check(bass.auditionKey==-1,"playing releases an audition voice");
      engine.stop();engine.locate(0);
      check(!engine.renderToFile((temp/"missing"/"export.wav").string(),0,1,error) && !error.empty(),"reject unwritable export");
      check(!engine.renderToFile((temp/"empty.wav").string(),1,1,error) && !fs::exists(temp/"empty.wav"),"refuse empty export");
      auto invalid=(temp/"Invalid.wav").string();
      drwav w;
      drwav_data_format fmt{drwav_container_riff,DR_WAVE_FORMAT_IEEE_FLOAT,1,48000,32};
      float broken[]={0,std::numeric_limits<float>::quiet_NaN()};
      if(!drwav_init_file_write(&w,invalid.c_str(),&fmt,nullptr)) throw std::runtime_error("Could not create test WAV");
      drwav_write_pcm_frames(&w,2,broken); drwav_uninit(&w);
      check(!decodeFile(invalid,&error) && error.find("floating-point")!=std::string::npos,"reject invalid audio samples");
      engine.locate(10);engine.play();
      check(!engine.renderToFile((temp/"abort.wav").string(),0,4,error,[](float){throw std::runtime_error("abort");})
             && engine.beat()==10 && engine.playing(),"restore live transport after interrupted export");
      engine.stop();
      if(argc>2 && !fs::exists(argv[2])) check(engine.renderToFile(argv[2],0,32,error),"export WAV");
      ProjectFile first,other;
      auto path=temp/"Night Ferry 🎧.easypants";
      project->tracks.back()->audioClips[0].curveIn=-.35;
      check(writeProject(*project,path.string(),{},first,error),"save a new project");
      auto identity=first.projectId;
      ProjectFile child=first;
      auto as=temp/"Copy.easypants";
      check(writeProject(*project,as.string(),{},child,error) && child.projectId!=identity &&
        child.lineage==identity && !identity.empty(),"Save As assigns a fresh identity but keeps evidence lineage");
      auto legacy=(as/"Project.plist").string();
      NSMutableDictionary* doc=[NSMutableDictionary dictionaryWithContentsOfFile:@(legacy.c_str())];
      [doc removeObjectForKey:@"projectId"];[doc removeObjectForKey:@"lineage"];
      doc[@"format"]=@"Easy Pants";
      check([doc writeToFile:@(legacy.c_str()) atomically:YES] && openProject(as.string(),child) &&
        child.projectId==child.revision && child.lineage==child.revision,"upgrade a 0.2 project by its stable revision");
      check(std::distance(fs::directory_iterator(path/"Media"),fs::directory_iterator())==1,"shared media collected once");
      check(!writeProject(*project,path.string(),{},other,error),"Save As cannot overwrite");
      openProject(path.string(),other);
      auto shape=openProject(path.string(),other)->tracks.back()->audioClips[0];
      check(shape.curveIn==-.35 && shape.sourceBpm==120,"fade shape and original tempo survive reopen");
      project->tracks.back()->audioClips[0].curveIn=0;
      project->tracks.at(1)->mixer.pan->value=.28;
      check(writeProject(*project,path.string(),{},first,error),"Save the same project");
      check(!writeProject(*project,path.string(),{},other,error),"reject stale writer");
      check(openProject(path.string(),other)->tracks.at(1)->mixer.pan->value==.28,"correct pan on disk");
      project->tracks.at(1)->mixer.pan->value=-.08;
      check(writeProject(*project,path.string(),{},first,error),"resave after stale writer");
      fs::remove(src);
      check(writeProject(*project,path.string(),{},first,error),"update works after imported file disappears");
      auto added=makeProject(true,src.string())->tracks.back()->audioClips[0];
      auto& clips=project->tracks.back()->audioClips;
      added.t.start=32;added.t.end=48;
      clips.push_back(added);
      check(!writeProject(*project,path.string(),{},first,error),"a new import at a reused path cannot substitute an old recording");
      fs::copy_file(argv[1],src);
      check(writeProject(*project,path.string(),{},first,error) &&
            first.media.at(clips[0].sourceId)!=first.media.at(clips.back().sourceId),"new import at same path collects new audio");
      clips.pop_back();
      check(writeProject(*project,path.string(),{},first,error),"restore original project");
      project->tracks.at(0)->mixer.pan->value=8;
      check(!writeProject(*project,path.string(),{},first,error),"refuse invalid edit without damaging saved version");
      fs::remove(src);
      auto moved=temp/"Moved.e asy.easypants";fs::rename(path,moved);
      auto copy=openProject(moved.string(),other);
      check(other.projectId==identity && other.lineage==identity,"save and move preserve project identity");
      check(copy->tracks.size()==8 && copy->loopOn && copy->tracks.back()->audioClips[0].path.find(moved.string())==0,"reopen after moving project and deleting source");
      check(engine.load(copy,{},error) && render(engine)==before,"render matches both channels sample for sample");
      auto media=fs::path(copy->tracks.back()->audioClips.front().path);
      fs::rename(media,src);
      auto bad=[&] {
        try {openProject(moved.string(),other);} catch(const std::exception&) {return true;}
        return false;
      };
      check(bad(),"reject a missing file");
      fs::create_symlink(src,media);
      check(bad(),"reject a symlink outside the project");
      fs::remove(media);fs::rename(src,media);
      auto missing=makeProject(true,(temp/"Missing.wav").string());
      check(engine.load(missing,{},error) && !engine.renderToFile((temp/"incomplete.wav").string(),0,4,error) &&
            !fs::exists(temp/"incomplete.wav"),"refuse to export with failed media");
      auto blank=makeProject(false);
      auto fx=PluginInfo{};
      fx.format="VST3";fx.vst3Uid[0]=42;fx.name="Test";
      auto dev=deviceForPlugin(fx);
      dev->state={12,0,255};dev->state2={22};
      blank->master->devices.push_back(dev);
      auto simple=(temp/"New.easypants").string();
      check(writeProject(*blank,simple,{},first,error),"save blank project without a template");
      auto after=openProject(simple,other);
      auto d=after->master->devices.at(0);
      check(after->usesPlugins && dev->state==d->state && dev->state2==d->state2 && dev->plugin.key()==d->plugin.key(),"preserve plug-in identity and raw state");
      fs::remove_all(temp);
      std::printf("PASS %d preview checks\n",checks);
      return 0;
    } catch(const std::exception& e) {
      std::fprintf(stderr,"FAIL %s\n",e.what());
      fs::remove_all(temp);return 1;
    }
  }
}
