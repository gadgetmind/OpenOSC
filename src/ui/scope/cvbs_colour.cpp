#include "openosc/ui/scope/cvbs_position.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
#include "openosc/ui/scope/cvbs_mono.hpp"
#include "openosc/ui/scope/cvbs_secam.hpp"
#include "openosc/ui/scope/cvbs_levels.hpp"
#include "openosc/ui/scope/cvbs_fir.hpp"
#include "openosc/ui/scope/cvbs_mix.hpp"
#include "openosc/ui/scope/cvbs_samples.hpp"
#include "openosc/ui/scope/cvbs_comb.hpp"
#include "openosc/platform/dma_memory.hpp"
#include "openosc/ui/scope/cvbs_profile.hpp"
#include <algorithm>
#if OPENOSC_CVBS_PROFILE
namespace openosc::plot::cvbs_profile { Counter counters[Count]{}; }
#endif
#include <cmath>
#include <cstdint>
#include <cstring>
namespace openosc::plot::cvbs_colour {
namespace {
constexpr double Pi=3.14159265358979323846, Turn=2*Pi;
constexpr unsigned MaxLine=2048, Taps=25, Half=Taps/2, Table=1024;
constexpr int Q=16384;
// ITU-R BT.470-6: carrier and blank-to-sync / black setup, independent of scan.
// PAL-60 and NTSC4.43 are 525-line playback hybrids. PAL-N is combination N.
struct Profile { double carrier; float whitePerSync, setup; uint16_t raster; bool ntsc; };
constexpr Profile profiles[]={
    {0,0,0,0,false},
    {4433618.75,7.0f/3,0,625,false},
    {3579545.454545,2.5f,.075f,525,true},
    {3579545.454545,2.5f,0,525,true},
    {4433618.75,7.0f/3,0,525,false},
    {4433618.75,2.5f,.075f,525,true},
    {3575611.49,2.5f,.075f,525,false},
    {3582056.25,7.0f/3,0,625,false},
    {4286000,7.0f/3,0,625,false}
};
static_assert(sizeof(profiles)/sizeof(profiles[0])==SystemCount);
struct State {
scope::VideoLineScratch *line=nullptr;
scope::VideoMixScratch *mix=nullptr;
uint32_t rateKey=0, filterCarrier=0, step=0, first=0, extent=0;
unsigned width=0,fastTaps=9;
bool ntsc=false;
System preference=System::Unknown, last=System::Unknown;
scope::Channel input=scope::Channel::Ch1;
uint8_t recovered=0, cachedFilter=255;
bool previousRecovered=false;
int gain=0,blackQ=0; unsigned clipLevel=0;
unsigned length=0, burstFirst=0, burstEnd=0;
double rate=0, frequency=0, centre=0;
LevelTracker levels;
};
// CPU-only decoder state. Capture and display DMA never access it.
State state{};
cvbs_comb::History comb;
// Eight phases fuse linear interpolation with the existing FIR. One extra tap,
// no extra FIR pass. Tables are RAM, generated when the filters change.
using PhaseFilters=scope::VideoPhaseFilters;
// Generate only the selected bank into the spare bytes of VideoLineScratch.
// Its enclosing FFT union remains 8 KiB: this does not reduce stack headroom.
void phases(PhaseFilters &dst,const int16_t *y,const int16_t *uv,unsigned taps) {
    for(unsigned p=0;p<8;++p) for(unsigned component=0;component<2;++component) {
        const int16_t *base=component ? uv : y;
        auto *out=component ? dst.uv[p] : dst.y[p];
        int sum=0;
        for(unsigned k=0;k<=taps;++k) {
            out[k]=int16_t(((k<taps ? base[k]*(8-p) : 0)+(k ? base[k-1]*p : 0))/8);
            sum+=out[k];
        }
        out[taps/2]+=int16_t(Q-sum);
    }
}
int sinq(uint32_t phase) {
    const int value=int16_t(state.line->quadrature[(phase>>22)&(Table/2-1)]>>16);
    return phase>>31 ? -value : value;
}
int cosq(uint32_t phase) {
    const int value=int16_t(state.line->quadrature[(phase>>22)&(Table/2-1)]);
    return phase>>31 ? -value : value;
}
uint32_t phaseWord(double turns) {
    turns-=std::floor(turns); return uint32_t(turns*4294967296.0);
}
double wrap(double angle) { return angle-Turn*std::floor((angle+Pi)/Turn); }
void coefficients(int16_t *dst, double cutoff, unsigned taps=Taps) {
    double temp[Taps], sum=0;
    for(unsigned i=0;i<taps;++i) {
        int x=int(i)-int(taps/2);
        temp[i]=(x ? std::sin(Turn*cutoff*x)/(Pi*x) : 2*cutoff)*(.54-.46*std::cos(Turn*i/(taps-1)));
        sum+=temp[i];
    }
    int total=0;
    for(unsigned i=0;i<taps;++i) { dst[i]=int16_t(std::lround(temp[i]/sum*Q)); total+=dst[i]; }
    dst[taps/2]+=int16_t(Q-total);
}
// Retune the short FIR, keeping its DC gain, symmetry and tap count. The nearest
// coefficient vector with a zero at the carrier removes residual colour from Y;
// the mixers also need a zero at twice the carrier (including its sampled alias).
// Coefficient work runs only when rate/profile changes, never in a pixel loop.
void rejectCarrier(int16_t *dst, unsigned taps, double frequency, bool mixed) {
    float basis[2][Taps], mean[2]={}, response[2]={}, gram[2][2]={};
    const unsigned constraints=mixed ? 2 : 1;
    for(unsigned k=0;k<constraints;++k) {
        for(unsigned j=0;j<taps;++j) {
            const float c=float(std::cos(Turn*(k+1)*frequency*(int(j)-int(taps/2))));
            basis[k][j]=c; mean[k]+=c; response[k]+=dst[j]*c;
        }
        mean[k]/=taps;
        for(unsigned j=0;j<taps;++j) basis[k][j]-=mean[k];
    }
    for(unsigned j=0;j<taps;++j) {
        gram[0][0]+=basis[0][j]*basis[0][j];
        if(mixed) {
            gram[0][1]+=basis[0][j]*basis[1][j];
            gram[1][1]+=basis[1][j]*basis[1][j];
        }
    }
    float a=-response[0]/gram[0][0], b=0;
    const float determinant=gram[0][0]*gram[1][1]-gram[0][1]*gram[0][1];
    // At Fs=3*fsc the two sampled notches coincide: one constraint suffices.
    if(mixed && determinant>1e-5f*gram[0][0]*gram[1][1]) {
        a=(response[1]*gram[0][1]-response[0]*gram[1][1])/determinant;
        b=(response[0]*gram[0][1]-response[1]*gram[0][0])/determinant;
    }
    int total=0;
    for(unsigned j=0;j<taps;++j) {
        dst[j]=int16_t(std::lround(dst[j]+a*basis[0][j]+(mixed ? b*basis[1][j] : 0)));
        total+=dst[j];
    }
    dst[taps/2]+=int16_t(Q-total);
}
// One capture reader for full rows and burst windows. Keeping this out of line
// avoids copying the bank/ring/correction machinery into every colour kernel.
__attribute__((noinline, optimize("O3")))
bool readWindow(const scope::FrameView &frame,uint32_t start,unsigned first,unsigned end) {
    if(end>MaxLine || first>end || start>frame.metadata().samples || end>frame.metadata().samples-start)return false;
    return readSamples(frame,state.input,start+first,end-first,state.line->samples+first);
}
bool readBurst(const scope::FrameView &frame,uint32_t start) {
    return readWindow(frame,start,state.burstFirst,state.burstEnd);
}
struct Burst { double phase=0, power=0; uint32_t energy=0; };
Burst burst(bool identify=false) {
    cvbs_profile::Scope timer(cvbs_profile::Burst);
    int sum=0; for(unsigned j=state.burstFirst;j<state.burstEnd;++j) sum+=state.line->samples[j];
    const int n=int(state.burstEnd-state.burstFirst), mean=sum/n;
    // At <=30 MS/s this window has <=64 samples: |value|<=255,
    // |sine|<=16384. Sum magnitude <=267,386,880, safely int32.
    int32_t re=0,im=0,energy=0; uint32_t phase=state.step*state.burstFirst;
    for(unsigned j=state.burstFirst;j<state.burstEnd;++j,phase+=state.step) {
        int value=state.line->samples[j]-mean; re+=value*cosq(phase); im-=value*sinq(phase);
        energy+=value*value;
    }
    double r=double(re)/Q*2/n, i=double(im)/Q*2/n;
    const double power=r*r+i*i;
    return {std::atan2(i,r),power,identify ? uint32_t(energy) : 0};
}
constexpr unsigned LockLines=16;
// A failed group gets one independent retry; thresholds are identical in both.
bool identify(const scope::FrameView &frame,const uint32_t *lines,double nominal,double period,bool checkTiming) {
    // Confirm the H family using normal spacings only. A missed pulse must not
    // spoil the independent second-window retry, nor can a PAL carrier by itself
    // turn a 625-line record into PAL-60 under inconsistent metadata.
    if(checkTiming) {
    const unsigned low=unsigned(state.rate*(period-2e-6)),high=unsigned(state.rate*(period+2e-6));
    unsigned total=0,intervals=0;
    for(unsigned i=1;i<LockLines;++i) {
        const uint32_t distance=lines[i]-lines[i-1];
        if(distance>=low && distance<=high) { total+=distance; ++intervals; }
    }
    if(intervals<8 || std::abs(total/(intervals*state.rate)-period)>.25e-6)return false;
    }
    double phases[LockLines], powers[LockLines];
    state.frequency=nominal;
    for(unsigned iteration=0;iteration<3;++iteration) {
        state.step=phaseWord(state.frequency/state.rate);
        double groupPower=0; uint32_t groupEnergy=0;
        for(unsigned i=0;i<LockLines;++i) {
            if(!readBurst(frame,lines[i])) return false;
            auto b=burst(true); powers[i]=b.power;
            groupPower+=b.power; groupEnergy+=b.energy;
            phases[i]=wrap(b.phase-Turn*state.frequency*lines[i]/state.rate);
        }
        // Require carrier energy across the group rather than vetoing noisy
        // bursts individually. Retain spectral evidence to reject the coherent
        // leakage of another PAL carrier, as well as the phase checks below.
        if(groupPower*(state.burstEnd-state.burstFirst)<.7*groupEnergy)return false;
        if(iteration<2) {
            double corrections[LockLines];unsigned n=0;
            for(unsigned i=2;i<LockLines;++i) {
                double delta=(lines[i]-lines[i-2])/state.rate;
                if(std::abs(delta-2*period)<2e-6 && powers[i]>9 && powers[i-2]>9)
                    corrections[n++]=wrap(phases[i]-phases[i-2])/(Turn*delta);
            }
            if(n<8) return false;
            std::sort(corrections,corrections+n); state.frequency+=corrections[n/2];
            if(std::abs(state.frequency-nominal)>12000) return false;
        }
    }
    unsigned pairs=0;
    const double swing=state.ntsc ? 0 : Pi/2;
    for(unsigned i=0;i<LockLines;++i) {
        // A single damaged burst must not discard an otherwise coherent field.
        // Still require twelve valid neighbouring pairs out of fifteen.
        if(powers[i]<9) continue;
        if(i && powers[i-1]>=9 && std::abs((lines[i]-lines[i-1])/state.rate-period)<1e-6 &&
           std::abs(std::abs(wrap(phases[i]-phases[i-1]))-swing)<.35) ++pairs;
    }
    return pairs>=12;
}

}
__attribute__((noinline, optimize("O3")))
bool readSamples(const scope::FrameView &frame,scope::Channel input,uint32_t first,unsigned count,int16_t *out) {
    return cvbs_samples::read(frame,input,first,count,out);
}
System prepare(const scope::FrameView &frame,const uint32_t *lines,unsigned count,
               uint16_t raster,bool render,bool live,uint32_t first,uint32_t extent) {
    state.recovered=0; state.previousRecovered=false; comb.reset();
    if(!state.line || !state.mix)return System::Unknown;
    state.rate=frame.metadata().samplesPerSecond.value();
    if(state.rate<12000000 || state.rate>30000000 || count<20) return System::Unknown;
    { cvbs_profile::Scope timer(cvbs_profile::Coefficients);
    if(state.rateKey!=uint32_t(state.rate+.5)) {
        state.levels={};
        state.rateKey=uint32_t(state.rate+.5);
        for(unsigned i=0;i<Table/2;++i) {
            const int16_t s=int16_t(std::lround(Q*std::sin(Turn*i/Table)));
            const unsigned c=(i+Table/4)%(Table/2);
            const int16_t cosine=int16_t(std::lround(Q*std::sin(Turn*c/Table)))*(i>=Table/4 ? -1 : 1);
            state.line->quadrature[i]=uint16_t(cosine)|(uint32_t(uint16_t(s))<<16);
        }
        // Preserve roughly the same filter duration as the sample rate changes.
        state.fastTaps=std::min<unsigned>(25,2*unsigned(state.rate*4/12500000+.5)+1);
        state.filterCarrier=0;

        state.width=0;
    }
    }
    if(!extent) {
        const auto w=cvbs_poc::horizontalWindow(raster);
        first=uint32_t(state.rate*w.firstNs*1e-9);extent=uint32_t(state.rate*w.spanNs*1e-9);
    }
    if(state.first!=first || state.extent!=extent) {state.first=first;state.extent=extent;state.width=0;}
    // Dispatch once per record. Ordinary PAL/NTSC retain their first-choice path;
    // other profiles are tried only on rejection. Remember the successful profile
    // to avoid repeatedly probing the wrong carrier for a stable hybrid source.
    System selected=System::Unknown;
    const uint32_t *lockLines=lines;
    auto attempt=[&](System candidate) {
        if(candidate==System::Secam) {
            if(raster && raster!=625)return false;
            // SECAM borrows the resampling columns and output gain. Rebuild
            // PAL/NTSC state on return, including after a rejected FM probe.
            state.width=0;state.filterCarrier=0;state.cachedFilter=255;state.levels={};
            if(!cvbs_secam::prepare(frame,state.input,lines,count,live,first,extent))return false;
            selected=candidate;return true;
        }
        if(candidate>=System::SystemA)return false;
        const auto &p=profiles[unsigned(candidate)];
        if(raster && raster!=p.raster)return false;
        state.ntsc=p.ntsc;
        const double period=p.raster==525 ? 1001.0/15750000 : 64e-6;
        state.length=unsigned(state.rate*period+.5);
        state.burstFirst=unsigned(state.rate*(p.raster==525 ? 5.6e-6 : 5.8e-6)+.5);
        state.burstEnd=unsigned(state.rate*7.7e-6+.5);
        if(state.length>MaxLine)return false;
        lockLines=lines;
        if(!identify(frame,lines,p.carrier,period,!raster || candidate>=System::Pal60)) {
            if(count<LockLines+20 || !identify(frame,lines+LockLines,p.carrier,period,!raster || candidate>=System::Pal60))return false;
            lockLines+=LockLines;
        }
        // The 3.58-MHz variants are close enough for the frequency tracker to
        // acquire a neighbouring carrier. Require nominal proximity as well.
        if(candidate>=System::Pal60 && std::abs(state.frequency-p.carrier)>2000)return false;
        selected=candidate; return true;
    };
    { cvbs_profile::Scope timer(cvbs_profile::Carrier);
    if(state.preference!=System::Unknown && state.preference<=System::Secam) attempt(state.preference);
    else {
        if(state.last!=System::Unknown) attempt(state.last);
        if(selected==System::Unknown) {
            constexpr System candidates[]={System::Pal,System::Ntsc,System::Pal60,System::Ntsc443,System::PalM,System::PalN,System::Secam};
            for(auto candidate:candidates)
                if(candidate!=state.last && attempt(candidate))break;
        }
    }
    if(selected==System::Unknown) { state.last=System::Unknown; return selected; }
    if(selected==System::Secam) {
        state.last=selected;
        state.gain=255*4096/cvbs_secam::span();
        state.clipLevel=(255u*65536+unsigned(state.gain)-1)/unsigned(state.gain);
        return selected;
    }
    cvbs_secam::invalidate();
    state.last=selected;
    count-=unsigned(lockLines-lines);lines=lockLines;
    const auto &profile=profiles[unsigned(selected)];
    const double nominal=profile.carrier;
    if(!render)return selected;
    if(state.filterCarrier!=uint32_t(nominal+.5)) {
        cvbs_profile::Scope coefficientsTimer(cvbs_profile::Coefficients);
        // Start from the prototype again on a PAL/NTSC switch at unchanged Fs.
        coefficients(state.line->luma,2.6e6/state.rate);
        coefficients(state.line->chroma,.8e6/state.rate);
        rejectCarrier(state.line->luma,Taps,nominal/state.rate,false);
        rejectCarrier(state.line->chroma,Taps,nominal/state.rate,true);
        coefficients(state.line->fastLuma,2.6e6/state.rate,state.fastTaps);
        coefficients(state.line->fastChroma,.8e6/state.rate,state.fastTaps);
        rejectCarrier(state.line->fastLuma,state.fastTaps,nominal/state.rate,false);
        rejectCarrier(state.line->fastChroma,state.fastTaps,nominal/state.rate,true);
        state.cachedFilter=255;
        state.filterCarrier=uint32_t(nominal+.5);
    }
    // Refine across the field: PAL uses the fourth power to remove its
    // +/-45 degree burst swing; NTSC needs no phase multiplication. Unwrap these phases and regress against sample time. Only
    // short burst windows are read, not full lines or the whole capture.
    constexpr unsigned Probes=64;
    const unsigned multiplier=state.ntsc ? 1 : 4;
    double sx=0,sy=0,sxx=0,sxy=0,unwrapped=0,previous=0;
    for(unsigned k=0;k<Probes;++k) {
        unsigned i=k*(count-1)/(Probes-1);
        if(!readBurst(frame,lines[i]))return System::Unknown;
        auto b=burst();if(b.power<9)return System::Unknown;
        double angle=wrap(multiplier*(b.phase-Turn*state.frequency*lines[i]/state.rate));
        if(k)unwrapped+=wrap(angle-previous);else unwrapped=angle;
        previous=angle;double x=(lines[i]-lines[0])/state.rate;
        sx+=x;sy+=unwrapped;sxx+=x*x;sxy+=x*unwrapped;
    }
    state.frequency+=(Probes*sxy-sx*sy)/(Probes*sxx-sx*sx)/(multiplier*Turn);
    if(std::abs(state.frequency-nominal)>12000) return System::Unknown;
    state.step=phaseWord(state.frequency/state.rate);
    double real=0,imag=0;
    for(unsigned k=0;k<LockLines;++k) {
        if(!readBurst(frame,lines[k]))return System::Unknown;
        auto b=burst();double phase=wrap(b.phase-Turn*state.frequency*lines[k]/state.rate);
        real+=std::cos(phase);imag+=std::sin(phase);
    }
    state.centre=std::atan2(imag,real);
    }
    cvbs_profile::Scope levelTimer(cvbs_profile::Levels);
    const auto &metadata=frame.metadata();
    if(!state.levels.due(unsigned(selected),metadata.sequence,metadata.timestampUs,live))return selected;
    // Use physical blank-to-sync excursion, not image percentiles, for colour.
    // Spread level estimates through the field; the early vertical-blanking
    // lines can have a different pedestal on real cameras. Median rejects spikes.
    // These medians are ADC codes; keep integer sorting until the half-code average.
    int16_t blanks[16], tips[16];
    for(unsigned i=0;i<16;++i) {
        unsigned n=(i+1)*(count-1)/17;
        unsigned b0=unsigned(state.rate*(profiles[unsigned(selected)].raster==525 ? 8.3e-6 : 9.4e-6));
        unsigned b1=unsigned(state.rate*(profiles[unsigned(selected)].raster==525 ? 8.8e-6 : 10.4e-6));
        unsigned s0=unsigned(state.rate*1e-6),s1=unsigned(state.rate*3.5e-6);
        if(uint64_t(lines[n])+b1>frame.metadata().samples)return System::Unknown;
        if(!readWindow(frame,lines[n],b0,b1))return System::Unknown;
        std::sort(state.line->samples+b0,state.line->samples+b1);blanks[i]=state.line->samples[(b0+b1)/2];
        if(!readWindow(frame,lines[n],s0,s1))return System::Unknown;
        std::sort(state.line->samples+s0,state.line->samples+s1);tips[i]=state.line->samples[(s0+s1)/2];
    }
    std::sort(blanks,blanks+16);std::sort(tips,tips+16);
    float black=(blanks[7]+blanks[8])*.5f;
    const auto &profile=profiles[unsigned(selected)];
    float span=(black-(tips[7]+tips[8])*.5f)*profile.whitePerSync;
    black+=span*profile.setup;span*=1-profile.setup;
    if(span<=12)return System::Unknown;
    state.levels.observe(black,span,unsigned(selected),metadata.sequence,metadata.timestampUs);
    state.gain=int(std::lround(255*4096/state.levels.span));
    state.clipLevel=(255u*65536+unsigned(state.gain)-1)/unsigned(state.gain);
    state.blackQ=int(std::lround(state.levels.black*Q));
    return selected;
}
// Common row validation and burst-referenced phase recovery for HQ and Fast.
// Only a rejected row reads neighbours. Both must independently agree on the
// current carrier phase; PAL's neighbouring lines have the opposite V switch.
// Never carry evidence between records or hide a run of damaged displayed rows.
bool recoverRowPhase(const scope::FrameView &frame,uint32_t start,double &global,bool finalLine=false) {
    if(state.recovered>=4 || state.previousRecovered || start<(finalLine ? 2 : 1)*state.length ||
       (!finalLine && uint64_t(start)+state.length+state.burstEnd>frame.metadata().samples))return false;
    double estimates[2];
    for(unsigned i=0;i<2;++i) {
        // The last active PAL line can legitimately have no burst and no
        // following colour line. Only that boundary may use two preceding
        // independently validated bursts; ordinary rows keep two-sided recovery.
        const uint32_t at=finalLine ? start-(i+1)*state.length : i ? start+state.length : start-state.length;
        if(!readBurst(frame,at))return false;
        const auto b=burst(); // Same power/phase checks as an ordinary rendered row.
        if(b.power<9)return false;
        double phase=wrap(b.phase-Turn*state.frequency*at/state.rate);
        const double delta=wrap(phase-state.centre);
        if(std::abs(std::abs(delta)-(state.ntsc ? 0 : Pi/4))>.45)return false;
        if(!state.ntsc && (!finalLine || !i))phase+=delta<0 ? Pi/2 : -Pi/2;
        estimates[i]=phase;
    }
    const double difference=wrap(estimates[1]-estimates[0]);
    if(std::abs(difference)>.3)return false;
    global=wrap(estimates[0]+difference*.5);
    ++state.recovered; state.previousRecovered=true;
    return true;
}
__attribute__((noinline))
bool rowPhase(const scope::FrameView &frame,uint32_t start,unsigned width,bool fast,uint32_t &phase,int &sign,bool finalLine=false) {
    // Normal ZT703S plot RAM is deliberately uncached for DMA safety. Keep the
    // repeatedly read active coefficients with the CPU-only DTCM samples.
    // No MPU change, speculative capture prefetch, or extra DTCM allocation.
    if(state.cachedFilter!=unsigned(fast)) {
        phases(state.line->phase,fast ? state.line->fastLuma : state.line->luma,
               fast ? state.line->fastChroma : state.line->chroma,fast ? state.fastTaps : Taps);
        state.cachedFilter=unsigned(fast);
    }
    { cvbs_profile::Scope timer(cvbs_profile::Read);
      // Read only the active pixels and their FIR halo, not the unused line tail.
      const unsigned half=(fast ? state.fastTaps : Taps)/2;
      const unsigned needed=state.first+(width-1)*state.extent/width+half+3;
      if(start>=frame.metadata().samples || needed>state.length)return false;
      const unsigned available=std::min<unsigned>(needed,frame.metadata().samples-start);
      if(available<state.first+state.extent || !readWindow(frame,start,0,available))return false;
      // A capture may end in the filter halo after all displayed pixels. Extend
      // that final sample only; never invent missing active video or read past RAM.
      std::fill(state.line->samples+available,state.line->samples+needed,state.line->samples[available-1]); }
    auto b=burst();
    double global=wrap(b.phase-Turn*state.frequency*start/state.rate);
    double delta=wrap(global-state.centre);
    if(b.power<9 || std::abs(std::abs(delta)-(state.ntsc ? 0 : Pi/4))>.45) {
        if(!recoverRowPhase(frame,start,global,finalLine && b.power<9))return false;
        delta=wrap(global-state.centre);
        b.phase=wrap(global+Turn*state.frequency*start/state.rate);
    } else state.previousRecovered=false;
    sign=state.ntsc ? 1 : (delta<0 ? 1 : -1);
    const double base=b.phase-(state.ntsc ? Pi : Pi-sign*Pi/4);
    phase=phaseWord(base/Turn);
    return true;
}
// Load via memcpy to avoid alignment and aliasing assumptions. ARM emits LDR;
// Cortex-M7 supports these unaligned reads from normal DTCM, not device memory.
inline uint32_t pair(const int16_t *p) { uint32_t v;std::memcpy(&v,p,4);return v; }
inline int dot2(uint32_t a,uint32_t b,int sum) {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    asm("smlad %0, %1, %2, %0" : "+r"(sum) : "r"(a),"r"(b));
    return sum;
#else
    return sum+int(int16_t(a))*int(int16_t(b))+int(int16_t(a>>16))*int(int16_t(b>>16));
#endif
}
// prepare() accepts electrical spans >12 and <=255*2.5 ADC codes. The slow
// tracker stays between its observations, so gain is always 1638..87040.
// Saturating to 14 bits before multiplying therefore cannot overflow int32,
// and is already above the white clipping threshold. Two USATs replace the
// per-component sign/white branches, with the same 8-bit result.
inline int scaleClip(int value,unsigned gain,unsigned limit) {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    (void)limit;
    int result;
    asm("usat %[r], #14, %[v]\n\t"
        "mul %[r], %[r], %[g]\n\t"
        "usat %[r], #8, %[r], asr #16\n\t"
        : [r]"=&r"(result) : [v]"r"(value),[g]"r"(gain) : "cc");
    return result;
#else
    if(value<=0)return 0;
    if(unsigned(value)>=limit)return 255;
    return unsigned(value)*gain>>16;
#endif
}
__attribute__((noinline, optimize("O3")))
bool renderRow(uint16_t *dest,unsigned width,uint32_t phase,int sign,bool fast,int fraction) {
    auto &scratch=*state.line;auto &mixed=*state.mix;
    const unsigned taps=fast ? state.fastTaps : Taps,half=taps/2;
    const auto &filters=state.line->phase;
    if(width>256)return false;
    if(state.width!=width) {
        for(unsigned x=0;x<width;++x) {
            const unsigned at=state.first+x*state.extent/width;
            if(at<Half || at+Half>=state.length)return false;
            scratch.columns[x]=uint16_t(at);
        }
        state.width=width;
    }
    { cvbs_profile::Scope timer(cvbs_profile::Mix);
      // Only mix samples which a displayed pixel's FIR will consume.
      const unsigned begin=scratch.columns[0]-half-1,end=scratch.columns[width-1]+half+3;
      phase+=begin*state.step;
      mixLine(scratch.samples+begin,end-begin,scratch.quadrature,
              mixed.u+begin,mixed.v+begin,phase,state.step,sign>0 ? -1 : 0);
    }
    cvbs_profile::Scope filterTimer(cvbs_profile::FilterRgb);
    const int gain=state.gain,blackQ=state.blackQ;
    unsigned q=state.first*256+fraction+16, error=0;
    const unsigned step=state.extent*256/width, remainder=state.extent*256%width; const unsigned limit=state.clipLevel;
    for(unsigned x=0;x<width;++x) {
        const unsigned position=q>>5;
        q+=step;error+=remainder;
        if(error>=width) { error-=width; ++q; }
        const unsigned at=(position>>3)-half;
        const int16_t *cy=filters.y[position&7], *cc=filters.uv[position&7];
        int y=0,u=0,v=0;
        // Two signed 16-bit products per instruction. All accumulators fit int32:
        // ADC <=128, Q4 mixed <=4096, coefficient L1 sum <32768.
        for(unsigned k=0;k<taps;k+=2) {
            const auto c=pair(cc+k);
            y=dot2(pair(scratch.samples+at+k),pair(cy+k),y);
            u=dot2(pair(mixed.u+at+k),c,u);
            v=dot2(pair(mixed.v+at+k),c,v);
        }
        y=(y-blackQ)/1024;u/=Q;v/=Q;
        const int r=y+(v*4671)/4096,g=y-(u*1614+v*2379)/4096,b=y+(u*8309)/4096;
        const int R=scaleClip(r,gain,limit),G=scaleClip(g,gain,limit),B=scaleClip(b,gain,limit);
        dest[x]=uint16_t((R>>3)<<11 | (G>>2)<<5 | (B>>3));
    }
    return true;
}
bool row(const scope::FrameView &frame,uint32_t start,uint16_t *dest,unsigned width,bool fast,int fraction,bool finalLine) {
    if(state.last==System::Secam)return cvbs_secam::row(frame,start,nullptr,dest,width,fast);
    uint32_t phase;int sign;
    if(!dest || !width || width>256 || !rowPhase(frame,start,width,fast,phase,sign,finalLine))return false;
    return renderRow(dest,width,phase,sign,fast,fraction);
}
__attribute__((noinline, optimize("O3")))
bool renderAreaRow(int16_t *dest,unsigned width,uint32_t phase,int sign,int fraction) {
    auto &scratch=*state.line;auto &mixed=*state.mix;
    const unsigned taps=Taps,half=taps/2;
    const auto &filters=state.line->phase;
    if(width>256)return false;
    if(state.width!=width) {
        for(unsigned x=0;x<width;++x) {
            const unsigned at=state.first+x*state.extent/width;
            if(at<Half || at+Half>=state.length)return false;
            scratch.columns[x]=uint16_t(at);
        }
        state.width=width;
    }
    { cvbs_profile::Scope timer(cvbs_profile::Mix);
      // Only mix samples which a displayed pixel's FIR will consume.
      const unsigned begin=scratch.columns[0]-half-1,end=scratch.columns[width-1]+half+3;
      phase+=begin*state.step;
      mixLine(scratch.samples+begin,end-begin,scratch.quadrature,
              mixed.u+begin,mixed.v+begin,phase,state.step,sign>0 ? -1 : 0);
    }
    cvbs_profile::Scope filterTimer(cvbs_profile::FilterRgb);
    const int blackQ=state.blackQ;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    if(width==256) {
        const unsigned q=state.first*256+fraction+16;
        firLuma256(scratch.samples,&filters.y[0][0],dest,q,state.extent,blackQ);
        firChroma128(mixed.u,&filters.uv[0][0],dest+256,q,state.extent*2);
        return true;
    }
#endif
    unsigned q=state.first*256+fraction+16, error=0;
    const unsigned step=state.extent*256/width, remainder=state.extent*256%width;
    const unsigned chromaWidth=(width+1)/2;
    for(unsigned x=0;x<width;++x) {
        const unsigned position=q>>5;
        q+=step;error+=remainder;
        if(error>=width) { error-=width; ++q; }
        const unsigned at=(position>>3)-half;
        const int16_t *cy=filters.y[position&7];
        const int y=firLuma26(scratch.samples+at,cy);
        dest[x]=int16_t((y-blackQ)/1024);
    }
    q=state.first*256+fraction+16;error=0;
    const unsigned uvStep=state.extent*512/width, uvRemainder=state.extent*512%width;
    for(unsigned x=0;x<chromaWidth;++x) {
        const unsigned position=q>>5;
        q+=uvStep;error+=uvRemainder;
        if(error>=width) { error-=width; ++q; }
        const unsigned at=(position>>3)-half;
        const int16_t *cc=filters.uv[position&7];
        int u=0,v=0;
        firChroma26(mixed.u+at,mixed.v+at,cc,u,v);
        dest[width+x]=int16_t(u/Q);dest[width+chromaWidth+x]=int16_t(v/Q);
    }
    // Keep chroma on its native half-width grid through vertical accumulation.
    // Interpolate once per output row, not once per contributing source line.
    return true;
}
bool combAvailable() {
    return state.line && state.mix && state.last>System::Unknown && state.last<System::Secam &&
           state.length>0 && state.length<=cvbs_comb::MixLimit;
}
bool rowLinear(const scope::FrameView &frame,uint32_t start,int16_t *dest,unsigned width,int fraction,bool finalLine) {
    if(state.last==System::Secam)return cvbs_secam::row(frame,start,dest,nullptr,width);
    uint32_t phase;int sign;
    if(!dest || !width || width>256 || !rowPhase(frame,start,width,false,phase,sign,finalLine))return false;
    if(!renderAreaRow(dest,width,phase,sign,fraction))return false;
    // rowPhase bounds the complete read/mix/FIR halo by state.length. The
    // retained tails are touched only when that whole range fits below them.
    if(combAvailable()) {
        cvbs_profile::Scope timer(cvbs_profile::FilterRgb);
        comb.process(dest,width,start,state.length,state.ntsc && state.last!=System::Ntsc443,
                     *state.mix,state.line->combLuma);
    }
    return true;
}
// One RGB conversion per output pixel, after area averaging all source lines.
// Each sum is a convex combination of signed int16 samples with positive
// integer weights. floor(65536/weight) therefore keeps sum*reciprocal within
// signed 32 bits, including -32768. Avoid three 64-bit multiplies per pixel.
// At the supported (<512 weight) footprints, gain error is below 0.8%.
__attribute__((noinline, optimize("O3")))
void finishRow(const int32_t *sum,unsigned weight,uint16_t *dest,unsigned width) {
    cvbs_profile::Scope timer(cvbs_profile::Finish);
    const int reciprocal=int(65536/weight);
    const unsigned cw=(width+1)/2;
    for(unsigned x=0;x<width;++x) {
        const int y=(sum[x]*reciprocal)>>16;
        const unsigned at=x/2, next=std::min(at+1,cw-1);
        int u=sum[width+at],v=sum[width+cw+at];
        if(x&1) {u=(u+sum[width+next])/2;v=(v+sum[width+cw+next])/2;}
        u=(u*reciprocal)>>16;v=(v*reciprocal)>>16;
        const int rr=scaleClip(y+v*4671/4096,state.gain,state.clipLevel);
        const int gg=scaleClip(y-(u*1614+v*2379)/4096,state.gain,state.clipLevel);
        const int bb=scaleClip(y+u*8309/4096,state.gain,state.clipLevel);
        dest[x]=uint16_t((rr>>3)<<11 | (gg>>2)<<5 | (bb>>3));
    }
}
// Reuse the borrowed line scratch; no extra full line or framebuffer allocation.
__attribute__((noinline,optimize("O3")))
bool monoFraction(const scope::FrameView &frame,uint32_t start,uint32_t span,
                  uint8_t *dest,unsigned width,const uint8_t *levels,int fraction,bool filter) {
    if(!width || !start || span+2>MaxLine || uint64_t(start)+span+1>frame.metadata().samples)return false;
    const bool smooth=filter && width<=256 && span>=width && start>=5 && span+10<=MaxLine &&
        uint64_t(start)+span+5<=frame.metadata().samples && fraction>=-256 && fraction<=256;
    // One bank/ring reader for both paths; only the cached halo width differs.
    const unsigned margin=smooth ? 5 : 1, count=span+2*margin;
    auto cursor=frame.cursor(state.input,start-margin);unsigned n=0;
    auto *s=state.line->samples;
    if(cursor.run(count,[&](int16_t v){s[n++]=v;})!=count)return false;
    if(smooth) {cvbs_mono::resample(s,dest,levels,span,width,fraction);return true;}
    unsigned pos=256+fraction,error=0;
    const unsigned step=span*256/width, remainder=span*256%width;
    for(unsigned x=0;x<width;++x) {
        const unsigned i=pos>>8, f=pos&255;
        const int value=(s[i]*(256-int(f))+s[i+1]*int(f)+32768+128)/256-128;
        dest[x]=levels[unsigned(value+128)];
        pos+=step; error+=remainder;
        if(error>=width) { error-=width; ++pos; }
    }
    return true;
}
void source(scope::Channel channel) { state.input=channel; }
void system(System preference) { state.preference=unsigned(preference)<SystemCount ? preference : System::Unknown; }
uint16_t raster(System system) { return unsigned(system)<SystemCount ? profiles[unsigned(system)].raster : 0; }
void levels(System system,uint16_t raster,int blank,int tip,int &black,int &white) {
    if(system==System::Unknown || unsigned(system)>=SystemCount) system=raster==525 ? System::Ntsc : System::Pal;
    const auto &p=profiles[unsigned(system)];
    const float span=std::max(4.f,(blank-tip)*p.whitePerSync);
    black=int(std::lround(blank+span*p.setup));white=int(std::lround(blank+span));
}
void invalidate(){comb.reset();cvbs_secam::invalidate();state.rateKey=0;state.last=System::Unknown;state.cachedFilter=255;state.levels={};}
void bind(scope::VideoLineScratch *line,scope::VideoMixScratch *mix) {
#ifndef __arm__
    // Standalone host replay owns scratch. Hardware borrows exclusively from Model.
    static scope::VideoLineScratch hostLine;
    static scope::VideoMixScratch hostMix;
    if(!line)line=&hostLine;
    if(!mix)mix=&hostMix;
#endif
    if(state.line!=line || state.mix!=mix)invalidate();
    state.line=line;state.mix=mix;cvbs_secam::bind(line,mix);
}
}
