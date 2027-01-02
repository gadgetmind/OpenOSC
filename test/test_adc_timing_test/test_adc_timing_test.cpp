#include <unity.h>
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/cvbs_setup.hpp"
#include "openosc/ui/scope/adc_timing_text.hpp"
#include <cstring>
using namespace openosc::scope;
void setUp() {}
void tearDown() {}

void test_selection_waits_for_quiescent_capture_and_records_keep_provenance() {
    AdcTimingTest test;
    test.enable(true);
    const auto first=test.prepare(360000000,6,4,false,false,true);
    const auto old=first.tag;
#if OPENOSC_ADC_TIMING_TEST
    FrameMetadata metadata;
    metadata.adcTiming=old;
    const auto copy=metadata;
    TEST_ASSERT_TRUE(copy.adcTiming.known);
#endif
    test.present(old,12857142);
    test.next(); // May be pressed while HOLD or a decode owns the old slot.
    TEST_ASSERT_EQUAL_UINT8(0,test.active().tag.choice);
    TEST_ASSERT_FALSE(test.inverted(360000000,6,4));
    const auto second=test.prepare(360000000,6,4,false,false,true);
    TEST_ASSERT_TRUE(test.inverted(360000000,6,4));
    TEST_ASSERT_FALSE(test.inverted(360000000,3,4));
    TEST_ASSERT_EQUAL_UINT8(0,test.picture().choice);
    TEST_ASSERT_EQUAL_UINT8(0,old.choice);
    TEST_ASSERT_EQUAL_UINT8(1,second.tag.choice);
    // Completion of the old decode after prefetch cannot inherit new timing.
    test.present(old,12857142);
    TEST_ASSERT_EQUAL_UINT8(0,test.picture().choice);
    test.present(second.tag,22500000);
    TEST_ASSERT_EQUAL_UINT8(1,test.picture().choice);
    TEST_ASSERT_EQUAL_UINT32(22500000,test.pictureRate());
}
void test_all_choices_keep_four_dma_lanes_in_order_and_inside_timer() {
    AdcTimingTest test;
    test.enable(true);
    for(unsigned n=0;n<AdcTimingTest::Count;++n) {
        TEST_ASSERT_EQUAL_UINT(n,test.requested());
        for(uint16_t psc : {uint16_t(3),uint16_t(6)}) {
            const auto plan=test.prepare(360000000,psc,4,false,false,true);
            TEST_ASSERT_TRUE(plan.tag.eligible);
            TEST_ASSERT_TRUE(plan.tag.known);
            uint32_t previous=0;
            for(unsigned lane=0;lane<4;++lane) {
                const auto ccr=plan.laneCompare(lane);
                TEST_ASSERT_TRUE(ccr>previous);
                TEST_ASSERT_TRUE(ccr<4*plan.period);
                if(lane) TEST_ASSERT_EQUAL_UINT32(4,ccr-previous);
                previous=ccr;
            }
        }
        test.next();
    }
    TEST_ASSERT_EQUAL_UINT(0,test.requested());
}
void test_capture_windows_preserve_the_tag() {
#if OPENOSC_ADC_TIMING_TEST
    FrameMetadata m;
    m.samples=m.ring=64; m.samplesPerSecond={12500000,1}; m.layout=Layout::Linear;
    m.adcTiming={5,true,true};
    uint16_t samples[64]{};
    const uint16_t *banks[4]{samples};
    const FrameView frame(m,banks,64);
    const auto window=frame.slice(8,32).withPretrigger(4);
    TEST_ASSERT_TRUE(window.valid());
    TEST_ASSERT_TRUE(window.metadata().adcTiming.known);
    TEST_ASSERT_TRUE(window.metadata().adcTiming.eligible);
    TEST_ASSERT_EQUAL_UINT8(5,window.metadata().adcTiming.choice);
    m.adcTiming={1,true,true,true};
    const auto polarityWindow=FrameView(m,banks,64).slice(8,32).withPretrigger(4);
    TEST_ASSERT_EQUAL_UINT8(1,polarityWindow.metadata().adcTiming.choice);
    TEST_ASSERT_EQUAL_UINT(2,polarityWindow.metadata().adcTiming.count());
#endif
}
void test_other_rates_channels_and_modes_keep_factory_timing() {
    AdcTimingTest test;
    test.enable(true);
    for(unsigned n=0;n<5;++n)test.next(); // Inverted, late.
    for(uint32_t hz : {200000000u,250000000u,280000000u,360000000u})
    for(uint16_t psc : {uint16_t(0),uint16_t(3),uint16_t(6),uint16_t(10)})
    for(uint16_t period : {uint16_t(2),uint16_t(3),uint16_t(4)})
    for(bool interleaved : {false,true})
    for(bool rolling : {false,true})
    for(bool cvbs : {false,true}) {
        const auto plan=test.prepare(hz,psc,period,interleaved,rolling,cvbs);
        const bool allowed=((hz==360000000 && (psc==3 || psc==6) && period==4) ||
                            (hz==280000000 && psc==10 && period==2)) && !interleaved && !rolling && cvbs;
        TEST_ASSERT_EQUAL(allowed,plan.tag.eligible);
        if(!allowed) {
            TEST_ASSERT_EQUAL_UINT8(0,plan.tag.choice);
            TEST_ASSERT_FALSE(test.inverted(hz,psc,period));
            for(unsigned lane=0;lane<4;++lane)
                TEST_ASSERT_EQUAL_UINT32(period*(2*lane+1)/2,plan.laneCompare(lane));
        }
    }
}
void test_leaving_cvbs_forgets_choice_without_mutating_an_owned_record() {
    AdcTimingTest test;
    test.enable(true); test.next();
    const auto record=test.prepare(360000000,6,4,false,false,true);
    test.enable(false);
    test.next();
    TEST_ASSERT_EQUAL_UINT(0,test.requested());
    const auto normal=test.prepare(360000000,6,4,false,false,true);
    TEST_ASSERT_FALSE(normal.tag.eligible);
    TEST_ASSERT_FALSE(test.inverted(360000000,6,4));
    TEST_ASSERT_EQUAL_UINT8(1,record.tag.choice);
    test.enable(true);
    TEST_ASSERT_EQUAL_UINT8(0,test.prepare(360000000,6,4,false,false,true).tag.choice);
}
void test_overlay_distinguishes_pending_hold_unknown_and_unsupported_records() {
    AdcTimingTest test;
    test.enable(true);
    const auto plan=test.prepare(360000000,6,4,false,false,true);
    test.present(plan.tag,12857142);
    test.next();
    char next[64],actual[64];
    openosc::plot::adcTimingText(test,true,next,actual);
    TEST_ASSERT_NOT_NULL(std::strstr(next,"2/6 Inv +0"));
    TEST_ASSERT_NOT_NULL(std::strstr(actual,"1/6 Norm +0 12.857M"));
    test.prepare(360000000,6,4,false,false,true);
    openosc::plot::adcTimingText(test,false,next,actual);
    TEST_ASSERT_NOT_NULL(std::strstr(actual,"Waiting; setup 2/6 Inv +0"));
    test.prepare(250000000,9,2,false,false,true);
    openosc::plot::adcTimingText(test,false,next,actual);
    TEST_ASSERT_NOT_NULL(std::strstr(actual,"trial inactive"));
    test.present({},0); // File import has no in-memory trial provenance.
    openosc::plot::adcTimingText(test,true,next,actual);
    TEST_ASSERT_EQUAL_STRING("Image timing unknown",actual);
    for(unsigned n=0;n<AdcTimingTest::Count;++n) {
        const auto p=test.prepare(360000000,3,4,false,false,true);
        test.present(p.tag,22500000);
        openosc::plot::adcTimingText(test,true,next,actual);
        TEST_ASSERT_TRUE(std::strlen(next)<40 && std::strlen(actual)<40);
        test.next();
    }
}
void test_280_has_only_polarity_choices_with_unchanged_dma_midpoints() {
    AdcTimingTest test;
    test.enable(true);
    test.prepare(280000000,10,2,false,false,true);
    for(unsigned n=0;n<6;++n) {
        TEST_ASSERT_EQUAL_UINT(2,test.count());
        TEST_ASSERT_EQUAL_UINT(n%2,test.requested());
        const auto plan=test.prepare(280000000,10,2,false,false,true);
        TEST_ASSERT_TRUE(plan.tag.eligible);
        TEST_ASSERT_TRUE(plan.tag.polarityOnly);
        TEST_ASSERT_EQUAL(n%2==1,test.inverted(280000000,10,2));
        for(unsigned lane=0;lane<4;++lane) {
            TEST_ASSERT_EQUAL_UINT32(2*lane+1,plan.laneCompare(lane));
            TEST_ASSERT_TRUE(plan.laneCompare(lane)<4*plan.period);
        }
        test.present(plan.tag,12727272);
        char next[64],actual[64];
        openosc::plot::adcTimingText(test,true,next,actual);
        TEST_ASSERT_NOT_NULL(std::strstr(actual,n%2 ? "2/2 Inv +0 12.727M" : "1/2 Norm +0 12.727M"));
        test.next();
    }
}
void test_clock_changes_remove_pending_request_shift_and_keep_old_image_identity() {
    for(unsigned n=0;n<AdcTimingTest::Count;++n) {
        AdcTimingTest test;
        test.enable(true);
        test.prepare(360000000,6,4,false,false,true);
        for(unsigned i=0;i<n;++i)test.next();
        const auto old=test.prepare(360000000,6,4,false,false,true);
        test.present(old.tag,12857142);
        const auto current=test.prepare(280000000,10,2,false,false,true);
        TEST_ASSERT_EQUAL_UINT(AdcTimingTest::choice(n).inverted,test.requested());
        TEST_ASSERT_EQUAL_INT(0,AdcTimingTest::choice(current.tag.choice).shift);
        TEST_ASSERT_EQUAL_UINT8(n,test.picture().choice);
        char next[64],actual[64];
        openosc::plot::adcTimingText(test,true,next,actual);
        TEST_ASSERT_NOT_NULL(std::strstr(next,"/2"));
        TEST_ASSERT_NOT_NULL(std::strstr(actual,"/6"));
        test.present(current.tag,12727272);
        test.prepare(360000000,6,4,false,false,true);
        openosc::plot::adcTimingText(test,true,next,actual);
        TEST_ASSERT_NOT_NULL(std::strstr(next,"/6"));
        TEST_ASSERT_NOT_NULL(std::strstr(actual,"/2"));
        test.enable(false);
        TEST_ASSERT_EQUAL_UINT(0,test.requested());
        TEST_ASSERT_FALSE(test.prepare(280000000,10,2,false,false,true).tag.eligible);
    }
}

void test_setup_recommendation_is_latched_only_for_verified_cvbs_plan() {
    openosc::scope::CvbsAdcClock clock;
    clock.recommend(true);
    TEST_ASSERT_FALSE(clock.inverted()); // Setup, including HOLD, cannot change live timers.
    for(unsigned hz : {200000000u,250000000u,280000000u,360000000u})
    for(uint16_t psc : {uint16_t(3),uint16_t(6),uint16_t(10)})
    for(uint16_t period : {uint16_t(2),uint16_t(4)})
    for(bool cvbs : {false,true})
    for(bool interleaved : {false,true})
    for(bool rolling : {false,true}) {
        clock.prepare(hz,psc,period,interleaved,rolling,cvbs);
        TEST_ASSERT_EQUAL(hz==360000000 && psc==6 && period==4 && cvbs && !interleaved && !rolling,clock.inverted());
    }
    clock.prepare(360000000,6,4,false,false,true);TEST_ASSERT_TRUE(clock.inverted());
    clock.leave();TEST_ASSERT_TRUE(clock.inverted()); // An owned record keeps its clock until next start.
    clock.prepare(360000000,6,4,false,false,true);TEST_ASSERT_FALSE(clock.inverted());
    clock.recommend(true);const auto before=clock;
    clock.recommend(false);clock=before; // Failed Apply rolls back the pending recommendation.
    clock.prepare(360000000,6,4,false,false,true);TEST_ASSERT_TRUE(clock.inverted());
    clock.recommend(false);clock.prepare(280000000,10,2,false,false,true);TEST_ASSERT_FALSE(clock.inverted());
}
void test_apply_selects_recommended_diagnostic_choice_without_retagging_picture() {
    AdcTimingTest test;test.enable(true);
    auto old=test.prepare(280000000,10,2,false,false,true);test.present(old.tag,12727272);
    test.recommend(true);
    TEST_ASSERT_EQUAL_UINT(1,test.requested());
    TEST_ASSERT_EQUAL_UINT(0,test.picture().choice);
    auto plan=test.prepare(360000000,6,4,false,false,true);
    TEST_ASSERT_TRUE(test.inverted(360000000,6,4));
    TEST_ASSERT_EQUAL_UINT(1,plan.tag.choice);
    test.recommend(false);plan=test.prepare(280000000,10,2,false,false,true);
    TEST_ASSERT_FALSE(test.inverted(280000000,10,2));
}

void test_saved_cvbs_startup_recommends_both_policies_without_touching_capture() {
    for (unsigned mode=0;mode<openosc::RunModeCount;++mode) {
        cvbsAdcClock={};
#if OPENOSC_ADC_TIMING_TEST
        adcTimingTest={};
#endif
        const bool inverted=openosc::CvbsAcquisition::forRunMode(mode).invertedAdc;
        recommendCvbsAdcClock(inverted); // Same entry point as the boot path and Apply.
        TEST_ASSERT_FALSE(cvbsAdcClock.inverted());
#if OPENOSC_ADC_TIMING_TEST
        TEST_ASSERT_EQUAL_UINT(inverted,adcTimingTest.requested());
        TEST_ASSERT_FALSE(adcTimingTest.active().tag.known);
        TEST_ASSERT_FALSE(adcTimingTest.picture().known);
        adcTimingTest.enable(true); // First foreground CVBS activation must retain it.
        TEST_ASSERT_EQUAL_UINT(inverted,adcTimingTest.requested());
        adcTimingTest.prepare(360000000,6,4,false,false,true);
        TEST_ASSERT_EQUAL(inverted,adcTimingTest.inverted(360000000,6,4));
#endif
        cvbsAdcClock.prepare(360000000,6,4,false,false,true);
        TEST_ASSERT_EQUAL(inverted,cvbsAdcClock.inverted());
        cvbsAdcClock.prepare(360000000,6,4,false,false,false);
        TEST_ASSERT_FALSE(cvbsAdcClock.inverted()); // Ordinary scope retains factory timing.
    }
}

void test_clock_follow_preserves_manual_trials_until_transition() {
    cvbsAdcClock={};
#if OPENOSC_ADC_TIMING_TEST
    adcTimingTest={}; adcTimingTest.enable(true);
#endif
    for(unsigned hz : {280000000u,360000000u,250000000u,360000000u,200000000u}) {
        followCvbsAdcClock(hz,true);
        cvbsAdcClock.prepare(hz,6,4,false,false,true);
        TEST_ASSERT_EQUAL(hz==360000000,cvbsAdcClock.inverted());
#if OPENOSC_ADC_TIMING_TEST
        TEST_ASSERT_EQUAL_UINT(hz==360000000,adcTimingTest.requested());
        auto old=adcTimingTest.prepare(hz,6,4,false,false,true);
        adcTimingTest.present(old.tag,12857142);
        adcTimingTest.next();
        const auto manual=adcTimingTest.requested();
        followCvbsAdcClock(hz,true);
        TEST_ASSERT_EQUAL_UINT(manual,adcTimingTest.requested());
        TEST_ASSERT_EQUAL_UINT(old.tag.choice,adcTimingTest.picture().choice);
#endif
    }
    followCvbsAdcClock(360000000,true);
    // Clock following cannot remove the rate, interleave or rolling guards.
    cvbsAdcClock.prepare(360000000,3,4,false,false,true);
    TEST_ASSERT_FALSE(cvbsAdcClock.inverted());
    cvbsAdcClock.prepare(360000000,6,4,true,false,true);
    TEST_ASSERT_FALSE(cvbsAdcClock.inverted());
    cvbsAdcClock.prepare(360000000,6,4,false,true,true);
    TEST_ASSERT_FALSE(cvbsAdcClock.inverted());
    followCvbsAdcClock(360000000,false);
    cvbsAdcClock.prepare(360000000,6,4,false,false,false);
    TEST_ASSERT_FALSE(cvbsAdcClock.inverted());
    cvbsAdcClock.leave();
    followCvbsAdcClock(360000000,true);
    cvbsAdcClock.prepare(360000000,6,4,false,false,true);
    TEST_ASSERT_TRUE(cvbsAdcClock.inverted());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_clock_follow_preserves_manual_trials_until_transition);
    RUN_TEST(test_saved_cvbs_startup_recommends_both_policies_without_touching_capture);
    RUN_TEST(test_setup_recommendation_is_latched_only_for_verified_cvbs_plan);
    RUN_TEST(test_apply_selects_recommended_diagnostic_choice_without_retagging_picture);
    RUN_TEST(test_selection_waits_for_quiescent_capture_and_records_keep_provenance);
    RUN_TEST(test_all_choices_keep_four_dma_lanes_in_order_and_inside_timer);
    RUN_TEST(test_capture_windows_preserve_the_tag);
    RUN_TEST(test_other_rates_channels_and_modes_keep_factory_timing);
    RUN_TEST(test_leaving_cvbs_forgets_choice_without_mutating_an_owned_record);
    RUN_TEST(test_overlay_distinguishes_pending_hold_unknown_and_unsupported_records);
    RUN_TEST(test_280_has_only_polarity_choices_with_unchanged_dma_midpoints);
    RUN_TEST(test_clock_changes_remove_pending_request_shift_and_keep_old_image_identity);
    return UNITY_END();
}
