#include "model/starter.h"

namespace tgp {
TrackPtr makeTrack(const LiveSet& set, TrackType type, const std::string& name) {
  auto t = std::make_shared<Track>();
  t->type=type;
  t->name=name;
  t->id=type==TrackType::Master ? 0 : 100000+int(set.tracks.size());
  while(set.findTrack(t->id)) ++t->id;
  t->color=int((set.tracks.size()*5+7)%42);
  t->output=type==TrackType::Master ? "AudioOut/External" : "AudioOut/Master";
  auto mk=[](const char* path,double v,double lo,double hi,ParamKind kind=ParamKind::Float) {
    auto p=std::make_shared<Param>();
    p->path=path;p->name=path;p->value=p->loaded=v;p->min=lo;p->max=hi;p->kind=kind;p->reset();
    return p;
  };
  auto& m=t->mixer;
  m.volume=mk("Mixer/Volume",1,.0003162,1.99526);
  m.pan=mk("Mixer/Pan",0,-1,1);
  m.speaker=mk("Mixer/Speaker",1,0,1,ParamKind::Bool);
  m.solo=mk("Mixer/Solo",0,0,1,ParamKind::Bool);
  if(type==TrackType::Master) m.tempo=mk("Mixer/Tempo",set.tempo,20,999);
  for(size_t r=0;r<set.returns.size() && type!=TrackType::Master;++r) {
    auto sp=mk("Mixer/Send",.0003162,.0003162,1);
    sp->name=std::string(1,char('A'+r));
    m.sends.push_back(sp);
  }
  return t;
}

std::shared_ptr<LiveSet> makeProject(bool demo, const std::string& percussion) {
  auto s=std::make_shared<LiveSet>();
  s->creator="Easypants";s->nativeProject=true;
  s->tempo=120;s->loopLength=32;s->songEnd=32;s->loopOn=demo;
  s->master=makeTrack(*s,TrackType::Master,"Master");
  auto instrument=[&](const char* name,int color,Voice voice,double db,double pan) {
    auto track=makeTrack(*s,TrackType::Midi,name);
    track->color=color;
    track->mixer.volume->value=dbToAmp(db);
    track->mixer.pan->value=pan;
    track->devices.push_back(orbitDevice(voice));
    s->tracks.push_back(track);
    return track;
  };
  if(!demo) {
    instrument("Keys",7,Voice::Keys,-3,0);
    instrument("Drums",0,Voice::Kit,-3,0);
    s->tracks.push_back(makeTrack(*s,TrackType::Audio,"Audio"));
    s->syncLiveToSaved();
    return s;
  }

  // Night Ferry, an original eight-bar sketch in E minor. Leave room around
  // the backbeat, with progressively lighter pickups into the turnaround.
  s->locators={{0,"Night Ferry"},{16,"Lift"}};
  auto kick=instrument("Kick",0,Voice::Kit,-2,0);
  auto clap=instrument("Clap",29,Voice::Kit,-3,-.08);
  auto hats=instrument("Hats",3,Voice::Kit,-4,.22);
  auto bass=instrument("Bass",7,Voice::Bass,-1,0);
  auto keys=instrument("Keys",21,Voice::Keys,-3,-.2);
  auto lead=instrument("Glass",11,Voice::Pluck,-2,.12);
  auto pad=instrument("Drift",10,Voice::Pad,-4,-.12);
  const int roots[]={40,40,36,36,43,43,38,38};
  const int chords[][4]={{55,59,62,66},{55,59,62,64},{54,59,62,69},{54,57,60,64}};
  for(int half=0;half<2;++half) {
    auto phrase=[&](TrackPtr t,const char* label) -> MidiClip& {
      auto& c=t->midiClips.emplace_back();
      c.t.name=label;c.t.color=t->color;c.t.start=half*16;c.t.end=c.t.start+16;
      c.t.loopEnd=16;
      return c;
    };
    auto& pulse=phrase(kick,"Pulse");
    auto& back=phrase(clap,"Backbeat");
    auto& time=phrase(hats,"Skip");
    auto& low=phrase(bass,"Undercurrent");
    auto& chord=phrase(keys,"After hours");
    auto& hook=phrase(lead,half?"Answer":"Call");
    auto& air=phrase(pad,"Horizon");
    for(int bar=0;bar<4;++bar) {
      int i=half*4+bar;
      auto note=[bar](MidiClip& c,double beat,int key,int vel,double duration=.12) {
        c.notes.push_back({4*bar+beat,duration,key,float(vel),64,1,true,int64_t(c.notes.size()+1)});
      };
      for(int b=0;b<4;++b) {
        if(i!=7 || b!=3) note(pulse,b,36,b==0?121:114,.45);
        if(b%2) note(back,b+.009,39,b==1?92:96);
        note(time,b+.502,46,b%2?79:71);
        if((i+b)%3) note(time,b+.778,42,42+(b%2)*13);
        if(i>3 && b%2==0) note(time,b+.266,42,41);
      }
      if(i==3 || i==7) note(back,3.754,38,54);
      int root=roots[i];
      note(low,.48,root,112,.41);
      note(low,1.25,root,89,.2);
      note(low,1.53,root+12,82,.21);
      note(low,2.48,root,108,.42);
      if(i!=7) note(low,bar%2?3.27:3.51,bar%2?roots[i+1]+7:root,98,.32);
      auto& pitches=chords[i/2];
      for(int k:pitches) {
        note(chord,.02,k,80,.67);
        note(chord,1.78,k,bar%2?71:56,.32);
        note(chord,2.52,k,75,.62);
        if(!(i%2)) note(air,0,k,56,7.3);
      }
      if(i%2==0) {
        note(hook,.75,pitches[2]+12,84,.32);
        note(hook,1.52,pitches[1]+12,74,.24);
        note(hook,2.26,pitches[0]+12,91,.36);
        note(hook,3.52,pitches[1]+12,61,.23);
      } else {
        note(hook,1.27,pitches[3]+12,70,.24);
        note(hook,1.77,pitches[2]+12,83,.46);
        if(half) note(hook,2.51,pitches[0]+12,64,.21);
      }
    }
  }
  if(!percussion.empty()) {
    auto t=makeTrack(*s,TrackType::Audio,"Shaker");t->color=6;
    for(int i=0;i<2;++i) {
      auto& c=t->audioClips.emplace_back();
      c.path=percussion;c.t.start=i*16;c.t.end=c.t.start+16;c.t.loopEnd=8;
      c.t.name="Sand";c.t.color=t->color;c.fileRate=48000;c.fileFrames=384000;
      c.sourceBpm=s->tempo;
    }
    s->tracks.push_back(t);
  }
  s->syncLiveToSaved();
  return s;
}
}
