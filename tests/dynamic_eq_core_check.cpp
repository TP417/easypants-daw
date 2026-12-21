#include "dsp/dynamic_eq_core.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

using Core = easypants::DynamicEqCore;
static constexpr double kRate = 48000;

static double measure(Core::Band band, double toneHz, double rate=kRate) {
  Core eq; eq.prepare(rate); eq.setBand(0,band);
  const int n=int(rate); std::vector<float> l(n),r(n);
  for(int i=0;i<n;++i) l[i]=r[i]=.1f*std::sin(2*M_PI*toneHz*i/rate);
  eq.process(l.data(),r.data(),n);
  double power=0;
  for(int i=n/2;i<n;++i) power+=double(l[i])*l[i];
  return 10*std::log10(power/(n/2)/(.1*.1/2));
}

int main() {
  Core::Band b; b.enabled=true; b.shape=Core::Shape::Bell;
  b.frequencyHz=1000; b.q=1; b.staticDb=6;
  const double bell=measure(b,1000), off=measure(b,100);
  assert(std::abs(bell-6)<.08 && std::abs(off)<.3);
  assert(std::abs(measure(b,1000,44100)-6)<.08);
  assert(std::abs(measure(b,1000,96000)-6)<.08);
  b.shape=Core::Shape::LowCut; b.frequencyHz=100; b.staticDb=0;
  const double low=measure(b,20), pass=measure(b,1000);
  assert(low < -20 && std::abs(pass)<.2);
  b.shape=Core::Shape::LowShelf; b.frequencyHz=100; b.staticDb=6;
  assert(measure(b,20)>5.5 && std::abs(measure(b,10000))<.2);
  b.shape=Core::Shape::HighShelf; b.frequencyHz=4000; b.staticDb=-6;
  assert(measure(b,12000)<-5.5 && std::abs(measure(b,100))<.2);
  b.shape=Core::Shape::Notch; b.frequencyHz=1000; b.q=5; b.staticDb=0;
  assert(measure(b,1000)<-40 && std::abs(measure(b,100))<.2);

  // A 95 Hz kick key must move both the 95 Hz and 490 Hz bands; without the
  // key, the same program material must not lift.
  Core eq; eq.prepare(kRate);
  b={}; b.enabled=true; b.frequencyHz=95; b.q=4; b.dynamicRangeDb=4;
  b.detector=Core::Detector::FreeFilter; b.keyLowHz=85; b.keyHighHz=105;
  b.thresholdDb=-35; b.attackMs=1; b.releaseMs=30;
  eq.setBand(0,b); b.frequencyHz=490; b.q=3; eq.setBand(1,b);
  const int n=24000; std::vector<float> l(n),r(n);
  for(int i=0;i<n;++i) {
    double t=i/kRate;
    double pulse=(t<.15 ? .6 : 0)*std::sin(2*M_PI*95*t);
    l[i]=r[i]=float(.03*std::sin(2*M_PI*490*t)+pulse);
  }
  eq.process(l.data(),r.data(),6000);
  const double active0=eq.meter(0).changeDb, active1=eq.meter(1).changeDb;
  eq.process(l.data()+6000,r.data()+6000,18000);
  const double idle0=eq.meter(0).changeDb, idle1=eq.meter(1).changeDb;
  assert(active0>2 && active1>2 && idle0<.1 && idle1<.1);

  Core whole; whole.prepare(kRate); b={}; b.enabled=true; b.frequencyHz=95;
  b.dynamicRangeDb=4; b.detector=Core::Detector::FreeFilter;
  b.keyLowHz=85; b.keyHighHz=105; b.thresholdDb=-35; whole.setBand(0,b);
  Core chunks; chunks.prepare(kRate); chunks.setBand(0,b);
  std::vector<float> wL=l,wR=r,cL=l,cR=r;
  whole.process(wL.data(),wR.data(),n);
  for(int i=0;i<n;i+=127) chunks.process(cL.data()+i,cR.data()+i,std::min(127,n-i));
  for(int i=0;i<n;++i) assert(wL[i]==cL[i] && wR[i]==cR[i]);

  // A host automation point must keep filter memory and glide the gain.
  Core automate; automate.prepare(kRate); b={}; b.enabled=true;
  b.frequencyHz=1000; b.q=1; automate.setBand(0,b);
  std::vector<float> pre(4800),preR(4800),post(4800),postR(4800);
  for(int i=0;i<4800;++i) {
    pre[i]=preR[i]=float(.1*std::sin(2*M_PI*1000*i/kRate));
    post[i]=postR[i]=float(.1*std::sin(2*M_PI*1000*(i+4800)/kRate));
  }
  automate.process(pre.data(),preR.data(),4800);
  b.staticDb=6; automate.setBand(0,b);
  automate.process(post.data(),postR.data(),4800);
  auto rms=[](const std::vector<float>& x,int start,int count) {
    double power=0; for(int i=start;i<start+count;++i) power+=double(x[i])*x[i];
    return std::sqrt(power/count);
  };
  const double startRatio=rms(post,0,48)/(.1/std::sqrt(2.));
  const double settledRatio=rms(post,3000,1440)/(.1/std::sqrt(2.));
  assert(startRatio<1.2 && settledRatio>1.95 && settledRatio<2.05);

  // Explicit external key never silently falls back to the program signal.
  Core ext; ext.prepare(kRate); b={}; b.enabled=true; b.frequencyHz=490;
  b.q=3; b.dynamicRangeDb=4; b.thresholdDb=-35; b.attackMs=1;
  b.detector=Core::Detector::External; b.keyLowHz=85; b.keyHighHz=105;
  ext.setBand(0,b);
  ext.process(l.data(),r.data(),100);
  assert(ext.missingExternalKey() && ext.meter(0).changeDb==0);
  ext.clearMissingExternalKey();
  std::vector<float> keyL(6000),keyR(6000),programL(6000),programR(6000);
  for(int i=0;i<6000;++i) keyL[i]=keyR[i]=float(.6*std::sin(2*M_PI*95*i/kRate));
  ext.process(programL.data(),programR.data(),6000,keyL.data(),keyR.data());
  assert(!ext.missingExternalKey() && ext.meter(0).changeDb>2);

  // Downward dynamics and channel placement.
  Core cut; cut.prepare(kRate); b={}; b.enabled=true; b.frequencyHz=95;
  b.dynamicRangeDb=-6; b.thresholdDb=-35; b.attackMs=1;
  b.detector=Core::Detector::FreeFilter; b.keyLowHz=85; b.keyHighHz=105;
  cut.setBand(0,b); cut.process(keyL.data(),keyR.data(),6000);
  assert(cut.meter(0).changeDb < -3);
  Core mid; mid.prepare(kRate); b={}; b.enabled=true; b.frequencyHz=1000;
  b.staticDb=6; b.placement=Core::Placement::Mid; mid.setBand(0,b);
  std::vector<float> mL(4800),mR(4800);
  for(int i=0;i<4800;++i) mL[i]=mR[i]=float(.1*std::sin(2*M_PI*1000*i/kRate));
  mid.process(mL.data(),mR.data(),4800);
  assert(std::abs(mL.back()-mR.back())<1e-6);
  Core side; side.prepare(kRate); b.placement=Core::Placement::Side; side.setBand(0,b);
  std::vector<float> sL(4800),sR(4800);
  for(int i=0;i<4800;++i) sL[i]=sR[i]=float(.1*std::sin(2*M_PI*1000*i/kRate));
  side.process(sL.data(),sR.data(),4800);
  for(int i=2400;i<4800;++i) assert(std::abs(sL[i]-mL[i]/std::pow(10,.3))<.001);

  // Representative 8-band worst case, not a host benchmark.
  Core bench; bench.prepare(kRate);
  for(int i=0;i<8;++i) { b={}; b.enabled=true; b.frequencyHz=80*std::pow(2.,i);
    b.q=1.5; b.dynamicRangeDb=(i%2 ? -3 : 3); b.thresholdDb=-35;
    b.detector=Core::Detector::FreeFilter; b.keyLowHz=85; b.keyHighHz=105;
    bench.setBand(i,b); }
  std::vector<float> benchL(48000),benchR(48000);
  for(int i=0;i<48000;++i) benchL[i]=benchR[i]=float(.1*std::sin(2*M_PI*95*i/kRate));
  auto begin=std::chrono::steady_clock::now();
  bench.process(benchL.data(),benchR.data(),48000);
  auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();

  std::printf("bell 1k %.2f dB; 100 Hz %.2f dB; high-pass 20 Hz %.2f dB, 1k %.2f dB\n",bell,off,low,pass);
  std::printf("shared key active %.2f/%.2f dB, idle %.2f/%.2f dB; external key %.2f dB\n",
              active0,active1,idle0,idle1,ext.meter(0).changeDb);
  std::printf("eight dynamic bands: %.3f s to process 1 s stereo at 48 kHz (%.2fx real time)\n",
              elapsed,1/elapsed);
  std::printf("automated 0 to +6 dB: first-ms ratio %.3f, settled ratio %.3f\n",
              startRatio,settledRatio);
}
