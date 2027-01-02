#pragma once
#include <cstdint>

#ifndef OPENOSC_ADC_TIMING_TEST
#define OPENOSC_ADC_TIMING_TEST 0
#endif

namespace openosc::scope {
// CVBS-local recommendation, latched by prepare() after capture quiesce.
// Nothing here accesses a timer or a live DMA stream.
class CvbsAdcClock {
public:
    void recommend(bool inverted) { recommended_=inverted; }
    void leave() { recommended_=false; clockHz_=0; }
    bool clockChanged(uint32_t hz,bool cvbs) {
        if(!cvbs) { clockHz_=0; return false; }
        if(clockHz_==hz) return false;
        clockHz_=hz;
        return true;
    }
    void prepare(uint32_t hz,uint16_t psc,uint16_t period,bool interleaved,bool rolling,bool cvbs) {
        active_=recommended_ && cvbs && hz==360000000 && psc==6 && period==4 && !interleaved && !rolling;
    }
    bool inverted() const { return active_; }
private:
    bool recommended_=false,active_=false;
    uint32_t clockHz_=0;
};
inline CvbsAdcClock cvbsAdcClock;

// Temporary ZT703S diagnostic. Keys change only the pending request; capture
// latches it after quiesce. Manual choices survive captures at the same clock.
class AdcTimingTest {
public:
    static constexpr unsigned Count=6;
    struct Choice { bool inverted; int8_t shift; };
    struct Tag {
        uint8_t choice:3, eligible:1, known:1, polarityOnly:1;
        constexpr Tag(uint8_t c=0,bool e=false,bool k=false,bool p=false):choice(c),eligible(e),known(k),polarityOnly(p) {}
        constexpr unsigned count() const { return polarityOnly ? 2 : Count; }
    };
    static_assert(sizeof(Tag)==1);
    struct Plan {
        uint32_t timerHz=0;
        uint16_t prescaler=0, period=0;
        Tag tag{};
        bool matches(uint32_t hz,uint16_t psc,uint16_t arr) const {
            return timerHz==hz && prescaler==psc && period==arr;
        }
        uint32_t laneCompare(unsigned lane) const {
            return uint32_t(int(period*(2*lane+1)/2)+choice(tag.choice).shift);
        }
    };
    static constexpr Choice choice(unsigned n) {
        // First compare polarity alone, then sweep each side of the midpoint.
        return {n==1 || n>=4, int8_t(n==2 || n==4 ? -1 : n==3 || n==5 ? 1 : 0)};
    }
    static constexpr bool eligible(uint32_t hz,uint16_t psc,uint16_t period,bool interleaved,bool rolling) {
        // 360/90: 90/7 and 22.5 MS/s. 280/140: the normal CVBS 140/11 plan.
        // No interleaving, rolling, maximum-rate capture or other run modes.
        return ((hz==360000000 && (psc==6 || psc==3) && period==4) ||
                (hz==280000000 && psc==10 && period==2)) && !interleaved && !rolling;
    }
    void enable(bool on) { enabled_=on; if(!on) requested_=0; }
    void recommend(bool inverted) { requested_=uint8_t(inverted); }
    unsigned requested() const { return requested_; }
    unsigned count() const { return active_.tag.count(); }
    void next() { if(enabled_) requested_=uint8_t((requested_+1)%count()); }
    const Plan &prepare(uint32_t hz,uint16_t psc,uint16_t period,bool interleaved,bool rolling,bool cvbs) {
        const bool use=enabled_ && cvbs && eligible(hz,psc,period,interleaved,rolling);
        const bool polarityOnly=use && period==2;
        // At period 2, +/-1 would put DMA on a boundary (last lane at ARR+1).
        // A clock change may bring a pending 360 MHz choice: retain only its
        // polarity, never its request shift. The old image keeps its own tag.
        if(polarityOnly)requested_=uint8_t(choice(requested_).inverted);
        active_={hz,psc,period,{uint8_t(use ? requested_ : 0),use,true,polarityOnly}};
        return active_;
    }
    const Plan &active() const { return active_; }
    bool inverted(uint32_t hz,uint16_t psc,uint16_t period) const {
        return active_.matches(hz,psc,period) && active_.tag.eligible && choice(active_.tag.choice).inverted;
    }
    // The record carries its own tag: prefetch may already have started the
    // next choice while the previous picture is still being decoded/displayed.
    void present(Tag tag,uint32_t rate) { picture_=tag; pictureRate_=rate; }
    Tag picture() const { return picture_; }
    uint32_t pictureRate() const { return pictureRate_; }
private:
    bool enabled_=false;
    uint8_t requested_=0;
    Plan active_{};
    Tag picture_{};
    uint32_t pictureRate_=0;
};
#if OPENOSC_ADC_TIMING_TEST
inline AdcTimingTest adcTimingTest;
#endif
// Enable/Apply and restoration of the saved CVBS view at boot use the same
// pending choice. The diagnostic override must agree with the production
// policy; neither changes an active capture or the metadata of a held image.
inline void recommendCvbsAdcClock(bool inverted) {
    cvbsAdcClock.recommend(inverted);
#if OPENOSC_ADC_TIMING_TEST
    adcTimingTest.recommend(inverted);
#endif
}
// Called only at a quiescent capture start. Keep production and diagnostic
// policies in step without overwriting manual trials on every capture.
inline void followCvbsAdcClock(uint32_t hz,bool cvbs) {
    if(cvbsAdcClock.clockChanged(hz,cvbs))
        recommendCvbsAdcClock(hz==360000000);
}
}
