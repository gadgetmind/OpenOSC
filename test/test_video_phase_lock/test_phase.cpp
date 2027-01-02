#include "openosc/ui/scope/cvbs_config.hpp"
#include "openosc/acquisition/video_phase_lock.hpp"
#include "openosc/acquisition/cvbs_capture_sync.hpp"
#include <unity.h>

using namespace openosc;
using namespace openosc::scope;
namespace {
VideoPhaseLock::Stamp at(uint64_t ns, uint32_t hz=360000000) {
    return {uint32_t(ns/1000000000*hz+ns%1000000000*hz/1000000000),uint32_t(ns/1000000),hz};
}
void schedule() {
    // Independent absolute-time oracle: all possible arrival phases, PAL/NTSC
    // and whole-line console cadence, each supported CPU speed, both parities.
    for (uint32_t hz : {200000000u,250000000u,280000000u,360000000u})
    for (uint32_t period : {20000000u,16683333u,19968000u,20032000u,16651556u,16715111u})
    for (unsigned kind : {0u,1u,2u})
    for (unsigned first : {1u,2u})
    for (unsigned wanted : {0u,1u,2u}) {
        const uint64_t base=15000000000ULL; // After a DWT wrap at every CPU speed.
        VideoPhaseLock lock;
        lock.observe(at(base-750000,hz),750000,period,first,kind);
        for (uint64_t elapsed=1000;elapsed<300000000;elapsed+=730123) {
            const auto now=at(base+elapsed,hz);
            uint64_t wait=0;
            TEST_ASSERT_TRUE(lock.next(now,wanted,wait));
            uint64_t n=elapsed/period+1;
            if (kind==1 && wanted && ((first-1+(n&1))%2+1)!=wanted) ++n;
            // The cycle timestamp truncates by at most one core tick.
            const int64_t error=int64_t(wait)-int64_t(n*period-elapsed);
            TEST_ASSERT_TRUE(error>=0 && error<=6);
            TEST_ASSERT_TRUE(wait<=uint64_t(period)*2);
        }
    }
}
void clocks_and_expiry() {
    VideoPhaseLock lock; uint64_t wait;
    TEST_ASSERT_FALSE(lock.next(at(0),0,wait));
    lock.observe(at(100000000),0,20000000,1,1);
    TEST_ASSERT_FALSE(lock.next(at(1101000000),1,wait)); // Long HOLD / USB stall.
    TEST_ASSERT_FALSE(lock.next(at(120000000,280000000),1,wait));
    auto reset=at(130000000); reset.cycles=0;
    TEST_ASSERT_FALSE(lock.next(reset,1,wait));
    TEST_ASSERT_FALSE(lock.next(at(90000000),1,wait)); // Time ran backwards.
    // Millisecond wrap and cycle wrap are both ordinary modular clocks.
    const uint64_t t=(uint64_t(UINT32_MAX)-3)*1000000;
    lock.observe(at(t),0,20000000,2,1);
    TEST_ASSERT_TRUE(lock.next(at(t+10000000),1,wait));
    TEST_ASSERT_UINT64_WITHIN(6,10000000,wait);
    lock.clear(); TEST_ASSERT_FALSE(lock.next(at(t+10000000),1,wait));
    lock.observe(at(0),0,14000000,1,1); TEST_ASSERT_FALSE(lock.next(at(1000),1,wait));
}
#if OPENOSC_CVBS_CAPTURE_SYNC
FrameMetadata metadata(unsigned channel, uint32_t seq=1) {
    FrameMetadata m;
    m.layout=Layout::FourByteBanks; m.samples=m.ring=523264;
    m.samplesPerSecond={22500000,1}; m.timebaseNs=2000000;
    m.sequence=seq; m.timestampUs=10000*seq;
    m.channels[channel].enabled=true; m.channels[channel^1].enabled=false;
    return m;
}
void handoff_and_context() {
    for (unsigned channel : {0u,1u}) {
        CvbsCaptureSync sync;
        auto m=metadata(channel);
        sync.configure(true,Channel(channel),1);
        TEST_ASSERT_TRUE(sync.accepts(m));
        sync.anchor(m,at(100000000),22500,false);
        sync.observe(m,22500,450000,1,1,true,true);
        uint64_t wait;
        TEST_ASSERT_TRUE(sync.phase().next(at(110000000),1,wait));
        TEST_ASSERT_UINT64_WITHIN(6,30000000,wait);
        // Repainting that record must not replace measured cadence/parity.
        sync.observe(m,250000,375375,2,1,true,false);
        TEST_ASSERT_TRUE(sync.phase().next(at(110000000),1,wait));
        TEST_ASSERT_UINT64_WITHIN(6,30000000,wait);
        m.sequence++; m.timestampUs++;
        sync.anchor(m,at(140000000),22500,true);
        sync.observe(m,22500,450000,1,1,true,true);
#if OPENOSC_CVBS_PROFILE
        TEST_ASSERT_EQUAL_UINT32(1,sync.stats().matched);
#endif
        m.timebaseNs=1000000;
        TEST_ASSERT_TRUE(sync.accepts(m));
        TEST_ASSERT_FALSE(sync.phase().next(at(150000000),1,wait));
        sync.anchor(m,at(160000000),22500,false);
        sync.observe(m,22500,450000,2,2,true,true); // Progressive ignores requested parity.
        TEST_ASSERT_TRUE(sync.phase().next(at(170000000),1,wait));
        TEST_ASSERT_UINT64_WITHIN(6,10000000,wait);
        sync.configure(false,Channel(channel),1);
        TEST_ASSERT_FALSE(sync.accepts(m));
        TEST_ASSERT_FALSE(sync.phase().next(at(170000000),1,wait));
    }
}
void window_and_provenance() {
    CvbsCaptureSync sync; sync.configure(true,Channel::Ch1,2);
    auto m=metadata(0); TEST_ASSERT_TRUE(sync.accepts(m));
    sync.anchor(m,at(100000000),45000,false);
    auto other=m; other.origin=4;
    sync.observe(other,22500,450000,1,1,true,true);
    uint64_t wait; TEST_ASSERT_FALSE(sync.phase().next(at(110000000),2,wait));
    // V is 1 ms BEFORE the anchor, in the very same frozen logical window.
    sync.observe(m,22500,450000,1,1,true,true);
    TEST_ASSERT_TRUE(sync.phase().next(at(110000000),2,wait));
    TEST_ASSERT_UINT64_WITHIN(6,9000000,wait);
    sync.forget(); TEST_ASSERT_FALSE(sync.phase().next(at(110000000),2,wait));
    m.samples=65536; TEST_ASSERT_TRUE(sync.accepts(m)); // Free-running short CVBS window.
    m=metadata(0); m.rolling=true; TEST_ASSERT_FALSE(sync.accepts(m));
    m.rolling=false; m.channels[1].enabled=true; TEST_ASSERT_TRUE(sync.accepts(m)); // Dual-channel has no scheduled field.
}
void record_ownership() {
    CvbsCaptureSync sync; sync.configure(true,Channel::Ch1,1);
    auto m=metadata(0); TEST_ASSERT_TRUE(sync.accepts(m));
    TEST_ASSERT_FALSE(sync.owns(m));
    sync.anchor(m,at(100000000),22500,false);
    TEST_ASSERT_TRUE(sync.owns(m));
    sync.observe(m,22500,450000,1,1,true,true);
    TEST_ASSERT_TRUE(sync.owns(m)); // Decoder observation must not enable a second edge scan.
    for(unsigned i=0;i<7;++i) {
        auto other=m;
        switch(i) {
        case 0:++other.sequence;break;
        case 1:++other.timestampUs;break;
        case 2:++other.origin;break;
        case 3:--other.samples;break;
        case 4:++other.ring;break;
        case 5:other.layout=Layout::FourBanks;break;
        case 6:++other.samplesPerSecond.denominator;break;
        }
        TEST_ASSERT_FALSE(sync.owns(other));
    }
    sync.configure(false,Channel::Ch1,1);
    TEST_ASSERT_FALSE(sync.owns(m)); // Y-T must regain the ordinary trigger.
    sync.configure(true,Channel::Ch1,1,false); // Fast: same trigger bypass, no field wait.
    TEST_ASSERT_TRUE(sync.accepts(m));
    sync.anchor(m,at(100000000),22500,false);
    sync.observe(m,22500,450000,1,1,true,true);
    uint64_t wait;
    TEST_ASSERT_TRUE(sync.owns(m));
    TEST_ASSERT_FALSE(sync.phase().next(at(110000000),1,wait));
    sync.configure(true,Channel::Ch2,1,false);
    TEST_ASSERT_FALSE(sync.owns(m));
}

void bounded_window() {
    for (unsigned channel : {0u,1u})
    for (uint32_t period : {20000000u,16683333u,19968000u,20032000u}) {
        CvbsCaptureSync sync; sync.configure(true,Channel(channel),1);
        auto m=metadata(channel); m.samples=m.ring=520192;
        m.samplesPerSecond={140000000,11}; m.timebaseNs=500000;
        const uint32_t field=uint32_t(uint64_t(period)*140000000/11000000000ULL);
        TEST_ASSERT_TRUE(sync.accepts(m));
        TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(100000000)));
        for(unsigned i=0;i<2;++i) {
            ++m.sequence; m.timestampUs+=100000;
            sync.anchor(m,at(100000000+i*100000000),12727,true);
            // An unobserved capture must use the long recovery window.
            TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(110000000+i*100000000)));
            sync.observe(m,12727,field,1,1,true,true);
            if(!i)TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(110000000)));
        }
        const uint32_t count=sync.windowPoints(m,at(210000000));
        TEST_ASSERT_TRUE(count>=280000 && count<=280408);
        TEST_ASSERT_EQUAL_UINT32(0,count%4);
        TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(1300000000))); // Expired.
        TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(210000000,280000000))); // Clock changed.
        auto shortRecord=m; shortRecord.samples=200000;
        TEST_ASSERT_EQUAL_UINT32(200000,sync.windowPoints(shortRecord,at(210000000))); // Never lengthens.
        // An incomplete interval immediately restores the original capture.
        ++m.sequence; m.timestampUs+=100000;
        sync.anchor(m,at(300000000),12727,true);
        sync.observe(m,12727,field,1,1,false,true);
        TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(310000000)));
        for(unsigned i=0;i<2;++i) {
            ++m.sequence; m.timestampUs+=100000;
            sync.anchor(m,at(400000000+i*100000000),12727,true);
            sync.observe(m,12727,field,1,1,true,true);
        }
        TEST_ASSERT_TRUE(sync.windowPoints(m,at(510000000))<m.samples);
        m.channels[channel].millivoltsPerDivision=1000;
        TEST_ASSERT_TRUE(sync.accepts(m));
        TEST_ASSERT_EQUAL_UINT32(m.samples,sync.windowPoints(m,at(510000000)));
    }
}

void capture_cadence() {
    // A discrete-time acquisition oracle: 1 ms prefill, next wanted V, then
    // remaining record; decode and handoff own the sole capture slot meanwhile.
    // No simulation of CPU cycles or assumed DMA/decode overlap.
    constexpr uint64_t decode=78100000, overhead=2000000, prefix=1000000;
    for(const uint32_t window : {40872000u,22000000u}) {
        uint64_t ready=0,previous=0;
        VideoPhaseLock phase; phase.observe(at(0),0,20000000,1,1);
        for(unsigned i=0;i<6;++i) {
            uint64_t wait;
            const uint64_t filled=ready+overhead+prefix;
            TEST_ASSERT_TRUE(phase.next(at(filled),1,wait));
            const uint64_t boundary=filled+wait;
            const uint64_t end=boundary+window-prefix;
            if(i) TEST_ASSERT_UINT64_WITHIN(6,window==22000000 ? 120000000 : 160000000,end-previous);
            phase.observe(at(boundary),0,20000000,1,1);
            previous=end; ready=end+decode;
        }
    }
}


#if OPENOSC_CVBS_OVERLAP
void overlap_budget_and_tracking() {
    for(unsigned channel : {0u,1u})
    for(uint32_t hz : {200000000u,250000000u,280000000u,360000000u})
    for(uint32_t period : {20000000u,16683333u}) {
        CvbsCaptureSync sync; sync.configure(true,Channel(channel),1);
        auto m=metadata(channel);m.samples=520192;m.ring=524288;m.timebaseNs=500000;
        m.samplesPerSecond=hz==280000000 ? Rational{140000000,11} :
            hz==360000000 ? Rational{22500000,1} : Rational{12500000,1};
        const auto rate=m.samplesPerSecond.value();
        const uint32_t field=uint32_t(period*rate/1e9+.5),prefix=uint32_t(rate*.001+.5);
        TEST_ASSERT_TRUE(sync.accepts(m));
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(100000000,hz)));
        const uint64_t base=100000000;
        for(unsigned i=0;i<2;++i) {
            ++m.sequence;++m.timestampUs;
            sync.anchor(m,at(base+uint64_t(i)*period*2,hz),prefix,i!=0);
            sync.observe(m,prefix,field,1,1,true,true);
        }
        auto now=at(base+period*2+1000000,hz);
        const auto count=sync.overlapPoints(m,now);
        if(hz==360000000) { TEST_ASSERT_EQUAL_UINT32(0,count);continue; }
        TEST_ASSERT_TRUE(count && count<=CvbsCaptureSync::SlotPoints-CvbsCaptureSync::SlotReserve);
        TEST_ASSERT_EQUAL_UINT32(0,count%4);
        // Changing any acquisition context refuses half allocation before DMA.
        auto changed=m;changed.timebaseNs*=2;
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(changed,now));
        changed=m;changed.channels[channel^1].enabled=true;
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(changed,now));
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(base+2000000000,hz)));
        auto half=m;half.samples=count;half.ring=CvbsCaptureSync::SlotPoints;
        // Many consecutive short windows retain timing only with a fresh,
        // complete, correctly phased observation. Repolls do not add evidence.
        for(unsigned i=2;i<30;++i) {
            ++half.sequence;++half.timestampUs;
            TEST_ASSERT_TRUE(sync.accepts(half));
            sync.anchor(half,at(base+uint64_t(i)*period*2,hz),prefix,true);
            TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(base+uint64_t(i)*period*2+1000000,hz)));
            sync.observe(half,prefix,field,1,0,false,true);
            TEST_ASSERT_TRUE(sync.tracked(half));
            TEST_ASSERT_EQUAL_UINT32(count,sync.overlapPoints(m,at(base+uint64_t(i)*period*2+1000000,hz)));
            TEST_ASSERT_EQUAL_UINT32(count,sync.windowPoints(half,at(base+uint64_t(i)*period*2+1000000,hz)));
        }
        ++half.sequence;++half.timestampUs;
        sync.anchor(half,at(base+uint64_t(30)*period*2,hz),prefix,true);
        sync.observe(half,prefix+uint32_t(rate*.0002),field,1,0,false,true);
        TEST_ASSERT_FALSE(sync.tracked(half)); // Phase slipped by 200 us.
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(base+uint64_t(30)*period*2+1000000,hz)));
        // A different clock invalidates the acquired phase, even in the trial.
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(base+period*2+1000000,360000000)));
    }
}
void overlap_cadence() {
    // Discrete-time oracle only: no assertion about Cortex-M7 bus contention.
    // One pending record, frozen until the current decode releases its slot.
    for(uint32_t period : {20000000u,16683333u})
    for(uint64_t decode : {10000000ULL,50000000ULL,78100000ULL,150000000ULL}) {
        const uint64_t window=period+(period>18000000 ? 200000 : 2000000);
        constexpr uint64_t prefix=1000000,sync=8000000,handoff=2000000;
        uint64_t start=uint64_t(period)*2+window-prefix,previousBoundary=0;
        VideoPhaseLock phase;phase.observe(at(uint64_t(period)*2,280000000),0,period,1,1);
        uint64_t intervals=0;
        for(unsigned i=0;i<20;++i) {
            uint64_t wait;
            const uint64_t arm=start+sync+prefix;
            TEST_ASSERT_TRUE(phase.next(at(arm,280000000),1,wait));
            const uint64_t boundary=arm+wait;
            TEST_ASSERT_TRUE(boundary>previousBoundary);
            const uint64_t observed=(arm/(uint64_t(period)*2)+1)*(uint64_t(period)*2);
            TEST_ASSERT_UINT64_WITHIN(6,observed,boundary);
            const uint64_t frozen=boundary+window-prefix;
            const uint64_t next=std::max(start+decode,frozen)+handoff;
            TEST_ASSERT_TRUE(next>=frozen && next>=start+decode);
            if(decode==78100000)TEST_ASSERT_EQUAL_UINT64(decode+handoff,next-start);
            intervals+=next-start;start=next;previousBoundary=boundary;
            // The decoder refreshes from the observed V, not from our rounded
            // prediction; do not feed timer quantisation back into the oracle.
            phase.observe(at(observed,280000000),0,period,1,1);
        }
        TEST_ASSERT_TRUE(intervals>=decode*20);
    }
}
void overlap_rejection() {
    for(unsigned reason=0;reason<5;++reason) {
        CvbsCaptureSync sync;sync.configure(true,Channel::Ch1,1);
        auto m=metadata(0);m.samples=520192;m.ring=524288;m.samplesPerSecond={12500000,1};
        TEST_ASSERT_TRUE(sync.accepts(m));
        for(unsigned i=0;i<2;++i) {
            ++m.sequence;++m.timestampUs;
            sync.anchor(m,at(100000000+i*40000000,280000000),12500,true);
            sync.observe(m,12500,250000,1,1,true,true);
        }
        m.samples=252500;m.ring=CvbsCaptureSync::SlotPoints;++m.sequence;++m.timestampUs;
        TEST_ASSERT_TRUE(sync.accepts(m));
        sync.anchor(m,at(180000000,280000000),12500,reason!=0);
        sync.observe(m,12500,reason==4 ? 208542 : 250000,reason==1 ? 2 : reason==2 ? 0 : 1,0,false,reason!=3);
        TEST_ASSERT_FALSE(sync.tracked(m));
        TEST_ASSERT_EQUAL_UINT32(0,sync.phase().periodNs());
    }
}
void fullscreen_window_guards() {
    for(uint32_t hz:{200000000u,250000000u,280000000u,360000000u})
    for(uint32_t period:{20000000u,16683333u}) {
        auto m=metadata(0);m.samples=520192;m.ring=524288;
        m.samplesPerSecond=hz==360000000 ? Rational{90000000,7} : Rational{12500000,1};
        CvbsCaptureSync sync;sync.configure(true,Channel::Ch1,1);
        TEST_ASSERT_TRUE(sync.accepts(m));
        const uint32_t field=uint32_t(period*m.samplesPerSecond.value()/1e9+.5),prefix=uint32_t(m.samplesPerSecond.value()*.001);
        for(unsigned i=0;i<2;++i) {
            ++m.sequence;++m.timestampUs;sync.anchor(m,at(100000000+uint64_t(i)*period*2,hz),prefix,true);
            sync.observe(m,prefix,field,1,1,true,true);
        }
        auto now=at(100000000+uint64_t(period)*2+1000000,hz);
        const auto normal=sync.overlapPoints(m,now);
        sync.fullPicture(true);
        TEST_ASSERT_EQUAL_UINT32(normal,sync.overlapPoints(m,now));
        if(!normal)continue;
        auto half=m;half.samples=normal;half.ring=CvbsCaptureSync::SlotPoints;
        const auto pos=sync.triggerPosition(half,hz);
        const uint32_t pre=uint64_t(normal-1)*pos/1000;
        const double before=pre/m.samplesPerSecond.value();
        TEST_ASSERT_TRUE(before <= (period>18000000 ? .0001 : .001));
        TEST_ASSERT_TRUE(before > (period>18000000 ? .000079 : .000979));
        TEST_ASSERT_EQUAL_UINT32(4096,CvbsCaptureSync::SlotReserve);
        for(unsigned late:{0u,1u,1024u,4096u}) {
            const uint64_t event=1000000, end=event-pre+normal+late;
            const uint64_t first=end-CvbsCaptureSync::SlotPoints;
            uint64_t selected=0;
            TEST_ASSERT_TRUE(CvbsCaptureSync::anchoredWindow(first,end,event,normal,pre,selected));
            TEST_ASSERT_EQUAL_UINT64(event-pre,selected);
        }
        uint64_t selected=123;
        TEST_ASSERT_FALSE(CvbsCaptureSync::anchoredWindow(100,200,99,20,0,selected));
        TEST_ASSERT_FALSE(CvbsCaptureSync::anchoredWindow(100,200,190,20,0,selected));
        TEST_ASSERT_FALSE(CvbsCaptureSync::anchoredWindow(0,200,5,20,6,selected));
        TEST_ASSERT_FALSE(CvbsCaptureSync::anchoredWindow(200,100,190,20,0,selected));
        TEST_ASSERT_EQUAL_UINT64(123,selected);
    }
}
void overlap360_budget() {
    // Test the runtime policy in both the experiment-enabled and disabled builds.
    TEST_ASSERT_EQUAL_UINT32(4096,CvbsCaptureSync::SlotReserve);
    for(unsigned channel : {0u,1u})
    for(uint32_t period : {16683333u,19968000u,20000000u,20005000u,20032000u,20100000u})
    for(Rational rate : {Rational{90000000,7},Rational{22500000,1},Rational{12500000,1}}) {
        CvbsCaptureSync sync;sync.configure(true,Channel(channel),1);
        auto m=metadata(channel);m.samples=520192;m.ring=524288;m.samplesPerSecond=rate;
        TEST_ASSERT_TRUE(sync.accepts(m));
        const uint32_t field=uint32_t(period*rate.value()/1e9+.5),prefix=uint32_t(rate.value()*.001);
        for(unsigned i=0;i<2;++i) {
            ++m.sequence;++m.timestampUs;
            sync.anchor(m,at(100000000+uint64_t(i)*period*2),prefix,true);
            sync.observe(m,prefix,field,1,1,true,true);
            if(!i)TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(101000000)));
        }
        const auto now=at(100000000+uint64_t(period)*2+1000000);
        const auto count=sync.overlapPoints(m,now);
        if(!OPENOSC_CVBS_OVERLAP_360 || rate.denominator!=7 || period>20070000) {
            TEST_ASSERT_EQUAL_UINT32(0,count);continue;
        }
        const uint32_t measured=sync.phase().periodNs();
        const uint32_t wanted=uint32_t(std::ceil((measured+(period>18000000 ? 0 : 2000000))*rate.value()/1e9)+3)&~3u;
        TEST_ASSERT_EQUAL_UINT32(wanted,count);
        TEST_ASSERT_TRUE(count<=CvbsCaptureSync::SlotPoints-CvbsCaptureSync::SlotReserve);
        auto half=m;half.samples=count;half.ring=CvbsCaptureSync::SlotPoints;
        const unsigned position=sync.triggerPosition(half,360000000);
        const double before=uint64_t(count-1)*position/1000/rate.value();
        const double desired=period>18000000 ? .0008 : .001;
        TEST_ASSERT_TRUE(before<=desired && before>desired-.000021);
        // Even a stop one full reserve late plus 100 us prediction error keeps
        // at least five PAL H periods before V. No shorter DMA reserve.
        TEST_ASSERT_TRUE(before-CvbsCaptureSync::SlotReserve/rate.value()-.0001>.00032);
        const double after=(count-1)/rate.value()-before;
        TEST_ASSERT_TRUE(after>=measured/1e9+(period>18000000 ? -.0008 : .001)-.000001);
        // Serial and other clocks keep their original pretrigger calculation.
        TEST_ASSERT_EQUAL_UINT16(uint16_t(rate.value()/m.samples),sync.triggerPosition(m,360000000));
        TEST_ASSERT_EQUAL_UINT16(uint16_t(rate.value()/count),sync.triggerPosition(half,280000000));
        auto changed=m;changed.channels[channel^1].enabled=true;
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(changed,now));
        changed=m;changed.timebaseNs*=2;TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(changed,now));
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(2000000000)));
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(now.milliseconds*1000000ULL,280000000)));
    }
}
#if OPENOSC_CVBS_OVERLAP_360
void overlap360_recovery() {
    for(unsigned reason=0;reason<7;++reason) {
        CvbsCaptureSync sync;sync.configure(true,Channel::Ch1,1);
        auto m=metadata(0);m.samples=520192;m.ring=524288;m.samplesPerSecond={90000000,7};
        TEST_ASSERT_TRUE(sync.accepts(m));
        constexpr uint32_t field=257143,prefix=10286;
        for(unsigned i=0;i<2;++i) {
            ++m.sequence;++m.timestampUs;sync.anchor(m,at(100000000+i*40000000),prefix,true);
            sync.observe(m,prefix,field,1,1,true,true);
        }
        m.samples=sync.overlapPoints(m,at(141000000));TEST_ASSERT_TRUE(m.samples);
        m.ring=CvbsCaptureSync::SlotPoints;++m.sequence;++m.timestampUs;
        TEST_ASSERT_TRUE(sync.accepts(m));sync.anchor(m,at(180000000),prefix,reason!=0);
        sync.observe(m,prefix+(reason==5 ? 1300 : 0),reason==4 ? 214500 : field,
                     reason==1 ? 2 : reason==2 ? 0 : 1,0,false,reason!=3);
        if(reason==6) { // The good path alone keeps the measured phase.
            TEST_ASSERT_TRUE(sync.tracked(m));TEST_ASSERT_TRUE(sync.overlapPoints(m,at(181000000)));continue;
        }
        TEST_ASSERT_FALSE(sync.tracked(m));TEST_ASSERT_EQUAL_UINT32(0,sync.phase().periodNs());
        TEST_ASSERT_EQUAL_UINT32(0,sync.overlapPoints(m,at(181000000)));
    }
}
#endif
#endif

#endif
}
void setUp() {}
void tearDown() {}
int main() {
    UNITY_BEGIN(); RUN_TEST(schedule); RUN_TEST(clocks_and_expiry);
#if OPENOSC_CVBS_CAPTURE_SYNC
    RUN_TEST(handoff_and_context); RUN_TEST(window_and_provenance); RUN_TEST(record_ownership);
    RUN_TEST(bounded_window); RUN_TEST(capture_cadence);
#if OPENOSC_CVBS_OVERLAP
    RUN_TEST(overlap_budget_and_tracking); RUN_TEST(overlap_rejection); RUN_TEST(overlap_cadence);
    RUN_TEST(fullscreen_window_guards);
    RUN_TEST(overlap360_budget);
#if OPENOSC_CVBS_OVERLAP_360
    RUN_TEST(overlap360_recovery);
#endif
#endif
#endif
    return UNITY_END();
}
