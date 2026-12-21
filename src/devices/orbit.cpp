// Orbit is the small self-contained instrument used in new Easypants projects.
// All oscillators, drums and effects are synthesized here. No sample search.
#include "devices/orbit.h"
#include <algorithm>
#include <cmath>

namespace tgp {
const char* patchName(Voice voice) {
  static const char* names[] = {"Velvet keys","Sub bass","Glass pluck","Drift pad","Pocket kit"};
  return names[std::clamp(int(voice),0,int(Voice::Count)-1)];
}

DevicePtr orbitDevice(Voice voice) {
  auto d=std::make_shared<Device>();
  d->kind=DeviceKind::Native;
  d->className="EasyPantsOrbit";
  d->displayName="Orbit";
  d->isInstrument=true;
  auto param=[](std::string name,double init,double max=1,ParamKind kind=ParamKind::Float) {
    auto p=std::make_shared<Param>();
    p->name=p->path=std::move(name);
    p->value=p->loaded=init;
    p->max=max;
    p->kind=kind;
    p->reset();
    return p;
  };
  d->on=param("On",1,1,ParamKind::Bool);
  d->params={param("Voice",int(voice),int(Voice::Count)-1,ParamKind::Enum),
             param("Tone",voice==Voice::Bass?.38:.58),
             param("Decay",voice==Voice::Pad?.85:.48),
             param("Echo",voice==Voice::Pluck?.38:voice==Voice::Keys?.17:voice==Voice::Pad?.24:0.)};
  return d;
}

namespace {
constexpr double tau=6.283185307179586;
struct Note {
  int key=-1;
  double time=0,freq=0;
  float amplitude=0, release=1, pan=0;
  bool held=true;
};
class Orbit final : public Processor {
  std::array<Note,24> notes;
  std::vector<float> left,right;
  size_t write=0;
  uint32_t seed=23;
  float previous=0;
  float noise() {
    seed=seed*1664525u+1013904223u;
    return float(seed>>8)/8388608.f-1.f;
  }
  void receive(const MidiEvent& event,Voice voice) {
    auto command=event.status&0xf0;
    if(command==0xb0 && (event.data1==120 || event.data1==123)) {
      for(auto& n:notes) n.held=false;
    } else if(command==0x80 || (command==0x90 && !event.data2)) {
      if(voice!=Voice::Kit) for(auto& n:notes) if(n.key==event.data1) n.held=false;
    } else if(command==0x90) {
      auto slot=notes.begin();
      for(auto it=notes.begin();it!=notes.end();++it) {
        if(it->key<0) {slot=it;break;}
        if(it->time>slot->time) slot=it;
      }
      int key=event.data1;
      if(voice==Voice::Kit && key==42) for(auto& note:notes) if(note.key==46) note.held=false;
      *slot={key,0,440.*std::exp2((key-69)/12.),event.data2/127.f,1,
             voice==Voice::Bass || voice==Voice::Kit ? 0.f:float((key*7)%11-5)*.038f,true};
    }
  }
 public:
  bool instrument() const override { return true; }
  double tailSeconds() const override { return 3; }
  void prepare(double rate, int) override {
    left.resize(size_t(rate*1.2)+2);
    right.resize(left.size());
    reset();
  }
  void reset() override {
    notes={};write=0;seed=23;previous=0;
    std::fill(left.begin(),left.end(),0);
    std::fill(right.begin(),right.end(),0);
  }
  void process(const TransportInfo& ti,float* L,float* R,int frames,const MidiEvent* events,int count) override {
    auto read=[&](size_t i){return model->params[i]->live.load(std::memory_order_relaxed);};
    auto voice=Voice(std::clamp(int(read(0)),0,int(Voice::Count)-1));
    const double tone=read(1),decay=.36+1.28*read(2);
    const float echo=read(3);
    double dt=1./ti.sampleRate;
    const size_t delay=std::clamp(size_t(45./std::max(20.,ti.tempo)*ti.sampleRate),size_t(1),left.size()-1);
    const float fall=std::exp(-dt/(voice==Voice::Pad?.26:voice==Voice::Keys?.095:.019)/decay);
    for(int i=0;i<frames;++i) {
      while(count>0 && events->offset<=i) {receive(*events++,voice);--count;}
      double l=0,r=0;
      const float white=noise(), bright=(white-previous)*.7f;
      previous=white;
      for(auto& n:notes) if(n.key>=0) {
        if(!n.held) n.release*=fall;
        double t=n.time;
        if(n.release<.0001 || (voice==Voice::Kit && t>1.5)) {n.key=-1;continue;}
        n.time+=dt;
        double a=tau*t*n.freq, e=t/decay, x;
        switch(voice) {
          case Voice::Bass:
            x=.28*(std::sin(a)+tone*(.6*std::sin(2*a)+.38*std::sin(3*a))*std::exp(-6*e))*
                std::min(1.,t*230)*(.68+.32*std::exp(-8*e));
            break;
          case Voice::Pad:
            x=.041*(std::sin(a)+std::sin(a*.996)+tone*std::sin(a*2.005))*
                (1-std::exp(-7*t))*(.88+.12*std::cos(4*t));
            break;
          case Voice::Pluck:
            x=.16*std::sin(a+tone*2.1*std::sin(a*2.002)*std::exp(-15*e))*
                std::min(1.,t*520)*std::exp(-7*e);
            break;
          case Voice::Kit:
            if(n.key==35 || n.key==36) {
              // Rapid pitch sweep, then a round E1 fundamental.
              x=(.55*std::sin(tau*(41.2*t+2.1*(1-std::exp(-83*t))))+
                  tone*.21*white*std::exp(-490*t))*std::exp(-8.8*e)*std::min(1.,t*1300);
            } else if(n.key==38 || n.key==39 || n.key==40) {
              double burst=t<.035?std::exp(-std::fmod(t,.011)*245):0;
              x=.34*((.74*white+.26*bright)*(.86*burst+std::exp(-21*e))+
                     .34*std::sin(tau*t*185)*std::exp(-35*e));
            } else if(n.key==42 || n.key==44 || n.key==46) {
              x=(.13+.1*tone)*bright*std::exp(-(n.key==46?16:53)*e);
            } else {
              x=.26*std::sin(tau*(110*std::exp2((n.key-45)/12.)*t+.4*(1-std::exp(-60*t))))*std::exp(-16*e);
            }
            break;
          default:
            x=.12*std::sin(a+tone*1.75*std::sin(a*3.001)*std::exp(-9*e))*
                std::min(1.,t*320)*(.27+.73*std::exp(-2.2*e));
        }
        x*=n.amplitude*n.release;
        l+=x*(1-n.pan);r+=x*(1+n.pan);
      }
      size_t tap=(write+left.size()-delay)%left.size();
      float dl=left[tap],dr=right[tap];
      left[write]=l+.39*dr;
      right[write]=r+.39*dl;
      write=(write+1)%left.size();
      L[i]=float(l)+echo*dr;
      R[i]=float(r)+echo*dl*.65f;
    }
  }
};
}
ProcessorPtr makeOrbit(Device& d) {
  if(d.params.size()!=4) return nullptr;
  return std::make_unique<Orbit>();
}
}
