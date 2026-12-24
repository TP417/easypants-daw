// A post-fader, latency-corrected meter. No audio leaves the process.
// Energy windows are 100 ms hops. Spectra use both channels (including
// antiphase signals). Keep only the requested summaries and gated energies.
#include "ui/bridge.h"
#include "ui/assistants.h"
#include <Accelerate/Accelerate.h>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>

namespace tgp::ui {
namespace {
constexpr int N=4096;
constexpr int edges[]={0,40,80,160,320,640,1250,2500,5000,10000};
using Bands=std::array<double,std::size(edges)>;
double db(double power) {return power>0?10*std::log10(power):-INFINITY;}
id number(double x) {return std::isfinite(x)?(id)@(std::round(x*1000.)/1000.):NSNull.null;}
NSArray* levels(const Bands& b,double divisor) {
  auto r=[NSMutableArray array];
  for(double x:b) [r addObject:number(db(x/divisor))];
  return r;
}
struct Biquad {
  double b0, b1, b2, a1, a2, z1 = 0, z2 = 0;
  double run(double x) {
    double y = b0 * x + z1;
    z1 = b1 * x - a1 * y + z2;
    z2 = b2 * x - a2 * y;
    return y;
  }
};

// The K-weighting pair for any rate (the published filter specification, as libebur128 builds it).
void kWeighting(double rate, Biquad& shelf, Biquad& hp) {
  double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
  double K = std::tan(M_PI * f0 / rate), Vh = std::pow(10.0, G / 20.0), Vb = std::pow(Vh, 0.4996667741545416);
  double a0 = 1.0 + K / Q + K * K;
  shelf = {(Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0, (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
           (1.0 - K / Q + K * K) / a0};
  f0 = 38.13547087602444;
  Q = 0.5003270373238773;
  K = std::tan(M_PI * f0 / rate);
  a0 = 1.0 + K / Q + K * K;
  hp = {1.0, -2.0, 1.0, 2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0};
}

// Three fractional samples between each pair of input samples. Evaluate
// every neighbourhood, including quiet passages and block boundaries.
struct Peak {
  float history[64]{};
  int pos=0;
  double value=0;
  void push(float x) {
    static const auto filters=[] {
      std::array<std::array<float,32>,3> table{};
      for(int p=0;p<3;++p) {
        double sum=0;
        for(int i=0;i<32;++i) {
          double z=M_PI*(i-15-(p+1)*.25);
          sum+=table[p][i]=std::sin(z)/z*(.42+.5*std::cos(z/16)+.08*std::cos(z/8));
        }
        for(auto& k:table[p]) k/=sum;
      }
      return table;
    }();
    history[pos+32]=history[pos]=x;pos=(pos+1)%32;
    for(auto& filter:filters) {
      float sample=0;
      for(int i=0;i<32;++i) sample+=history[pos+i]*filter[i];
      value=std::max(value,std::abs(double(sample)));
    }
  }
};
double gated(std::vector<double> energy,double factor,double* range=nullptr) {
  auto mean=[&]{return std::accumulate(energy.begin(),energy.end(),0.)/energy.size();};
  std::erase_if(energy,[](double x){return db(x)-.691<=-70;});
  if(energy.empty()) return -INFINITY;
  const double gate=mean()*factor;
  std::erase_if(energy,[gate](double x){return x<gate;});
  if(range && !energy.empty()) {
    std::sort(energy.begin(),energy.end());
    auto pct=[&](double f){return db(energy[std::lround(f*(energy.size()-1))]);};
    *range=pct(.95)-pct(.10);
  }
  return db(mean())-.691;
}
struct Slice {
  Bands spectrum{};
  double energy=0,peak=0,momentary=-INFINITY,shortTerm=-INFINITY;
  int64_t frames=0,windows=0;
};
struct Meter {
  double rate,start;
  int64_t expected,count=0;
  int hop,frame=0;
  double l2=0,r2=0,lr=0,peak=0,power=0,prev=0,burst=0,strongest=0,attackAt=0;
  int transients=0;
  Biquad sl,hl,sr,hr;
  Peak left,right;
  double recent[30]{};
  std::vector<double> momentary,shortTerm;
  std::vector<Slice> slices;
  std::vector<Bands> spectra;
  std::array<float,N> x{},y{},real{},imag{},window{};
  FFTSetup fft=vDSP_create_fftsetup(12,kFFTRadix2);
  bool pair;
  Meter(double hz,double begin,int64_t total,int bins,bool compare):rate(hz),start(begin),expected(total),
      hop(int(std::round(rate*.1))),slices(bins),pair(compare) {
    if(!fft) throw std::bad_alloc();
    kWeighting(rate,sl,hl);kWeighting(rate,sr,hr);
    for(int j=0;j<N;++j) window[j]=.5-.5*std::cos(2*M_PI*j/N);
  }
  ~Meter(){if(fft) vDSP_destroy_fftsetup(fft);}
  Slice& slice(int64_t at) {
    return slices[std::min(slices.size()-1,size_t(double(at)*slices.size()/expected))];
  }
  void spectrum() {
    vDSP_vmul(x.data(),1,window.data(),1,real.data(),1,N);
    vDSP_vmul(y.data(),1,window.data(),1,imag.data(),1,N);
    DSPSplitComplex c{real.data(),imag.data()};
    vDSP_fft_zip(fft,&c,1,12,kFFTDirection_Forward);
    auto& s=slice(std::max<int64_t>(0,count-N/2));
    Bands bins{};
    for(int j=0;j<N;++j) {
      double hz=std::min(j,N-j)*rate/N;
      auto index=std::upper_bound(std::begin(edges),std::end(edges),hz)-std::begin(edges)-1;
      bins[index]+=(double(real[j])*real[j]+double(imag[j])*imag[j])/(.75*N*N);
    }
    if(pair) spectra.push_back(bins);
    ++s.windows;
    for(size_t k=0;k<bins.size();++k) s.spectrum[k]+=bins[k];
    std::copy_n(x.data()+N/2,N/2,x.data());std::copy_n(y.data()+N/2,N/2,y.data());frame=N/2;
  }
  void push(const float* l,const float* r,int n) {
    for(int i=0;i<n;++i) {
      double a=l[i],b=r[i];
      if(!std::isfinite(a)||!std::isfinite(b)) throw std::runtime_error("Non-finite audio in analysis");
      auto& s=slice(count);
      double e=.5*(a*a+b*b);
      s.energy+=e;++s.frames;
      s.peak=std::max({s.peak,std::abs(a),std::abs(b)});
      peak=std::max(peak,s.peak);
      l2+=a*a;r2+=b*b;lr+=a*b;
      left.push(a);right.push(b);
      double u=hl.run(sl.run(a)),v=hr.run(sr.run(b));
      power+=u*u+v*v;burst+=e;
      x[frame]=a;y[frame]=b;++frame;++count;
      if(frame==N) spectrum();
      if(count%(hop/10)==0) {
        if(burst>4*prev && burst>1.e-6*(hop/10)) {
          ++transients;
          if(burst-prev>strongest) {strongest=burst-prev;attackAt=start+(count-hop/10)/rate;}
        }
        prev=burst;burst=0;
      }
      if(count%hop==0) {
        int64_t block=count/hop;
        recent[(block-1)%30]=power/hop;power=0;
        auto avg=[&](int span) {double sum=0;for(int j=1;j<=span;++j) sum+=recent[(block-j)%30];return sum/span;};
        if(block>=4) {momentary.push_back(avg(4));s.momentary=std::max(s.momentary,db(momentary.back())-.691);}
        if(block>=30) {shortTerm.push_back(avg(30));s.shortTerm=std::max(s.shortTerm,db(shortTerm.back())-.691);}
      }
    }
  }
  double integrated=-INFINITY,tp=0;
  NSDictionary* finish() {
    if(count!=expected) throw std::runtime_error("Incomplete measurement. Check the selected range");
    if(frame>N/2 || count<N) {
      std::fill(x.begin()+frame,x.end(),0);std::fill(y.begin()+frame,y.end(),0);spectrum();
    }
    for(int i=0;i<32;++i) {left.push(0);right.push(0);}
    tp=std::max({peak,left.value,right.value});
    double range=NAN;
    integrated=gated(momentary,.1);
    gated(shortTerm,.01,&range);
    auto timeline=[NSMutableArray array];
    auto frequencies=[NSMutableArray array];
    for(auto edge:edges) [frequencies addObject:@(edge)];
    Bands bands{};double windows=0,m=-INFINITY,st=-INFINITY;
    for(auto& s:slices) {
      windows+=s.windows;
      for(size_t k=0;k<bands.size();++k) bands[k]+=s.spectrum[k];
      m=std::max(m,s.momentary);st=std::max(st,s.shortTerm);
      if(slices.size()>1) [timeline addObject:@{@"at":number(start+count*double(timeline.count)/slices.size()/rate),
        @"rms":number(db(s.energy/s.frames)),@"peak":number(db(s.peak*s.peak)),
        @"momentaryMax":number(s.momentary),@"shortTermMax":number(s.shortTerm),
        @"bands":levels(s.spectrum,s.windows)}];
    }
    double total=l2+r2,rms=db(total/(2*count)),mid=db((total+2*lr)/(4*count));
    return @{@"startSeconds":@(start),@"seconds":@(count/rate),@"frames":@(count),@"rate":@(rate),
      @"integratedLUFS":number(integrated),@"shortTermMaxLUFS":number(st),@"momentaryMaxLUFS":number(m),
      @"loudnessRangeLU":number(range),@"truePeakDbTP":number(db(tp*tp)),@"peakDbFS":number(db(peak*peak)),
      @"rmsDbFS":number(rms),@"crestDb":number(db(peak*peak)-rms),@"correlation":number(lr/std::sqrt(l2*r2)),
      @"midDbFS":number(mid),@"sideDbFS":number(db((total-2*lr)/(4*count))),@"monoDeltaDb":number(mid-rms),
      @"transientCount":@(transients),@"strongestAttackSeconds":transients?number(attackAt):NSNull.null,
      @"bandLowerHz":frequencies,@"bandsDbFS":levels(bands,windows),@"timeline":timeline};
  }
};
}
NSDictionary* measureFile(const std::string& path,double start,double end,int bins) {
  std::string error;
  auto file=decodeFile(path,&error);
  if(!file) return @{@"error":@"Unable to decode this audio file."};
  size_t first=std::llround(start*file->rate);
  size_t last=end<0?file->frames():std::llround(end*file->rate);
  if(first>=last || last>file->frames()) return @{@"error":@"Choose a section inside the file."};
  Meter meter(file->rate,start,last-first,bins,false);
  for(size_t i=first;i<last;i+=N)
    meter.push(file->L.data()+i,file->R.data()+i,int(std::min<size_t>(N,last-i)));
  return @{@"measurement":meter.finish()};
}
NSDictionary* analyze(State& s, double start,double end,int index,int other,int bins,const std::string& reference) {
  const double rate=s.engine.sampleRate();
  int64_t from=std::llround(start*rate),until=std::llround(end*rate);
  if(until<=from) return @{@"error":@"Choose a nonempty analysis range"};
  if(index<0) index=s.song()->masterIndex;
  Meter primary(rate,start,until-from,bins,other>=0);
  std::unique_ptr<Meter> second;
  if(other>=0) second=std::make_unique<Meter>(rate,start,until-from,1,true);
  RenderOptions opts;
  opts.historySeconds=INFINITY;
  opts.sink=[](const float*,const float*,int){};
  opts.trackTap=[&](int i,int64_t at,const float* l,const float* r,int n) {
    if(i!=index && i!=other) return;
    at-=s.song()->tracks[i]->outLatency;
    int lo=int(std::clamp<int64_t>(from-at,0,n)),hi=int(std::clamp<int64_t>(until-at,0,n));
    if(hi>lo) (i==index?primary:*second).push(l+lo,r+lo,hi-lo);
  };
  std::vector<float> emptyL,emptyR;
  std::string err;
  if(!s.engine.renderToBuffers(s.song()->tempo->beat(start),s.song()->tempo->beat(end),emptyL,emptyR,err,{},opts))
    return @{@"error":stringOf(err)};
  auto answer=[NSMutableDictionary dictionary];
  answer[@"measurement"]=primary.finish();
  if(second) {
    answer[@"other"]=second->finish();
    double overlap=0,low=0,weight=0,coincident=0,worst=0;
    size_t worstBand=0;
    Bands shared{};
    for(size_t j=0;j<primary.spectra.size();++j) {
      auto& a=primary.spectra[j];auto& b=second->spectra[j];
      double la=0,lb=0;
      for(size_t k=0;k<a.size();++k) {
        double common=std::min(a[k],b[k]);
        overlap+=common;shared[k]+=common;weight+=a[k]+b[k];
        if(k<3) {la+=a[k];lb+=b[k];}
        if(shared[k]>worst) {worst=shared[k];worstBand=k;}
      }
      low+=la+lb;coincident+=std::min(la,lb);
    }
    answer[@"interaction"]=@{@"spectralOverlap":number(2*overlap/weight),@"overlapBelow160Hz":number(2*coincident/low),
      @"mostSharedBandFromHz":worst>0?@(edges[worstBand]):NSNull.null,@"note":@"Simultaneous energy overlap from 0 to 1. Inspect timing and masking in context."};
  }
  if(!reference.empty()) {
    auto ref=decodeFile(reference,&err);
    if(!ref) return @{@"error":@"Could not decode the reference file"};
    Meter meter(ref->rate,0,ref->frames(),1,false);
    for(size_t j=0;j<ref->frames();j+=N)
      meter.push(ref->L.data()+j,ref->R.data()+j,int(std::min<size_t>(N,ref->frames()-j)));
    answer[@"reference"]=meter.finish();
    double gain=meter.integrated-primary.integrated;
    answer[@"matchGainDb"]=number(gain);
    answer[@"matchedTruePeakDbTP"]=number(db(primary.tp*primary.tp)+gain);
    auto diff=[NSMutableArray array];
    NSArray* a=answer[@"measurement"][@"bandsDbFS"],*b=answer[@"reference"][@"bandsDbFS"];
    for(NSUInteger k=0;k<a.count;++k)
      [diff addObject:a[k]==NSNull.null || b[k]==NSNull.null?NSNull.null:number([a[k] doubleValue]+gain-[b[k] doubleValue])];
    answer[@"matchedBandDeltaDb"]=diff;
  }
  return answer;
}
}
