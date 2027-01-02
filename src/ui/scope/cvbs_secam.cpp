#include "openosc/ui/scope/cvbs_secam.hpp"
#include "openosc/ui/scope/cvbs_levels.hpp"
#include "openosc/ui/scope/cvbs_fir.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
#include "openosc/ui/scope/cvbs_profile.hpp"
#include "openosc/ui/scope/cvbs_mix.hpp"
#include "openosc/ui/scope/cvbs_secam_math.hpp"
#include <algorithm>
#include <cmath>
#include <climits>
namespace openosc::plot::cvbs_secam {
namespace {
constexpr double Turn=6.2831853071795864769;
constexpr unsigned Taps=25, Half=12, ChromaTaps=13;
scope::VideoLineScratch *line=nullptr;
scope::VideoMixScratch *mix=nullptr;
scope::Channel input=scope::Channel::Ch1;
const uint32_t *starts=nullptr;
unsigned count=0, anchor=0, anchorComponent=0, length=0, first=0, extent=0;
uint32_t step[2]={}, rateKey=0, cached[2]={UINT32_MAX,UINT32_MAX};
uint32_t loaded=UINT32_MAX;
int rate=0, blackCode=0, spanCode=1;
struct FmParameters {int hzPerAngle,b0,b1,a1,chromaAlpha;};
FmParameters parameters[2]{};
unsigned decimation=2;
bool fastMode=false;
cvbs_colour::LevelTracker levels;
uint32_t phaseWord(double cycles) {return uint32_t(cycles*4294967296.0);} // All callers use 0 < f/Fs < 1.
int cosine(uint32_t phase) {
 const unsigned at=(phase>>22)&511;
 const int v=int16_t(line->quadrature[at]);return phase>>31 ? -v : v;
}
int sine(uint32_t phase) {return cosine(phase-0x40000000u);}
// Two candidate line-reference correlations, after removing the porch DC.
// Require alternating evidence across independent adjacent lines; PAL's 4.43-MHz
// burst must not be mistaken for SECAM's red reference alone.
int component(const scope::FrameView &frame,uint32_t start) {
 const unsigned begin=unsigned(rate*6.3e-6),end=unsigned(rate*9.8e-6);
 if(uint64_t(start)+end>frame.metadata().samples || end-begin<32)return -1;
 int sum=0;unsigned n=0;
 if(!cvbs_colour::readSamples(frame,input,start+begin,end-begin,line->samples))return -1;
 n=end-begin;for(unsigned i=0;i<n;++i)sum+=line->samples[i];
 const int mean=sum/int(n);int energy=0;int64_t powers[2]{};
 for(unsigned k=0;k<2;++k) {
  const uint32_t increment=phaseWord((k ? 4250000.0 : 4406250.0)/rate);
  uint32_t phase=0;int real=0,imag=0;
  for(unsigned i=0;i<n;++i,phase+=increment) {
   const int v=line->samples[i]-mean;
   real+=v*(cosine(phase)>>4);imag+=v*(sine(phase)>>4);
   if(!k)energy+=v*v;
  }
  powers[k]=int64_t(real)*real+int64_t(imag)*imag;
 }
 const unsigned selected=powers[1]>powers[0];
 if(energy<int(n)*4 || powers[selected]*10<powers[selected^1]*13 ||
    powers[selected]<int64_t(energy)*n*200000)return -1;
 return int(selected);
}
int16_t *lumaCoefficients(){return reinterpret_cast<int16_t *>(line->columns);}
int16_t *chromaCoefficients(){return lumaCoefficients()+26;}
void filter(int16_t *out,double cutoff,unsigned taps=Taps) {
 double values[25],sum=0;
 for(unsigned i=0;i<taps;++i) {
  const int x=int(i)-int(taps/2);
  const double v=(x ? std::sin(Turn*cutoff*x)/(3.141592653589793*x) : 2*cutoff)*(.54-.46*std::cos(Turn*i/(taps-1)));
  values[i]=v;sum+=v;
 }
 int total=0;for(unsigned i=0;i<taps;++i){out[i]=int16_t(std::lround(values[i]*16384/sum));total+=out[i];}
 out[taps/2]+=int16_t(16384-total);for(unsigned k=taps;k<26;++k)out[k]=0;
}
bool load(const scope::FrameView &frame,uint32_t start) {
 if(loaded==start)return true;
 cvbs_profile::Scope timer(cvbs_profile::Read);
 if(uint64_t(start)+length>frame.metadata().samples)return false;
 if(!cvbs_colour::readSamples(frame,input,start,length,line->samples))return false;
 loaded=start;return true;
}
int colourAt(uint32_t at) {
 const int64_t d=int64_t(at)-anchor;
 const int64_t half=length/2;
 const int64_t lines=d>=0 ? (d+half)/length : -((-d+half)/length);
 return int(anchorComponent) ^ int(lines&1);
}
// FM discriminator runs over one cached input line. Quadrature products,
// FIRs, phase increments and de-emphasis are fixed point; no atan or divide by
// a floating value occurs in the sample/pixel loops.
__attribute__((optimize("O3"))) bool demod(const scope::FrameView &frame,uint32_t start,unsigned c) {
 if(cached[c]==start)return true;
 if(!load(frame,start))return false;
 { cvbs_profile::Scope timer(cvbs_profile::Mix);
 cvbs_colour::mixFmLine(line->samples,length,line->quadrature,mix->u,mix->v,step[c]); }
 cvbs_profile::Scope timer(cvbs_profile::FilterRgb);
 const unsigned filtered=(length-ChromaTaps+decimation-1)/decimation;
 const auto &p=parameters[fastMode];
 cvbs_colour::firFm<ChromaTaps>(mix->u,mix->v,chromaCoefficients(),filtered,decimation);
 int previousI=0,previousQ=0,previousX=0,smooth=0, selectI=0,selectQ=0;
 unsigned column=0, end=first+extent/128-1;int sum=0;unsigned samples=0;
 auto *output=line->secamChroma+c*128;
 const int reciprocal=c ? 18674 : 15339;
 for(unsigned i=0,at=ChromaTaps/2;i<filtered;++i,at+=decimation) {
  // Reject luma sidebands before the nonlinear FM discriminator. A Q8
  // one-pole stage supplies selectivity cheaply after the anti-alias FIR.
  // Retain two extra IQ bits for weak/deviated carriers; all products fit int32.
  selectI += ((mix->u[i]*256-selectI)*p.chromaAlpha)/256;
  selectQ += ((mix->v[i]*256-selectQ)*p.chromaAlpha)/256;
  const int ii=selectI/64,qq=selectQ/64;
  const int dot=previousI*ii+previousQ*qq,cross=previousI*qq-previousQ*ii;
  previousI=ii;previousQ=qq;
  int x=previousX;
  const int magnitude=std::abs(cross);
  if(dot>16 && (fastMode || magnitude<dot)) {
   // Fast's 4:1 phase step can exceed pi/4. Reduce to atan in [0,1]
   // and reconstruct the quadrant; a negative dot still rejects a bad step.
   const bool steep=magnitude>dot;
   const int numerator=steep ? dot : magnitude,denominator=steep ? magnitude : dot;
   const int ratio=numerator<=INT_MAX/1024 ? numerator*1024/denominator : numerator/(denominator/1024);
   int angle=phaseAngle(ratio);if(steep)angle=1608-angle;if(cross<0)angle=-angle;
   const int delta=std::clamp(angle*p.hzPerAngle,-550000,550000);
   // Q20 reciprocal after a 3-bit prescale: bounded 32-bit product.
   x=((delta/8)*reciprocal)/131072;
  }
  // Inverse of the 85/255-kHz baseband pre-emphasis, bilinear Q15.
  smooth=(p.b0*x+p.b1*previousX+p.a1*smooth)/32768;previousX=x;
  if(at>=first && column<128) {
   sum+=smooth;++samples;
   if(at>=end) {
    output[column++]=int16_t(std::clamp(sum/int(samples),-12000,12000));
    sum=0;samples=0;end=first+(column+1)*extent/128-1;
   }
  }
 }
 if(column!=128)return false;
 // The display has only 128 chroma columns. A cheap binomial low-pass here
 // suppresses residual FM noise without another full ADC-rate filtering pass.
 // Read the next original value before replacing this column in-place.
 int left=output[0];
 for(unsigned j=0;j<128;++j) {
  const int middle=output[j],right=output[std::min(j+1,127u)];
  output[j]=int16_t((left+2*middle+right)/4);left=middle;
 }
 cached[c]=start;return true;
}
}
void bind(scope::VideoLineScratch *l,scope::VideoMixScratch *m) {if(line!=l || mix!=m)invalidate();line=l;mix=m;}
void invalidate(){rateKey=0;levels={};starts=nullptr;count=0;cached[0]=cached[1]=UINT32_MAX;}
void boundaries(const uint32_t *lines,unsigned n){starts=lines;count=n;}
int black(){return blackCode;}
int span(){return spanCode;}
bool prepare(const scope::FrameView &frame,scope::Channel channel,const uint32_t *lines,unsigned n,bool live,unsigned windowFirst,unsigned windowExtent) {
 starts=nullptr;loaded=UINT32_MAX;cached[0]=cached[1]=UINT32_MAX;
 if(!line || !mix || n<24)return false;
 first=windowFirst;extent=windowExtent;
 input=channel;rate=int(frame.metadata().samplesPerSecond.value()+.5);
 if(rate<12000000 || rate>30000000)return false;
 const unsigned probe=n/3;unsigned good=0,pairs=0;int previous=-1;
 for(unsigned k=0;k<16;++k) {
  const int c=component(frame,lines[probe+k]);
  if(c>=0) {++good;if(previous>=0 && c!=previous &&
   lines[probe+k]-lines[probe+k-1]>unsigned(rate*62e-6) &&
   lines[probe+k]-lines[probe+k-1]<unsigned(rate*66e-6))++pairs;}
  previous=c;
 }
 if(good<14 || pairs<12 || previous<0)return false;
 anchor=lines[probe+15];anchorComponent=unsigned(previous);starts=lines;count=n;
 if(rateKey!=unsigned(rate)) {
  rateKey=rate;levels={};length=unsigned(rate*64e-6+.5);
  if(length>2048)return false;
  // Centre each line on its known undeviated carrier. This lets the cheap
  // selector reject more monochrome detail without biasing the grey reference.
  // This is not a full SECAM HF anti-bell inverse.
  step[0]=phaseWord(4406250.0/rate);step[1]=phaseWord(4250000.0/rate);
  filter(chromaCoefficients(),1.2e6/rate,ChromaTaps);filter(lumaCoefficients(),2e6/rate);
  for(unsigned k=0;k<2;++k) {
   const unsigned d=k ? 4 : 2;auto &p=parameters[k];
   p.hzPerAngle=int(rate/(Turn*1024*d)+.5); const double poleStep=Turn*200000*d/rate;
   p.chromaAlpha=int(poleStep/(1+.5*poleStep)*256+.5);
   const double sample=2.0*rate/d, pole=Turn*85000,zero=Turn*255000;
   p.b0=int((1+sample/zero)/(1+sample/pole)*32768+.5);p.b1=int((1-sample/zero)/(1+sample/pole)*32768-.5);
   p.a1=int((sample/pole-1)/(1+sample/pole)*32768+.5);
  }
 }
 const auto &m=frame.metadata();
 if(levels.due(8,m.sequence,m.timestampUs,live)) {
  int16_t blanks[16],tips[16];
  for(unsigned i=0;i<16;++i) {
   const uint32_t at=lines[probe+i];int blank=0,tip=0;unsigned ns=0;
   for(unsigned j=unsigned(rate*5e-6);j<unsigned(rate*5.4e-6);++j){int16_t v;if(!frame.signedCode(input,at+j,v))return false;blank+=v;++ns;}
   blanks[i]=int16_t(blank/int(ns));ns=0;
   for(unsigned j=unsigned(rate*1e-6);j<unsigned(rate*3e-6);++j){int16_t v;if(!frame.signedCode(input,at+j,v))return false;tip+=v;++ns;}
   tips[i]=int16_t(tip/int(ns));
  }
  std::sort(blanks,blanks+16);std::sort(tips,tips+16);
  const int b=(blanks[7]+blanks[8])/2,s=(b-(tips[7]+tips[8])/2)*7/3;
  if(s<12)return false;
  levels.observe(float(b),float(s),8,m.sequence,m.timestampUs);
 }
 blackCode=int(std::lround(levels.black));spanCode=std::max(1,int(std::lround(levels.span)));
 return true;
}
bool row(const scope::FrameView &frame,uint32_t start,int16_t *linear,uint16_t *rgb,unsigned width,bool fast) {
 if(!starts || width!=256 || (!linear && !rgb))return false;
 if(fastMode!=fast) {fastMode=fast;decimation=fast ? 4 : 2;cached[0]=cached[1]=UINT32_MAX;}
 const auto *p=std::lower_bound(starts,starts+count,start);
 if(p==starts+count || *p!=start)return false;
 const unsigned i=unsigned(p-starts);unsigned other=i ? i-1 : i+1;
 if(other>=count)return false;
 const uint32_t gap=starts[std::max(i,other)]-starts[std::min(i,other)];
 if(gap<unsigned(rate*62e-6) || gap>unsigned(rate*66e-6))return false;
 const unsigned c=colourAt(start),d=colourAt(starts[other]);if(c==d)return false;
 if(!demod(frame,starts[other],d) || !demod(frame,start,c) || !load(frame,start))return false;
 const int gain=255*4096/spanCode;
 for(unsigned x=0;x<256;++x) {
  const unsigned at=first+x*extent/256;int y=0;
  if(at<Half || at+Half+1>=length)return false;
  y=cvbs_colour::firLuma26(line->samples+at-Half,lumaCoefficients());
  y=(y-blackCode*16384)/1024;
  if(linear) {linear[x]=int16_t(y);if(x&1)continue;}
  const unsigned j=x/2,next=std::min(j+1,127u);
  int dr=line->secamChroma[j],db=line->secamChroma[128+j];
  if(x&1){dr=(dr+line->secamChroma[next])/2;db=(db+line->secamChroma[128+next])/2;}
  const int u=db*spanCode*16/12530,v=-dr*spanCode*16/8883;
  if(linear) {linear[256+j]=int16_t(u);linear[384+j]=int16_t(v);}
  else {
   const auto scale=[&](int q){return std::clamp(q*gain/65536,0,255);};
   const int rr=scale(y+v*4671/4096),gg=scale(y-(u*1614+v*2379)/4096),bb=scale(y+u*8309/4096);
   rgb[x]=uint16_t((rr>>3)<<11 | (gg>>2)<<5 | (bb>>3));
  }
 }
 return true;
}
}
