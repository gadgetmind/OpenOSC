#include "openosc/ui/scope/cvbs_poc.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
#include "openosc/ui/scope/cvbs_profile.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

// The histogram is needed only while acquiring levels, not by the locked scan.
// Keep it with the plot workspace instead of reducing DTCM's stack reserve.
// NOLOAD on the instrument: decodeImpl clears it before counting any samples.
#if !defined(__arm__)
#define CVBS_LEVEL_STORAGE
#elif defined(OPENOSC_GD32H737)
#define CVBS_LEVEL_STORAGE __attribute__((section(".gd32_cpu_axi.plot")))
#else
#define CVBS_LEVEL_STORAGE __attribute__((section(".scope_plot")))
#endif

namespace openosc::plot::cvbs_poc {
namespace {
uint8_t *image = nullptr;
alignas(32) uint32_t histogram[256] CVBS_LEVEL_STORAGE;
uint32_t lines[640];
bool ready = false, rgb = false;
ColourMode colour=ColourMode::Fast;
scope::Channel input=scope::Channel::Ch1;
cvbs_colour::System preference=cvbs_colour::System::Unknown;
bool haveThreshold = false;
int previousThreshold = 0, lockedBlack = 0, lockedWhite = 0;
uint32_t lockedRate = 0, lockedScale = 0;
double lockedZero = 0;

SignalInfo signal;
// Two consecutive V boundaries in one capture provide scan evidence. A single
// boundary permits a partial preview but cannot prove rate or scan type. Three
// distinct records must agree; a held record adds no evidence.
struct InterlaceHistory {
    uint32_t sequence=0;
    uint16_t family=0;
    uint8_t agreeing=0, uncertain=0, kind=0;
    bool seen=false;
    uint8_t update(uint32_t seq, uint16_t raster, uint8_t evidence) {
        if (family!=raster) { *this={}; family=raster; }
        if (seen && sequence==seq) return agreeing>=3 ? kind : 0;
        sequence=seq; seen=true;
        if (evidence) {
            if (kind!=evidence) { kind=evidence; agreeing=0; }
            if (agreeing<3) ++agreeing;
            uncertain=0;
        } else if (++uncertain>=8) { agreeing=0; uncertain=8; }
        return agreeing>=3 ? kind : 0;
    }
} interlace;
int quantile(uint32_t n, unsigned percent) {
    const uint32_t target = uint32_t((uint64_t(n) * percent + 99) / 100);
    uint32_t total = 0;
    for (unsigned i=0;i<256;++i) { total += histogram[i]; if(total >= target) return int(i)-128; }
    return 127;
}
struct ScanLimits {
    uint32_t broadMin, broadMax, lineMin, lineMax, firstLine, groupGap, linePeriod, window, trackingEnd;
};
struct ScanResult {
    uint32_t nlines=0, group1=0, group2=0;
    uint8_t field1=0, field2=0, broad1=0, broad2=0;
    bool complete2=false;
};

// Sample the capture at a bounded interval; refine detected pulse edges against
// the original samples. FrameView keeps bank and glitch handling in one place.
template<bool Count, bool Sync>
__attribute__((noinline, optimize("O3")))
bool scan(const scope::FrameView &frame, int threshold, const ScanLimits &limit, ScanResult &result, uint32_t stride, bool track=false) {
    uint32_t start=0, group1=0, lastBroadStart=0, nextLine=0;
    bool inPulse=false, haveGroup=false, seenHigh=false;
    // As in Video Trigger, an initial run of broad pulses is not a new field.
    // A complete intervening non-broad pulse must precede its first broad pulse.
    bool lastBroad=true, haveLine=false;
    uint32_t lastLine=0, period=limit.linePeriod;
    result={};
    const uint32_t samples=frame.metadata().samples;
    for (uint32_t i=0;i<samples && (Count || !result.complete2);i+=stride) {
        if constexpr (Sync && !Count) {
            if (track && nextLine && !inPulse && i < group1 + limit.trackingEnd) {
                while (nextLine + limit.window < i && nextLine < group1 + limit.trackingEnd)
                    nextLine += limit.linePeriod;
                if (nextLine < group1 + limit.trackingEnd && i + limit.window < nextLine) {
                    const uint32_t target = nextLine - limit.window;
                    i += ((target-i)/stride)*stride;
                    if (i>=samples) break; // A predicted next H window may lie beyond a short record.
                }
            }
        }
        int16_t v;
        if (!frame.signedCode(input,i,v)) return false;
        if constexpr (Count) ++histogram[unsigned(v+128)];
        if constexpr (Sync) {
            if (result.complete2) continue;
            const bool low=v<threshold;
            // Do not classify the truncated first pulse if capture began low.
            if (!seenHigh) { seenHigh=!low; continue; }
            if (low==inPulse) continue;
            uint32_t edge=i;
            if (i>=stride) for (uint32_t j=i-stride+1;j<i;++j) {
                int16_t sample;
                if (!frame.signedCode(input,j,sample)) return false;
                if ((sample<threshold)==low) { edge=j; break; }
            }
            if (low) { start=edge; inPulse=true; }
            else {
                inPulse=false;
                const uint32_t width=edge-start;
                const bool broad=width>limit.broadMin && width<limit.broadMax;
                const bool horizontal=width>limit.lineMin && width<limit.lineMax;
                if (broad && !lastBroad) {
                    uint8_t parity=0;
                    if (haveLine && start-lastLine<=8*period) {
                        const uint32_t delta=2*(start-lastLine);
                        const uint32_t halves=(delta+period/2)/period;
                        const uint32_t ideal=halves*period;
                        const uint32_t error=delta>ideal ? delta-ideal : ideal-delta;
                        if (error<=period/8) parity=(halves&1) ? 2 : 1;
                    }
                    if (!haveGroup || (start-lastBroadStart>limit.groupGap && result.broad1<3)) {
                        group1=start; result.group1=start; result.field1=parity; haveGroup=true;
                        result.broad1=0;
                    } else if (start-lastBroadStart>limit.groupGap) {
                        result.group2=start; result.field2=parity;
                    }
                }
                // Remember every broad pulse to distinguish groups separated by a field.
                if (broad) {
                    if (haveGroup) {
                        auto &count=result.group2 ? result.broad2 : result.broad1;
                        if (count<255) ++count;
                    }
                    lastBroadStart=start;
                } else if (result.group2) result.complete2=true;
                if (horizontal) {
                    if (haveLine) {
                        const uint32_t delta=start-lastLine;
                        if (delta>limit.linePeriod*4/5 && delta<limit.linePeriod*6/5) period=delta;
                    }
                    lastLine=start; haveLine=true;
                    // Keep the prefix too: a short record can end midway through the picture.
                    // Only this record's samples may fill its other rows.
                    if (!result.group2 && result.nlines<640) {
                        lines[result.nlines++]=start;
                        if (track && haveGroup && start>group1+limit.firstLine && start<group1+limit.trackingEnd)
                            nextLine=start+period;
                    }
                }
                lastBroad=broad;
            }
        }
    }
    return true;
}
// Select the bank/correction path once per mono row, at local O3. Other views
// keep their existing compiler policy and FrameView remains the sole reader.
__attribute__((noinline,optimize("O3")))
bool monoRow(const scope::FrameView &frame,uint32_t start,uint32_t span,uint8_t *dest,const uint8_t *levels) {
    auto cursor=frame.cursor(input,start);unsigned x=0;
    return cursor.sampled(span,Width,[&](int16_t v){dest[x++]=levels[unsigned(v+128)];})==Width;
}

}
ColourMode colourMode() { return colour; }
void colourMode(ColourMode mode) { if(colour!=mode) { colour=mode; reset(); } }
bool colourActive() { return ready && rgb; }
const uint8_t *pixels() { return image; }
bool valid() { return ready; }
void reset() {
    cvbs_colour::invalidate();
    interlace={};
    ready=false; signal={}; haveThreshold=false;
}
void source(scope::Channel channel) {
    if (channel != input) { input=channel; reset(); }
    cvbs_colour::source(channel);
}
void system(cvbs_colour::System selected) {
    if(selected!=preference) { preference=selected; reset(); }
    cvbs_colour::system(selected);
}
const SignalInfo &signalInfo() { return signal; }
static bool decodeImpl(const scope::FrameView &frame, uint8_t *storage, size_t size) {
    ready = false; rgb=false; signal={};
    if (!storage || size < Width * Height) return false;
    image = storage;
    const auto &m = frame.metadata();
    if (!frame.valid() || !m.channels[unsigned(input)].enabled || !m.samplesPerSecond.valid() || m.samples < 40000) return false;
    const double rate = m.samplesPerSecond.value();
    if (rate < 2000000 || rate > 30000000) return false;
    const uint32_t broadMin = uint32_t(rate * .000020), lineMin = uint32_t(rate * .0000035);
    // Comparisons remain strict, including when a limit falls between sample points.
    const double broadUpper = rate * .000035, lineUpper = rate * .0000065;
    const uint32_t broadMax = uint32_t(broadUpper) + (broadUpper > uint32_t(broadUpper));
    const uint32_t lineMax = uint32_t(lineUpper) + (lineUpper > uint32_t(lineUpper));
    const uint32_t firstLine = uint32_t(rate * .001), groupGap = uint32_t(uint64_t(rate) * 5 / 1000);
    // Resume a full sync scan before the shorter 525-line vertical interval;
    // predicted H-only windows must not skip its equalising/broad pulses.
    const ScanLimits limit{broadMin,broadMax,lineMin,lineMax,firstLine,groupGap,
        uint32_t(rate*.000064+.5), uint32_t(rate*.000010+.5), uint32_t(rate*.015)};
    ScanResult result;
    const uint32_t stride = rate >= 8000000 ? 4 : rate >= 4000000 ? 2 : 1;
    const uint32_t counted = (m.samples + stride - 1) / stride;
    const uint32_t rateKey=uint32_t(rate+.5);
    if (haveThreshold && (lockedRate!=rateKey || lockedScale!=m.channels[unsigned(input)].millivoltsPerDivision ||
                          lockedZero!=m.channels[unsigned(input)].zeroCode)) { haveThreshold=false; interlace={}; }
    const bool acquiring = !haveThreshold;
    { cvbs_profile::Scope timer(cvbs_profile::Threshold);
    if (!haveThreshold) {
        std::memset(histogram,0,sizeof histogram);
        if (!scan<true,false>(frame,0,limit,result,stride)) return false;
        previousThreshold=quantile(counted,2)+8;
        lockedBlack=quantile(counted,25); lockedWhite=quantile(counted,98);
        if (lockedWhite<=previousThreshold+3) return false;
        lockedRate=rateKey; lockedScale=m.channels[unsigned(input)].millivoltsPerDivision; lockedZero=m.channels[unsigned(input)].zeroCode;
        haveThreshold=true;
    }
    }
    // Sample sync more sparsely at high rates, then refine each edge at full resolution.
    // Keep the original stride for fallback on a weak or noisy signal.
    const uint32_t syncStride = rate >= 8000000 ? stride * 2 : stride;
    { cvbs_profile::Scope timer(cvbs_profile::Sync);
    if (!scan<false,true>(frame,previousThreshold,limit,result,syncStride,true)) return false;
    // A confirmed broad-pulse train and a useful run of H sync suffice for a
    // partial preview. A second complete boundary is needed for measured V timing.
    if (result.broad1 < 3 || result.nlines < 64) {
        if (!scan<false,true>(frame,previousThreshold,limit,result,stride,false)) return false;
        if (result.broad1 < 3 || result.nlines < 64) {
            haveThreshold=false;
            return acquiring ? false : decodeImpl(frame,storage,size);
        }
    }
    }
    const uint32_t offset=uint32_t(rate*12e-6), span=uint32_t(rate*50e-6);
    if (span < Width) return false;
    while (result.nlines && uint64_t(lines[result.nlines-1])+offset+span >= m.samples) --result.nlines;
    // Estimate H from accepted pulse spacings on both sides of V, excluding
    // equalising gaps and missed pulses. No assumption of precisely 64 us.
    uint64_t lineTotal=0; unsigned periods=0;
    for (uint32_t i=1;i<result.nlines;++i) {
        const uint32_t d=lines[i]-lines[i-1];
        if (d > limit.linePeriod*4/5 && d < limit.linePeriod*6/5) { lineTotal+=d; ++periods; }
    }
    if (periods<60) return false;
    const double lineSamples=double(lineTotal)/periods;
    SignalInfo info;
    info.lineHz=uint32_t(rate/lineSamples+.5);
    if (info.lineHz<15000 || info.lineHz>16300) return false;
    const bool interval=result.complete2 && result.broad2>=3;
    const uint32_t field=interval ? result.group2-result.group1 : 0;
    uint16_t pictureRaster=0;
    uint8_t evidence=0; // 1: interlaced, 2: progressive-like 15 kHz console scan.
    if (interval) {
        if (field<rate*.015 || field>rate*.025) return false;
        info.fieldMilliHz=uint32_t(rate*1000/field+.5);
        if (info.fieldMilliHz>=49000 && info.fieldMilliHz<=51000) pictureRaster=625;
        else if (info.fieldMilliHz>=59000 && info.fieldMilliHz<=61000) pictureRaster=525;
        if (!pictureRaster) return false;
        const double count=double(field)/lineSamples;
        const double half=pictureRaster/2.0;
        const bool exact=count>=half-.175 && count<=half+.175;
        if (exact) info.rasterLines=pictureRaster;
        const bool phases=result.field1 && result.field2;
        if (exact && phases && result.field1!=result.field2) evidence=1;
        // Missing/split broad pulses can move a boundary by half a line. Do not
        // mislabel that damaged interlace as 240p/288p: require matching complete
        // trains and same H phase, as well as a whole-line period.
        const unsigned whole=unsigned(count+.5);
        if (phases && result.field1==result.field2 &&
            result.broad1==result.broad2 && (result.broad1==5 || result.broad1==6) &&
            (whole==pictureRaster/2u || whole==pictureRaster/2u+1) &&
            count>=whole-.175 && count<=whole+.175) {
            info.rasterLines=uint16_t(whole); evidence=2;
        }
        if (!result.field2 || result.field1!=result.field2) info.field=result.field1;
    }
    info.measured=true; // H is measured even when this capture cannot measure V.
    info.partial=!interval;
    const bool wantColour=colour!=ColourMode::Off && size>=Width*Height*2;
    // Use an uninterrupted normal-H run for burst identification; don't seed it
    // with a prefix which ends in equalising pulses or a truncated final line.
    unsigned first=0,end=result.nlines;
    while (first<end && lines[first]<result.group1+firstLine) ++first;
    if (interval) while (end>first && lines[end-1]+firstLine>=result.group2) --end;
    if (end-first<20) {
        first=0; end=result.nlines;
        while (end && lines[end-1]+firstLine>=result.group1) --end;
    }
    info.system=cvbs_colour::prepare(frame,lines+first,end-first,pictureRaster,wantColour);
    // With one boundary, choose geometry from burst evidence or the nearest H
    // timing. This is only a preview choice: V/raster/scan readouts remain unknown.
    if (!pictureRaster) pictureRaster=info.system==cvbs_colour::System::Ntsc ? 525 :
        info.system==cvbs_colour::System::Pal ? 625 : info.lineHz>15680 ? 525 : 625;
    if (acquiring && end>first) {
        // Picture percentiles cannot locate black in an all-white or all-black
        // frame. Sample known blanking instead; retain these levels while locked.
        int16_t blanks[8],tip=0;
        for (unsigned i=0;i<8;++i) {
            const uint32_t at=lines[first+(end-first-1)*i/7];
            if (!frame.signedCode(input,at+uint32_t(rate*(pictureRaster==525 ? 8.5e-6 : 9.5e-6)),blanks[i])) return false;
        }
        std::sort(blanks,blanks+8); lockedBlack=(blanks[3]+blanks[4])/2;
        if (lockedWhite<=lockedBlack+3) {
            if (!frame.signedCode(input,lines[first]+uint32_t(rate*2e-6),tip)) return false;
            lockedWhite=lockedBlack+std::max(4,(lockedBlack-tip)*7/3);
        }
    }
    const int black=lockedBlack, white=lockedWhite;
    const uint32_t lineQ=uint32_t(lineSamples*65536+.5);
    const uint32_t fieldSpan=interval ? field : uint32_t(lineSamples*pictureRaster/2+.5);
    const unsigned topLines=pictureRaster==525 ? 17 : 20, pictureLines=pictureRaster==525 ? 225 : 275;
    uint8_t levels[256];
    for (unsigned i=0;i<256;++i) levels[i] = uint8_t(std::clamp((int(i)-128-black)*255/(white-black),0,255));
    uint32_t rows[Height];
    unsigned selected=0,covered=0;
    bool wrapped=false;
    for (unsigned y=0;y<Height;++y) {
        int64_t target=result.group1+(uint64_t(topLines*Height+y*pictureLines)*lineQ/Height>>16);
        if (!interval && target+offset+span>=m.samples) {
            // Join only adjacent portions present in this capture. The preview
            // is still marked partial because the interval was not measured.
            target-=fieldSpan;
            if (!wrapped) { selected=0; wrapped=true; }
        }
        rows[y]=UINT32_MAX;
        if (target<0 || target+offset+span>=m.samples) continue;
        while (selected+1<result.nlines && uint64_t(lines[selected])+lines[selected+1]<uint64_t(target)*2) ++selected;
        const int64_t distance=int64_t(lines[selected])-target;
        if (distance < -int64_t(lineSamples) || distance > int64_t(lineSamples)) continue;
        rows[y]=lines[selected]; ++covered;
    }
    if (covered<Height/4) { haveThreshold=false; return false; }
    info.partial |= covered<Height;
    auto render=[&](bool useColour) {
        for(unsigned y=0;y<Height;++y) {
            const uint32_t startLine=rows[y];
            if(startLine==UINT32_MAX) {
                std::memset(image+y*Width*(useColour ? 2 : 1),0,Width*(useColour ? 2 : 1));
                continue;
            }
            if(useColour) {
                if(!cvbs_colour::row(frame,startLine,reinterpret_cast<uint16_t*>(image)+y*Width,Width,colour==ColourMode::Fast)) return false;
            } else {
                cvbs_profile::Scope timer(cvbs_profile::Mono);
                if(!monoRow(frame,startLine+offset,span,image+y*Width,levels))return false;
            }
        }
        return true;
    };
    if(wantColour && info.system!=cvbs_colour::System::Unknown) rgb=render(true);
    // Isolated burst errors get bounded neighbour recovery inside row(). If
    // that evidence also fails, return the entire picture to mono.
    if(!rgb && !render(false)) return false;
    const uint8_t scanKind=interlace.update(m.sequence,pictureRaster,evidence);
    info.interlaced=interval && scanKind==1;
    info.progressive=interval && scanKind==2 && info.rasterLines && info.rasterLines<400;
    signal=info; ready=true; return true;
}
bool decode(const scope::FrameView &frame, uint8_t *storage, size_t size,
            scope::VideoLineScratch *line, scope::VideoMixScratch *mix) {
    cvbs_colour::bind(line,mix);
    cvbs_profile::clear();
    const bool good=decodeImpl(frame,storage,size);
    if (!good) interlace={};
    return good;
}

}
