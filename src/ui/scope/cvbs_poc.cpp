#include "openosc/ui/scope/cvbs_config.hpp"
#include "openosc/ui/scope/cvbs_poc.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
#include "openosc/ui/scope/cvbs_secam.hpp"
#include "openosc/ui/scope/cvbs_area.hpp"
#include "openosc/ui/scope/cvbs_profile.hpp"
#include "openosc/ui/scope/cvbs_readout.hpp"
#include "openosc/ui/scope/cvbs_field_lock.hpp"
#include "openosc/acquisition/cvbs_capture_sync.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace openosc::plot::cvbs_poc {
namespace {
uint8_t *image = nullptr;
// CPU-only borrowed FFT mean: histogram first, then sync positions.
uint32_t *lines=nullptr;
uint8_t scanProfile=0; // PAL/NTSC first; legacy profiles are tried only after rejection.
// Exclusive CVBS workspace, NOLOAD on target; no extra capture or framebuffer.
scope::VideoAreaScratch *areaScratch=nullptr;
bool ready = false, rgb = false;
uint32_t pictureRevision=0;
Position picturePosition;
ColourMode colour=ColourMode::High;
scope::Channel input=scope::Channel::Ch1;
cvbs_colour::System preference=cvbs_colour::System::Unknown;
bool haveThreshold = false;
bool liveLevels = true;
#if OPENOSC_CVBS_CAPTURE_SYNC
bool observeCapture=false;
#endif
int previousThreshold = 0, lockedBlack = 0, lockedWhite = 0;
uint32_t lockedRate = 0, lockedScale = 0;
uint16_t levelKey=0;
double lockedZero = 0;

SignalInfo signal;
ReadoutHistory readout;
#if OPENOSC_CVBS_FIELD_LOCK
FieldGate fieldGate;
uint8_t wantedField=1; // HQ starts on a consistent field; Fast ignores the preference.
bool deferred=false, canDefer=false, fallback=false;
#endif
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
// Geometry for HQ's short-record join, separate from measured/readout metadata.
// Learn only from two unambiguous V boundaries; a phase label alone does not
// distinguish interlaced video from a console repeating one progressive field.
struct PictureGeometry {
    uint16_t family=0, halfLines=0;
    uint8_t kind=0, phase=0;
    void update(uint16_t raster, bool interval, uint8_t evidence, uint16_t lines, uint8_t field) {
        if (family!=raster || interval || (kind==2 && field && field!=phase)) {
            *this={}; family=raster;
        }
        if (interval && evidence) {
            kind=evidence; phase=field;
            halfLines=evidence==1 ? raster : uint16_t(lines*2);
        }
    }
} geometry;
int quantile(uint32_t n, unsigned percent) {
    const uint32_t target = uint32_t((uint64_t(n) * percent + 99) / 100);
    uint32_t total = 0;
    for (unsigned i=0;i<256;++i) { total += lines[i]; if(total >= target) return int(i)-128; }
    return 127;
}
struct ScanLimits {
    uint32_t broadMin, broadMax, lineMin, lineMax, firstLine, groupGap, linePeriod, window, trackingEnd;
    unsigned minimumBroad=3;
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
        if constexpr (Count) ++lines[unsigned(v+128)];
        if constexpr (Sync) {
            if (result.complete2) continue;
            const bool low=v<threshold;
            // Do not classify the truncated first pulse if capture began low.
            if (!seenHigh) { seenHigh=!low; continue; }
            if (low==inPulse) continue;
            // A single high sample inside sync is not its trailing edge. Only
            // transitions pay for this confirmation; the sparse scan and H/V
            // width limits stay unchanged. Do not read past a truncated record.
            if (!low) {
                int16_t next;
                if (i+1>=samples) break;
                if (!frame.signedCode(input,i+1,next)) return false;
                if (next<threshold) continue;
            }
            uint32_t edge=i;
            if (i>=stride) for (uint32_t j=i-stride+1;j<i;++j) {
                int16_t sample;
                if (!frame.signedCode(input,j,sample)) return false;
                if ((sample<threshold)==low) {
                    // Refinement may meet an earlier one-sample excursion too.
                    if (!low) {
                        int16_t next;
                        if (!frame.signedCode(input,j+1,next)) return false;
                        if (next<threshold) continue;
                    }
                    edge=j; break;
                }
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
                    if (!haveGroup || (start-lastBroadStart>limit.groupGap && result.broad1<limit.minimumBroad)) {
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
                    if (!result.group2 && result.nlines<832) {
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
// Experimental Q8 threshold crossing relative to the first low sample.
int edgeFraction(const scope::FrameView &frame,uint32_t start) {
    int16_t a,b;
    if (!start || !frame.signedCode(input,start-1,a) ||
        !frame.signedCode(input,start,b) || a<=b) return 0;
    return std::clamp((previousThreshold-b)*256/(a-b),0,256)*-1;
}
// Select the bank/correction path once per mono row, at local O3. Other views
// keep their existing compiler policy and FrameView remains the sole reader.
__attribute__((noinline,optimize("O3")))
bool monoRow(const scope::FrameView &frame,uint32_t start,uint32_t span,uint8_t *dest,const uint8_t *levels,int fraction,bool filter) {
    return cvbs_colour::monoFraction(frame,start,span,dest,Width,levels,fraction,filter);
}

}
static bool fullImage=false;
void fullPicture(bool enabled) {
    if(fullImage!=enabled) { fullImage=enabled; ready=false; ++pictureRevision; }
#if OPENOSC_CVBS_CAPTURE_SYNC
    scope::cvbsCaptureSync.fullPicture(enabled);
#endif
}
bool fullPicture() { return fullImage; }
Position position() { return picturePosition; }
void position(Position p) {
    const unsigned raster=signal.rasterLines==262 || signal.rasterLines==263 ? 525 :
        signal.rasterLines==312 || signal.rasterLines==313 ? 625 :
        signal.rasterLines ? signal.rasterLines : signal.lineHz>15680 ? 525 : 625;
    const auto w=horizontalWindow(raster);
    p.horizontal=std::clamp(p.horizontal,-w.limit,w.limit);
    p.vertical=std::clamp(p.vertical,-32,32);
    if(p.horizontal==picturePosition.horizontal && p.vertical==picturePosition.vertical)return;
    picturePosition=p; ready=false; ++pictureRevision;
}
ColourMode colourMode() { return colour; }
void colourMode(ColourMode mode) { if(colour!=mode) { colour=mode; reset(); } }
bool colourActive() { return ready && rgb; }
const uint8_t *pixels() { return image; }
bool valid() { return ready; }
uint32_t revision() { return pictureRevision; }
void reset() {
    ++pictureRevision;
#if OPENOSC_CVBS_CAPTURE_SYNC
    scope::cvbsCaptureSync.forget();
#endif
    cvbs_colour::invalidate();
    interlace={};
    geometry={};
    ready=false; signal={}; haveThreshold=false; scanProfile=0;
    readout.clear();
#if OPENOSC_CVBS_FIELD_LOCK
    fieldGate.reset(); deferred=canDefer=fallback=false;
#endif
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
const SignalInfo &displayInfo() { return readout.info(); }
#if OPENOSC_CVBS_FIELD_LOCK
uint8_t preferredField() { return wantedField; }
void preferredField(uint8_t field) {
    wantedField=field<=2 ? field : 0;
    reset();
}
bool fieldDeferred() { return deferred; }
bool fieldFallback() { return fallback; }
#endif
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
    ScanLimits limit{broadMin,broadMax,lineMin,lineMax,firstLine,groupGap,
        uint32_t(rate*.000064+.5), uint32_t(rate*.000010+.5), uint32_t(rate*.015)};
    const ScanLimits ordinary=limit;
    auto limits=[&](unsigned profile) {
        if (!profile) return ordinary;
        const bool a=profile==1;
        return ScanLimits{uint32_t(rate*(a ? 37e-6 : 18e-6)),uint32_t(rate*(a ? 43e-6 : 22e-6)),
            uint32_t(rate*(a ? 8e-6 : 2e-6)),uint32_t(rate*(a ? 11e-6 : 3e-6)),firstLine,groupGap,
            uint32_t(rate/(a ? 10125 : 20475)+.5),uint32_t(rate*6e-6+.5),uint32_t(rate*.017), a ? 3u : 1u};
    };
    limit=limits(scanProfile);
    ScanResult result;
    const uint32_t stride = rate >= 8000000 ? 4 : rate >= 4000000 ? 2 : 1;
    const uint32_t counted = (m.samples + stride - 1) / stride;
    const uint32_t rateKey=uint32_t(rate+.5);
    if (haveThreshold && (lockedRate!=rateKey || lockedScale!=m.channels[unsigned(input)].millivoltsPerDivision ||
                          lockedZero!=m.channels[unsigned(input)].zeroCode)) { reset(); }
    const bool acquiring = !haveThreshold;
    { cvbs_profile::Scope timer(cvbs_profile::Threshold);
    if (!haveThreshold) {
        cvbs_colour::invalidate(); // Reacquiring sync also establishes fresh electrical levels.
        std::memset(lines,0,256*sizeof(*lines));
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
    if (result.broad1 < limit.minimumBroad || result.nlines < 64) {
        if (!scan<false,true>(frame,previousThreshold,limit,result,stride,false)) return false;
        if (result.broad1 < limit.minimumBroad || result.nlines < 64) {
            bool found=false;
            for(unsigned trial=0;trial<3;++trial) {
                if(trial==scanProfile)continue;
                const auto candidate=limits(trial);
                if(!scan<false,true>(frame,previousThreshold,candidate,result,stride,false))return false;
                if(result.broad1>=candidate.minimumBroad && result.nlines>=64) {scanProfile=trial;limit=candidate;found=true;break;}
            }
            if(!found) {
                haveThreshold=false;
                return acquiring ? false : decodeImpl(frame,storage,size);
            }
        }
    }
    }
    const uint16_t legacyRaster=scanProfile==1 ? 405 : scanProfile==2 ? 819 : 0;
    const uint32_t span=uint32_t(rate*horizontalWindow(legacyRaster).spanNs*1e-9);
    if (span < Width) return false;

    // Estimate H from accepted pulse spacings on both sides of V, excluding
    // equalising gaps and missed pulses. No assumption of precisely 64 us.
    uint64_t lineTotal=0; unsigned periods=0;
    for (uint32_t i=1;i<result.nlines;++i) {
        const uint32_t d=lines[i]-lines[i-1];
        if (d > limit.linePeriod*4/5 && d < limit.linePeriod*6/5) { lineTotal+=d; ++periods; }
    }
    if (periods<60) return false;
    const double lineSamples=double(lineTotal)/periods;
    // A captured leading equalising pulse already proves the broad train's
    // start. If the normal H pulses preceding it are outside a short window,
    // confirm its half-line phase against three normal H pulses after it.
    if (fullImage && !legacyRaster && !result.field1 && (result.broad1==5 || result.broad1==6)) {
        const uint32_t period=uint32_t(lineSamples+.5);
        unsigned checked=0,parity=0; uint32_t previous=0;
        for(unsigned i=0;i<result.nlines && checked<3;++i) {
            if(lines[i]<=result.group1)continue;
            const uint32_t delta=lines[i]-result.group1;
            if(delta>period*12)break;
            const uint32_t halves=(2*delta+period/2)/period;
            const uint32_t ideal=halves*period;
            const uint32_t error=2*delta>ideal ? 2*delta-ideal : ideal-2*delta;
            const unsigned next=(halves&1) ? 2 : 1;
            if(error>period/8 || (checked && (next!=parity || lines[i]-previous<period*9/10 || lines[i]-previous>period*11/10)))break;
            parity=next;previous=lines[i];++checked;
        }
        if(checked==3)result.field1=uint8_t(parity);
    }
    SignalInfo info;
    info.lineHz=uint32_t(rate/lineSamples+.5);
    if (scanProfile==1 ? (info.lineHz<9900 || info.lineHz>10350) : scanProfile==2 ?
        (info.lineHz<20000 || info.lineHz>20950) : (info.lineHz<15000 || info.lineHz>16300)) {haveThreshold=false;scanProfile=0;return false;}
    const unsigned horizontalRaster=legacyRaster ? legacyRaster : info.lineHz>15680 ? 525 : 625;
    const uint32_t offset=uint32_t(rate*horizontalFirstNs(horizontalRaster,picturePosition.horizontal)*1e-9);
    while(result.nlines && uint64_t(lines[result.nlines-1])+offset+span>=m.samples)--result.nlines;
    if(result.nlines<64)return false;
    const bool interval=result.complete2 && result.broad2>=limit.minimumBroad;
    // System E really has ONE broad pulse. Require a second, correctly spaced
    // boundary before accepting that weaker signature; isolated dropouts and
    // ordinary 15 kHz signals must not masquerade as 819-line video.
    if(scanProfile==2 && result.broad1<3 && (!interval ||
       std::abs(double(result.group2-result.group1)/lineSamples-409.5)>.175))return false;
    uint32_t colourEnd=interval ? result.group2 : 0;
    const uint32_t field=interval ? result.group2-result.group1 : 0;
    uint16_t pictureRaster=legacyRaster;
    uint8_t evidence=0; // 1: interlaced, 2: progressive-like 15 kHz console scan.
    if (interval) {
        if (field<rate*.015 || field>rate*.025) return false;
        info.fieldMilliHz=uint32_t(rate*1000/field+.5);
        if (info.fieldMilliHz>=49000 && info.fieldMilliHz<=51000) pictureRaster=legacyRaster ? legacyRaster : 625;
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
    bool timingKnown=interval;
#if OPENOSC_CVBS_CAPTURE_SYNC
    // Measure legacy V phase too, so HQ can request the same field next time.
    // Keep full serial records for 405/819; the service forbids slot overlap and
    // window shortening for these rasters, including after a format change.
    if (observeCapture) {
        scope::cvbsCaptureSync.legacyRaster(legacyRaster);
        const unsigned raster=pictureRaster ? pictureRaster : info.lineHz>15680 ? 525 : 625;
        const unsigned bottom=raster==405 ? 199 : raster==819 ? 402 : raster==525 ? (fullImage ? 259 : 244) : (fullImage ? 310 : 297);
        const bool complete=uint64_t(result.group1)+uint64_t(lineSamples*bottom)<m.samples;
        scope::cvbsCaptureSync.observe(m,result.group1,interval ? field : uint32_t(lineSamples*raster/2+.5),
                                       result.field1,evidence,interval,complete);
#if OPENOSC_CVBS_OVERLAP
        if (!legacyRaster && !interval && scope::cvbsCaptureSync.tracked(m)) {
            const auto phase=scope::cvbsCaptureSync.phase();
            // Use the same burst/level probe span as a full capture. A shorter
            // tail must not redistribute the probes onto different bursts.
            // Only a phase-verified record may substitute the measured period
            // for the following V boundary which is outside this slot.
            colourEnd=result.group1+uint32_t(phase.periodNs()*rate/1e9+.5);
            info.fieldMilliHz=uint32_t((1000000000000ULL+phase.periodNs()/2)/phase.periodNs());
            pictureRaster=phase.periodNs()>18000000 ? 625 : 525;
            evidence=phase.kind();
            info.rasterLines=evidence==1 ? pictureRaster : uint16_t(phase.periodNs()*rate/1e9/lineSamples+.5);
            info.field=result.field1; info.partial=false; timingKnown=true;
        }
#endif
    }
#endif
    if (isHigh(colour)) geometry.update(pictureRaster ? pictureRaster : info.lineHz>15680 ? 525 : 625,
                                      timingKnown,evidence,info.rasterLines,result.field1);
#if OPENOSC_CVBS_FIELD_LOCK
    if (wantedField && isHigh(colour)) {
        // Video Trigger uses the same whole/half-line phase of the first broad
        // pulse after H sync. A partial preview can splice adjacent fields; do
        // not call that a selected field unless its whole active area is present.
        const unsigned raster=pictureRaster ? pictureRaster : info.lineHz>15680 ? 525 : 625;
        const unsigned bottom=raster==405 ? 199 : raster==819 ? 402 : raster==525 ? (fullImage ? 259 : 244) : (fullImage ? 310 : 297);
        const bool complete=interval || uint64_t(result.group1)+uint64_t(lineSamples*bottom)<m.samples;
        const bool progressive=evidence==2 || geometry.kind==2;
#if OPENOSC_CVBS_CAPTURE_SYNC
        // Legacy serial acquisition also needs bounded software selection while
        // acquiring/recovering phase. Enabling the service alone is not a lock.
        if (legacyRaster || !scope::cvbsCaptureSync.enabled())
#endif
        if (fieldGate.skip(wantedField,result.field1,complete,progressive,
                           canDefer && !acquiring,m.sequence,m.timestampUs)) {
            deferred=true; return false; // No pixels have been written yet.
        }
        fallback=result.field1!=wantedField || !complete || progressive;
    }
#endif
#if OPENOSC_CVBS_OVERLAP
    // Phase is now checked, before burst preparation and the expensive pixels.
    // The caller may arm the other slot; this frame remains read-leased throughout.
    if (observeCapture) scope::cvbsCaptureSync.prefetch();
#endif
    const bool wantColour=!legacyRaster && !isMono(colour) && size>=Width*Height*2;
    // Use an uninterrupted normal-H run for burst identification; don't seed it
    // with a prefix which ends in equalising pulses or a truncated final line.
    unsigned first=0,end=result.nlines;
    while (first<end && lines[first]<result.group1+firstLine) ++first;
    if (colourEnd) while (end>first && lines[end-1]+firstLine>=colourEnd) --end;
    if (end-first<20) {
        first=0; end=result.nlines;
        while (end && lines[end-1]+firstLine>=result.group1) --end;
    }
    // H is already measured over the record. Even without two V boundaries it
    // distinguishes the 625/525 line families for colour-profile selection; this
    // does not promote inferred scan geometry into measured V/raster metadata.
    const uint16_t colourRaster=pictureRaster ? pictureRaster : info.lineHz>15680 ? 525 : 625;
    info.system=legacyRaster ? (legacyRaster==405 ? cvbs_colour::System::SystemA : cvbs_colour::System::SystemE) :
        cvbs_colour::prepare(frame,lines+first,end-first,colourRaster,wantColour,liveLevels,offset,span);
    if(info.system==cvbs_colour::System::Secam)cvbs_secam::boundaries(lines,result.nlines);
    // With one boundary, choose geometry from burst evidence or the nearest H
    // timing. This is only a preview choice: V/raster/scan readouts remain unknown.
    if (!pictureRaster) pictureRaster=cvbs_colour::raster(info.system);
    if (!pictureRaster) pictureRaster=info.lineHz>15680 ? 525 : 625;
    const auto levelSystem=preference!=cvbs_colour::System::Unknown ? preference : info.system;
    const uint16_t nextLevelKey=pictureRaster*16+unsigned(levelSystem);
    if ((acquiring || levelKey!=nextLevelKey) && end>first) {
        levelKey=nextLevelKey;
        // Picture percentiles cannot locate black in an all-white or all-black
        // frame. Sample known blanking instead; retain these levels while locked.
        int16_t blanks[8],tips[8];
        for (unsigned i=0;i<8;++i) {
            const uint32_t at=lines[first+(end-first-1)*i/7];
            if (!frame.signedCode(input,at+uint32_t(rate*(pictureRaster==405 ? 12e-6 : pictureRaster==819 ? 6e-6 : pictureRaster==525 ? 8.5e-6 : 9.5e-6)),blanks[i]) ||
                !frame.signedCode(input,at+uint32_t(rate*2e-6),tips[i])) return false;
        }
        std::sort(blanks,blanks+8); lockedBlack=(blanks[3]+blanks[4])/2;
        // Histogram white depends on picture content (especially sparse NTSC dots).
        // Calibrate against sync instead, so a black picture stays black.
        std::sort(tips,tips+8);
        cvbs_colour::levels(levelSystem,
                            pictureRaster,lockedBlack,(tips[3]+tips[4])/2,lockedBlack,lockedWhite);
    }
    const bool filterMono=!legacyRaster && rate>=10000000 && rate<=15000000;
    const int black=lockedBlack, white=lockedWhite;
    const uint32_t lineQ=uint32_t(lineSamples*65536+.5);
    const uint32_t fieldSpan=interval ? field : uint32_t(lineSamples*pictureRaster/2+.5);
    // NTSC line 21 / 284 may carry captions / XDS. Start 19 H after broad V
    // to exclude both, including HQ's half-line footprint and uncertain parity.
    // PAL likewise excludes its last teletext line. Retain the bottom active
    // lines rather than applying the former television-style overscan crop.
    // VBI remains excluded; only full screen expands the vertical coverage.
    const unsigned topLines=pictureRaster==405 ? 15 : pictureRaster==819 ? 32 : pictureRaster==525 ? 19 : 23,
                   pictureLines=pictureRaster==405 ? 184 : pictureRaster==819 ? 370 : pictureRaster==525 ? (fullImage ? 239 : 223) : (fullImage ? 287 : 272);
    // A trailing sync pulse does not prove its active video was captured.
    // Trim it before the area mapper decides where to join the prefix, so an
    // incomplete final line cannot make a full-screen colour picture go mono.
    if(fullImage) {
        while(result.nlines && uint64_t(lines[result.nlines-1])+offset+span>=m.samples)--result.nlines;
        if(!result.nlines)return false;
    }
    const int safeTop=int(topLines*256)-128;
    const int safeBottom=safeTop+256*int(pictureRaster==405 ? 184 : pictureRaster==819 ? 370 : pictureRaster==525 ? 239 : 287);
    const int vertical=picturePosition.vertical*256;
    uint8_t levels[256];
    for (unsigned i=0;i<256;++i) levels[i] = uint8_t(std::clamp((int(i)-128-black)*255/(white-black),0,255));
    if(isHigh(colour)) {
    // Snap accepted H positions to their nearest half-line relative to V.
    // This preserves the measured field offset without letting sub-sample H
    // jitter move an output row to a different source-line footprint.
    // A prefix before V belongs to the preceding field. Only confirmed
    // interlace justifies its opposite half-line origin. Progressive prefixes
    // instead wrap by the measured whole-line period. Unknown geometry keeps
    // the existing preview assumption; never promote it to measured timing.
    auto *lineCentre=areaScratch->centres;
    auto *areas=areaScratch->rows;
    if (geometry.family!=pictureRaster) geometry={};
    const int fieldOrigin=result.field1==2 && geometry.kind!=2 ? 128 : 0;
    const int prefixOrigin=!interval && geometry.kind==1 && result.field1 ? 128-fieldOrigin : fieldOrigin;
    for(unsigned i=0;i<result.nlines;++i) {
        const int64_t twice=(int64_t(lines[i])-result.group1)*131072;
        const int64_t half=twice>=0 ? (twice+lineQ/2)/lineQ : -((-twice+lineQ/2)/lineQ);
        lineCentre[i]=int32_t(half*128)+(lines[i]<result.group1 ? prefixOrigin : fieldOrigin);
    }
    const int fieldQ=!interval && geometry.halfLines ? int(geometry.halfLines)*128 :
        int((uint64_t(fieldSpan)*65536*256+lineQ/2)/lineQ);
    unsigned covered=0,search=0,blanked=0;
    for(unsigned y=0;y<Height;++y) {
        auto &area=areas[y];
        area.low=safeTop-vertical+int(y*pictureLines*256/Height);
        area.high=safeTop-vertical+int((y+1)*pictureLines*256/Height);
        // Blank out-of-aperture rows before any prefix mapping. Position must
        // never wrap into VBI or a neighbouring field.
        if(area.low<safeTop || area.high>safeBottom) {
            area.first=area.last=0; ++blanked; continue;
        }
        // Move the complete footprint into the captured prefix before its far
        // edge runs past the last complete line, not merely its centre.
        if(!vertical && (!fullImage || legacyRaster) && !interval && area.high>lineCentre[result.nlines-1]+128) {area.low-=fieldQ;area.high-=fieldQ;}
        if(y && area.low<areas[y-1].low)search=0;
        unsigned i=search;
        while(i<result.nlines && lineCentre[i]+128<=area.low)++i;
        area.first=uint16_t(i);search=i;
        while(i<result.nlines && lineCentre[i]-128<area.high)++i;
        area.last=uint16_t(i);
        unsigned weight=0;
        for(i=area.first;i<area.last;++i) {
            const int w=std::min(area.high,lineCentre[i]+128)-std::max(area.low,lineCentre[i]-128);
            if(w>0)weight+=unsigned(w);
        }
        // A missing line must not stretch its neighbour over the gap. Discard
        // incomplete rows rather than inventing samples beyond capture bounds.
        if(weight+1<unsigned(area.high-area.low))area.last=area.first;
        else ++covered;
    }
    if(covered+blanked<Height/4 || (!vertical && fullImage && !legacyRaster && covered+blanked<Height)) {haveThreshold=false;return false;}
    info.partial |= covered+blanked<Height;
    auto render=[&](bool useColour) {
        auto *areaLine=areaScratch->line;
        auto *areaSum=areaScratch->sum;
        unsigned cached=UINT32_MAX;
        for(unsigned y=0;y<Height;++y) {
#if OPENOSC_CVBS_OVERLAP
            if(observeCapture && !(y&7)) scope::cvbsCaptureSync.prefetch();
#endif
            const auto &area=areas[y];
            if(area.first==area.last) {
                std::memset(image+y*Width*(useColour ? 2 : 1),0,Width*(useColour ? 2 : 1));continue;
            }
            unsigned weight=0;
            for(unsigned i=area.first;i<area.last;++i) {
                const int w=std::min(area.high,lineCentre[i]+128)-std::max(area.low,lineCentre[i]-128);
                if(w<=0)continue;
                if(cached!=i) {
                    const uint32_t start=lines[i];
                    if(useColour) {
                        // Classify the source boundary, not the output row: a
                        // V trim can move this line above the black margin.
                        if(!cvbs_colour::rowLinear(frame,start,areaLine,Width,edgeFraction(frame,start),fullImage && lineCentre[i]+128>=safeBottom))return false;
                    } else {
                        cvbs_profile::Scope timer(cvbs_profile::Mono);
                        if(!monoRow(frame,start+offset,span,reinterpret_cast<uint8_t*>(areaLine),levels,edgeFraction(frame,start),filterMono))return false;
                    }
                    cached=i;
                }
                { cvbs_profile::Scope timer(cvbs_profile::Vertical);
                if(useColour) {
                    static_assert(Width*2==512);
                    if(!weight)cvbs_colour::accumulateArea<false>(areaLine,areaSum,w);
                    else cvbs_colour::accumulateArea<true>(areaLine,areaSum,w);
                } else {
                    const auto *luma=reinterpret_cast<const uint8_t*>(areaLine);
                    if(!weight) for(unsigned x=0;x<Width;++x)areaSum[x]=luma[x]*w;
                    else for(unsigned x=0;x<Width;++x)areaSum[x]+=luma[x]*w;
                }
                }
                weight+=unsigned(w);
            }
            if(useColour)cvbs_colour::finishRow(areaSum,weight,reinterpret_cast<uint16_t*>(image)+y*Width,Width);
            else {
                cvbs_profile::Scope timer(cvbs_profile::Finish);
                // Values are non-negative and <=255*weight. The reciprocal
                // replaces 256 hardware divides with one per output row.
                const unsigned reciprocal=65536/weight;
                for(unsigned x=0;x<Width;++x)
                    image[y*Width+x]=uint8_t((unsigned(areaSum[x])*reciprocal+32768)>>16);
            }
        }
        return true;
    };
    if(wantColour && info.system!=cvbs_colour::System::Unknown) rgb=render(true);
    // Isolated burst errors get bounded neighbour recovery inside row(). If
    // that evidence also fails, return the entire picture to mono.
    if(!rgb && !render(false)) return false;
    } else {
    // The PAL end-of-picture recovery follows the source aperture, even when
    // vertical positioning leaves black display rows below it. Allow H-edge
    // rounding by a quarter line; do not extend recovery to interior rows.
    const int64_t finalLineStart=int64_t(result.group1)+(int64_t(safeBottom-128)*lineQ/256-lineQ/4)/65536;
    // Select on a half-line grid, not noisy sample timestamps. At exact
    // nearest-line ties, consistently keep the earlier line. Fast still
    // accepts either field and decodes only one source line per output row.
    auto *centres=areaScratch->centres;
    for(unsigned i=0;i<result.nlines;++i) {
        const int64_t twice=(int64_t(lines[i])-result.group1)*131072;
        const int64_t half=twice>=0 ? (twice+lineQ/2)/lineQ : -((-twice+lineQ/2)/lineQ);
        centres[i]=int32_t(half*128);
    }
    const int fieldQ=int((uint64_t(fieldSpan)*65536*256+lineQ/2)/lineQ);
    uint32_t rows[Height];
    unsigned selected=0,covered=0,blanked=0;
    bool wrapped=false;
    const int64_t verticalSamples=int64_t(picturePosition.vertical)*lineQ/65536;
    for (unsigned y=0;y<Height;++y) {
        // Include the last source line in the final output row, even in Fast.
        rows[y]=UINT32_MAX;
        const int sourceQ=int(topLines*256)+int(!fullImage || legacyRaster ? y*pictureLines*256/Height : y*(pictureLines-1)*256/(Height-1))-vertical;
        if(sourceQ<int(topLines*256) || sourceQ+128>safeBottom) {++blanked;continue;}
        int64_t target=result.group1+(!fullImage || legacyRaster ?
            (uint64_t(topLines*Height+y*pictureLines)*lineQ/Height>>16) :
            (uint64_t(topLines*(Height-1)+y*(pictureLines-1))*lineQ/(Height-1)>>16))-verticalSamples;
        if (!vertical && (!fullImage || legacyRaster) && !interval && target+offset+span>=m.samples) {
            // Join only adjacent portions present in this capture. The preview
            // is still marked partial because the interval was not measured.
            target-=fieldSpan;
            if (!wrapped) { selected=0; wrapped=true; }
        }
        rows[y]=UINT32_MAX;
        if (target<0 || target+offset+span>=m.samples) continue;
        const int targetQ=sourceQ-(wrapped ? fieldQ : 0);
        while (selected+1<result.nlines && centres[selected]+centres[selected+1]<targetQ*2) ++selected;
        const int64_t distance=int64_t(lines[selected])-target;
        if (distance < -int64_t(lineSamples) || distance > int64_t(lineSamples)) continue;
        rows[y]=lines[selected]; ++covered;
    }
    if (covered+blanked<Height/4 || (!vertical && fullImage && !legacyRaster && covered+blanked<Height)) { haveThreshold=false; return false; }
    info.partial |= covered+blanked<Height;
    auto render=[&](bool useColour) {
        for(unsigned y=0;y<Height;++y) {
#if OPENOSC_CVBS_OVERLAP
            if(observeCapture && !(y&7)) scope::cvbsCaptureSync.prefetch();
#endif
            const uint32_t startLine=rows[y];
            if(startLine==UINT32_MAX) {
                std::memset(image+y*Width*(useColour ? 2 : 1),0,Width*(useColour ? 2 : 1));
                continue;
            }
            if(useColour) {
                if(!cvbs_colour::row(frame,startLine,reinterpret_cast<uint16_t*>(image)+y*Width,Width,colour==ColourMode::Fast,edgeFraction(frame,startLine),fullImage && startLine>=finalLineStart)) return false;
            } else {
                cvbs_profile::Scope timer(cvbs_profile::Mono);
                if(!monoRow(frame,startLine+offset,span,image+y*Width,levels,edgeFraction(frame,startLine),filterMono))return false;
            }
        }
        return true;
    };
    if(wantColour && info.system!=cvbs_colour::System::Unknown) rgb=render(true);
    // Isolated burst errors get bounded neighbour recovery inside row(). If
    // that evidence also fails, return the entire picture to mono.
    if(!rgb && !render(false)) return false;
    }
    const uint8_t scanKind=interlace.update(m.sequence,pictureRaster,evidence);
    info.interlaced=timingKnown && scanKind==1;
    info.progressive=timingKnown && scanKind==2 && info.rasterLines && info.rasterLines<400;
    signal=info; ready=true; return true;
}
bool decode(const scope::FrameView &frame, uint8_t *storage, size_t size,
            scope::VideoLineScratch *line, scope::VideoMixScratch *mix, bool live, scope::VideoAreaScratch *area, scope::VideoSyncScratch *sync) {
#ifndef __arm__
    static scope::VideoAreaScratch hostArea;
    static scope::VideoSyncScratch hostSync;
    if(!sync)sync=&hostSync;
    if(!area)area=&hostArea;
#endif
    if(!area || !sync)return false;
    lines=sync->words;
    areaScratch=area;
    cvbs_colour::bind(line,mix);
    liveLevels=live;
    cvbs_profile::clear();
    cvbs_profile::frame(frame.metadata().sequence);
    cvbs_profile::Scope decodeTimer(cvbs_profile::Decode);
#if OPENOSC_CVBS_CAPTURE_SYNC
    observeCapture=live;
    if (!live) scope::cvbsCaptureSync.forget();
#endif
#if OPENOSC_CVBS_FIELD_LOCK
    const bool oldReady=ready,oldRgb=rgb;
    const bool oldFallback=fallback;
    const auto oldSignal=signal;
    canDefer=live && ready && image==storage;
    deferred=fallback=false;
#else
    (void)live;
#endif
    const bool good=decodeImpl(frame,storage,size);
#if OPENOSC_CVBS_FIELD_LOCK
    if (deferred) {
        ready=oldReady; rgb=oldRgb; signal=oldSignal; fallback=oldFallback;
        cvbs_profile::frameEnd(frame.metadata().sequence,false,true);
        return false;
    }
#endif
    if (!good) {
        interlace={}; geometry={}; readout.clear();
#if OPENOSC_CVBS_CAPTURE_SYNC
        scope::cvbsCaptureSync.forget();
#endif
    }
    else {
        readout.update(signal,frame.metadata().sequence,frame.metadata().timestampUs);
#if OPENOSC_ADC_TIMING_TEST
        const auto &m=frame.metadata();
        scope::adcTimingTest.present(m.adcTiming,m.samplesPerSecond.numerator/m.samplesPerSecond.denominator);
#endif
    }
    cvbs_profile::frameEnd(frame.metadata().sequence,good,false);
    return good;
}

}
