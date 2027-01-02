#pragma once
#include "openosc/ui/scope/cvbs_config.hpp"
#if OPENOSC_CVBS_CAPTURE_SYNC
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_phase_lock.hpp"
#include "openosc/ui/scope/cvbs_flow_trace.hpp"

namespace openosc::scope {
// Foreground-only handoff between acquisition and the decoder.
// Neither saved settings nor FrameMetadata/file formats gain private fields.
// The timer ISR uses a copy of phase(), never this mutable object.
class CvbsCaptureSync {
public:
    void configure(bool enabled, Channel channel, uint8_t wanted, bool synchronize=true) {
        if (enabled_!=enabled || channel_!=channel || wanted_!=wanted || synchronize_!=synchronize) {
            forget(); anchored_=record_=false;
        }
        enabled_=enabled; channel_=channel; wanted_=wanted<=2 ? wanted : 0; synchronize_=synchronize;
    }
    // Legacy 405/819 uses the same measured V phase, but retains a full serial
    // record. Its crop/sync geometry has not been qualified for two short slots.
    void legacyRaster(uint16_t raster) {
        if (legacyRaster_!=raster) { forget(); legacyRaster_=raster; }
    }
    // Only the full-screen picture needs the extended bottom rows. Keep the
    // established normal-view capture plan unchanged.
    void fullPicture(bool enabled) { fullPicture_=enabled; }
    bool fullPicture() const { return fullPicture_; }
    // A late DMA stop must consume reserved slack, not silently slide the
    // selected field window forward and discard its short sync prefix.
    static bool anchoredWindow(uint64_t first,uint64_t end,uint64_t event,
                               uint32_t count,uint32_t pre,uint64_t &start) {
        if(end<first || event<pre)return false;
        const uint64_t wanted=event-pre;
        if(wanted<first || wanted>end || count>end-wanted)return false;
        start=wanted;return true;
    }
    bool enabled() const { return enabled_; }
    Channel channel() const { return channel_; }
    uint8_t wanted() const { return wanted_; }
    VideoPhaseLock phase() const { return phase_; }
    void forget() { phase_.clear(); windowMatches_=0;
#if OPENOSC_CVBS_OVERLAP
        tracked_=false;
#endif
    }
    bool accepts(const FrameMetadata &m) {
        if (!enabled_ || m.rolling || !m.channels[unsigned(channel_)].enabled ||
            !m.samplesPerSecond.valid()) return false;
        const auto &c=m.channels[unsigned(channel_)];
        if (!sameContext(m)) forget();
        rate_=m.samplesPerSecond; scale_=c.millivoltsPerDivision; position_=c.analogPosition;
        zero_=c.zeroCode; coupling_=c.coupling; timebase_=m.timebaseNs; layout_=m.layout;
        // All CVBS windows bypass the ordinary trigger. Only HQ windows long
        // enough for a full V interval use predicted field timing; Fast and
        // short records take a bounded free-running window instead.
        const double duration=m.samples/m.samplesPerSecond.value();
        canSchedule_=synchronize_ && !m.channels[unsigned(channel_)^1].enabled && duration>=.022 && duration<=.060;
#if OPENOSC_CVBS_OVERLAP
        if (synchronize_ && windowMatches_>=2 && phase_.kind() && m.layout==Layout::FourByteBanks &&
            m.ring==SlotPoints && duration>=.016 && !m.channels[unsigned(channel_)^1].enabled) canSchedule_=true;
#endif
        if (!canSchedule_) forget();
        return true;
    }
    // Once two complete intervals confirm the phase, keep one whole field plus
    // 1 ms on each side of V. The 512K arena and actual sample rate stay intact;
    // only the published record is shorter. A failed/unobserved decode, stale
    // phase or changed context restores the original window on the next start.
    // Called after accepts(), with the actual hardware rate, before DMA begins.
    uint32_t windowPoints(const FrameMetadata &m, VideoPhaseLock::Stamp now) const {
#if OPENOSC_CVBS_OVERLAP
        if (m.ring==SlotPoints) return m.samples; // Already sized against the two-slot budget.
#endif
        uint64_t wait;
        if (legacyRaster_ || !canSchedule_ || anchored_ || windowMatches_<2 || m.layout!=Layout::FourByteBanks ||
            !phase_.next(now,wanted_,wait)) return m.samples;
        const uint32_t ns=std::max<uint32_t>(22000000,phase_.periodNs()+2000000);
        const uint64_t divisor=uint64_t(m.samplesPerSecond.denominator)*1000000000;
        const uint64_t points=(uint64_t(m.samplesPerSecond.numerator)*ns+divisor-1)/divisor;
        return uint32_t(std::min<uint64_t>(m.samples,(points+3)&~uint64_t(3)));
    }
    uint16_t triggerPosition(const FrameMetadata &m, uint32_t clockHz) const {
        double prefixMs=1;
#if OPENOSC_CVBS_OVERLAP && OPENOSC_CVBS_OVERLAP_360
        // The 360 MHz PAL trial removes 0.2 ms BEFORE V, not the DMA reserve
        // or the end of the active picture. Keep the serial/recovery window
        // and all previously supported clock/rate combinations unchanged.
        if (m.ring==SlotPoints && trial360(m,clockHz) && phase_.periodNs()>18000000)
            prefixMs=.8;
#else
        (void)clockHz;
#endif
#if OPENOSC_CVBS_OVERLAP
        // Qualified PAL short slots contain the entire selected active picture
        // with a 0.1 ms prefix. The decoder verifies the broad train and, when
        // preceding H is absent, its phase against following H. Failed proof
        // returns to the existing long-record qualification path.
        if(fullPicture_ && m.ring==SlotPoints && phase_.periodNs()>18000000)
            prefixMs=.1;
#endif
        return uint16_t(std::min(1000.0,prefixMs*m.samplesPerSecond.value()/m.samples));
    }
    // index is the precise DMA cursor paired with this hardware clock stamp,
    // expressed relative to the final published window (possibly outside it).
    void anchor(const FrameMetadata &m, VideoPhaseLock::Stamp stamp, int64_t index, bool predicted) {
        sequence_=m.sequence; timestamp_=m.timestampUs; origin_=m.origin; samples_=m.samples;
        ring_=m.ring; recordLayout_=m.layout; recordRate_=m.samplesPerSecond;
        stamp_=stamp; index_=index; anchored_=record_=true; predicted_=predicted;
#if OPENOSC_CVBS_OVERLAP
        tracked_=false;
#endif
#if OPENOSC_CVBS_PROFILE
        ++captures_; if (predicted) ++scheduled_;
#endif
    }
    // Strict identity for phase observations, surviving observe() for tracked().
    // Ordinary trigger bypass instead follows the CVBS acquisition policy: an
    // older read-leased slot remains CVBS after the next anchor replaces this.
    bool owns(const FrameMetadata &m) const {
        return enabled_ && record_ && !m.rolling && sequence_==m.sequence && timestamp_==m.timestampUs &&
            origin_==m.origin && samples_==m.samples && ring_==m.ring && recordLayout_==m.layout &&
            recordRate_.numerator==m.samplesPerSecond.numerator && recordRate_.denominator==m.samplesPerSecond.denominator;
    }
    void observe(const FrameMetadata &m, uint32_t boundary, uint32_t periodSamples,
                 uint8_t field, uint8_t kind, bool interval, bool complete) {
        if (!canSchedule_ || !anchored_ || !owns(m) || !m.samplesPerSecond.valid()) return;
        plot::cvbs_flow::event(plot::cvbs_flow::Event::Observation,m.sequence,boundary,periodSamples,
                              uint16_t(field|(kind<<2)|(unsigned(interval)<<4)|(unsigned(complete)<<5)));
        anchored_=false; // A held/repainted record is not another observation.
        if (!periodSamples || boundary>=m.samples) { forget(); return; }
        const double nsPerPoint=1000000000.0/m.samplesPerSecond.value();
        const double periodTime=periodSamples*nsPerPoint;
        if (periodTime<15000000 || periodTime>21000000 || index_<-int64_t(m.samples) || index_>int64_t(m.samples)*2) {
            forget(); return;
        }
        const uint32_t period=uint32_t(periodTime+.5);
        const int64_t offset=int64_t((int64_t(boundary)-index_)*nsPerPoint);
#if OPENOSC_CVBS_OVERLAP
        // A short, predicted record verifies its V against the timer event and
        // known scan phase. Retain the measured period; do not replace it with
        // a nominal raster inferred from H, or call an arbitrary partial locked.
        if (!interval && m.ring==SlotPoints) {
            const uint32_t known=phase_.periodNs();
            const uint8_t scan=phase_.kind();
            uint64_t wait;
            tracked_=predicted_ && complete && windowMatches_>=2 && scan &&
                offset>=-100000 && offset<=100000 &&
                periodTime>known*.995 && periodTime<known*1.005 &&
                (scan==2 || (field && (!wanted_ || field==wanted_))) &&
                phase_.next(stamp_,wanted_,wait);
            if (!tracked_) { forget(); return; }
            phase_.observe(stamp_,offset,known,field,scan);
#if OPENOSC_CVBS_PROFILE
            ++checked_; ++matched_;
#endif
            return;
        }
#endif
        if (interval && complete && (kind==2 || (kind==1 && field && (!wanted_ || field==wanted_))))
            windowMatches_=std::min<unsigned>(windowMatches_+1,2);
        else windowMatches_=0;
#if OPENOSC_CVBS_PROFILE
        if (predicted_) {
            ++checked_;
            if (complete && (!wanted_ || kind==2 || (kind==1 && field==wanted_))) ++matched_;
        }
#endif
        // One V seeds an approximate phase using H timing. The aligned next
        // record should contain two V boundaries, giving measured cadence/type.
        phase_.observe(stamp_,offset,period,field,interval ? kind : 0);
    }
#if OPENOSC_CVBS_PROFILE
    struct Stats { uint32_t captures,scheduled,checked,matched; };
    Stats stats() const { return {captures_,scheduled_,checked_,matched_}; }
#endif
#if OPENOSC_CVBS_OVERLAP
    static constexpr uint32_t SlotPoints=262144, SlotReserve=4096;
    uint32_t overlapPoints(const FrameMetadata &m, VideoPhaseLock::Stamp now,uint16_t *why=nullptr) const {
        using R=plot::cvbs_flow::Reason;
        const auto reject=[&](R reason) { if(why)*why=unsigned(reason); return 0U; };
        uint64_t wait;
        if(!enabled_) return reject(R::SyncDisabled);
        if(!synchronize_) return reject(R::SyncOff);
        if(anchored_) return reject(R::AwaitObservation);
        if(legacyRaster_ || windowMatches_<2) return reject(R::Unqualified);
        if(!sameContext(m)) return reject(R::ContextMismatch);
        if(!m.channels[unsigned(channel_)].enabled) return reject(R::InputDisabled);
        if(m.channels[unsigned(channel_)^1].enabled) return reject(R::Channels);
        if(m.rolling) return reject(R::Rolling);
        if(m.layout!=Layout::FourByteBanks) return reject(R::Layout);
        if(!phase_.kind()) return reject(R::UnknownPhase);
        if(now.clockHz!=200000000 && now.clockHz!=250000000 && now.clockHz!=280000000 && !trial360(m,now.clockHz)) return reject(R::ClockRate);
        if(!phase_.next(now,wanted_,wait)) return reject(R::StalePhase);
        const uint32_t period=phase_.periodNs();
        const uint32_t ns=period+(period>18000000 ? (trial360(m,now.clockHz) ? 0 : 200000) : 2000000);
        const uint64_t divisor=uint64_t(m.samplesPerSecond.denominator)*1000000000;
        const uint64_t points=((uint64_t(m.samplesPerSecond.numerator)*ns+divisor-1)/divisor+3)&~uint64_t(3);
        if(points>SlotPoints-SlotReserve) return reject(R::SlotBudget);
        if(points>m.samples) return reject(R::RecordBudget);
        if(why)*why=0;
        return uint32_t(points);
    }
    bool tracked(const FrameMetadata &m) const { return tracked_ && owns(m); }
    using Prefetch=void (*)(void *);
    void prefetch(Prefetch callback,void *context) { prefetch_=callback; context_=context; }
    void prefetch() { if (prefetch_) prefetch_(context_); }
#endif
private:
#if OPENOSC_CVBS_OVERLAP
    static bool trial360(const FrameMetadata &m,uint32_t clockHz) {
#if OPENOSC_CVBS_OVERLAP_360
        // Deliberately limit this experiment to the measured 90/7 MS/s mode.
        // 22.5 MS/s and untested dividers retain the serial path.
        return clockHz==360000000 && m.samplesPerSecond.valid() &&
            uint64_t(m.samplesPerSecond.numerator)*7==uint64_t(m.samplesPerSecond.denominator)*90000000;
#else
        (void)m; (void)clockHz; return false;
#endif
    }
#endif
    bool sameContext(const FrameMetadata &m) const {
        const auto &c=m.channels[unsigned(channel_)];
        return rate_.numerator==m.samplesPerSecond.numerator && rate_.denominator==m.samplesPerSecond.denominator &&
            scale_==c.millivoltsPerDivision && position_==c.analogPosition && zero_==c.zeroCode &&
            coupling_==c.coupling && timebase_==m.timebaseNs && layout_==m.layout;
    }
#if OPENOSC_CVBS_OVERLAP
    Prefetch prefetch_=nullptr;
    void *context_=nullptr;
    bool tracked_=false;
#endif
    VideoPhaseLock phase_;
    VideoPhaseLock::Stamp stamp_{};
    Rational rate_{0,0}; // Invalid until accepts(); keep the experiment's state in zero-initialised RAM.
    Rational recordRate_{0,0};
    uint64_t timestamp_=0,timebase_=0;
    int64_t index_=0;
    double zero_=0;
    uint32_t sequence_=0,origin_=0,samples_=0,scale_=0,ring_=0;
#if OPENOSC_CVBS_PROFILE
    uint32_t captures_=0,scheduled_=0,checked_=0,matched_=0;
#endif
    int16_t position_=0;
    Channel channel_=Channel::Ch1;
    Coupling coupling_=Coupling::Dc;
    Layout layout_=Layout::Linear;
    Layout recordLayout_=Layout::Linear;
    uint16_t legacyRaster_=0;
    uint8_t wanted_=0,windowMatches_=0;
    bool fullPicture_=false;
    bool enabled_=false,anchored_=false,predicted_=false,record_=false,synchronize_=true,canSchedule_=false;
};
inline CvbsCaptureSync cvbsCaptureSync;
} // namespace openosc::scope
#endif
