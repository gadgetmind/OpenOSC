#include "openosc/ui/scope/cvbs_cadence.hpp"
#include "openosc/ui/scope/cvbs_picture_counter.hpp"
#include <unity.h>
using openosc::plot::CvbsCadence;
using openosc::plot::CvbsPictureCounter;
void setUp() {}
void tearDown() {}
static void start(CvbsCadence &c) { c.context(true,true,1000000);c.window(0,1000,0,0,0); }
static void picture(CvbsCadence &c,uint32_t seq,uint32_t ms) {
    c.arm(seq,(ms-40)*1000);c.ready(seq,(ms-20)*1000);
    c.begin(seq,(ms-15)*1000);c.end(seq,(ms-5)*1000,true,false);
    c.drawn();c.submitted();c.presented(seq,ms,ms*1000);
}
static void overlap_and_pending_lcd_flip_are_separate_records() {
    CvbsCadence c;start(c);
    c.arm(1,10000);c.ready(1,30000);c.begin(1,40000);
    c.arm(2,50000);c.end(1,80000,true,false);c.drawn();c.submitted();
    c.ready(2,90000);c.begin(2,100000);c.end(2,140000,true,false);
    c.presented(1,150,150000);
    TEST_ASSERT_EQUAL_UINT32(1,c.latest().sequence);
    TEST_ASSERT_EQUAL_UINT32(20,c.latest().acquisitionMs);
    TEST_ASSERT_EQUAL_UINT32(70,c.latest().lcdMs);
    c.drawn();c.submitted();c.presented(2,180,180000);
    c.window(2,1017,2,2,2);
    const auto &w=c.window();
    TEST_ASSERT_EQUAL_UINT32(2,w.counts.armed);
    TEST_ASSERT_EQUAL_UINT32(2,w.counts.ready);
    TEST_ASSERT_EQUAL_UINT32(2,w.counts.decoded);
    TEST_ASSERT_EQUAL_UINT32(2,w.counts.good);
    TEST_ASSERT_EQUAL_UINT32(2,w.counts.shown);
    TEST_ASSERT_EQUAL_UINT32(1,w.counts.overlap);
    TEST_ASSERT_EQUAL_UINT32(30,w.gapMinMs);
    TEST_ASSERT_EQUAL_UINT32(30,w.gapMaxMs);
    TEST_ASSERT_EQUAL_UINT32(2,c.fpsFrames());
    TEST_ASSERT_EQUAL_UINT32(1017,c.fpsMs());
    TEST_ASSERT_EQUAL_UINT32(2,w.matched);
    TEST_ASSERT_TRUE(c.latest().flags&CvbsCadence::Timed);
}
static void failures_deferred_and_repaint_are_not_new_pictures() {
    CvbsCadence c;start(c);
    c.arm(1,10);c.ready(1,20);c.begin(1,30);c.end(1,40,false,false);
    c.begin(1,50);c.end(1,60,false,false);
    c.arm(2,70);c.ready(2,80);c.begin(2,90);c.end(2,100,false,true);
    picture(c,3,100);
    for(unsigned n=0;n<20;++n) {c.begin(3,110000);c.end(3,120000,true,false);c.drawn();c.submitted();c.presented(3,120,120000);}
    c.window(1,1000,3,2,1);
    TEST_ASSERT_EQUAL_UINT32(3,c.window().counts.decoded);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.rejected);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.deferred);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.good);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.shown);
}
static void context_changes_prime_a_full_window_and_hold_retains_it() {
    CvbsCadence c;c.context(true,true,1000000);
    picture(c,1,100);c.window(1,1001,1,1,1);
    TEST_ASSERT_EQUAL_UINT32(0,c.window().number); // Partial entry window discarded.
    TEST_ASSERT_EQUAL_UINT32(0,c.fpsMs());
    TEST_ASSERT_EQUAL_UINT32(0,c.fpsFrames());
    picture(c,2,1100);c.window(1,1012,2,2,2);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().number);
    c.context(true,false,1000000);picture(c,3,2100);c.window(1,1200,3,3,3);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.shown);
    TEST_ASSERT_EQUAL_UINT32(2,c.latest().sequence);
    TEST_ASSERT_FALSE(c.collecting());
    c.context(true,true,1000000);
    TEST_ASSERT_EQUAL_UINT32(0,c.latest().flags);
    TEST_ASSERT_EQUAL_UINT32(0,c.window().number);
    c.window(0,1000,3,3,3);picture(c,4,3100);c.window(1,1000,4,4,4);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().scheduled);
    c.context(true,true,280000000);
    TEST_ASSERT_EQUAL_UINT32(0,c.latest().flags);
    TEST_ASSERT_EQUAL_UINT32(280000000,c.hz());
}
static void integer_clock_wrap_is_safe() {
    CvbsCadence c;start(c);
    c.arm(1,0xfffffff0u);c.ready(1,20);c.begin(1,30);c.end(1,40,true,false);
    c.drawn();c.submitted();c.presented(1,0xfffffff0u,50);
    TEST_ASSERT_EQUAL_UINT32(0,c.latest().acquisitionMs);
    TEST_ASSERT_TRUE(c.latest().flags&CvbsCadence::Timed);
    picture(c,2,70);
    c.window(2,1000,2,2,2);
    TEST_ASSERT_EQUAL_UINT32(86,c.window().gapMinMs);
}
static void obsolete_slots_cannot_be_misattributed() {
    CvbsCadence c;start(c);
    c.arm(1,10);c.ready(1,20);c.begin(1,30);c.end(1,40,true,false);c.drawn();c.submitted();
    c.arm(9,100); // Same bounded slot, a different acquisition.
    c.presented(1,100,100000);
    TEST_ASSERT_EQUAL_UINT32(0,c.latest().flags);
    c.window(1,1000,0,0,0);
    TEST_ASSERT_EQUAL_UINT32(1,c.window().counts.shown); // LCD count remains true.
}
static void old_obscured_pictures_have_no_cycle_latency_claim() {
    CvbsCadence c;start(c);
    c.arm(1,1);c.ready(1,20);c.begin(1,30);c.end(1,40,true,false);c.drawn();c.submitted();
    c.window(0,1000,0,0,0);c.window(0,1000,0,0,0);
    c.presented(1,2500,2500000);
    TEST_ASSERT_TRUE(c.latest().flags&CvbsCadence::Shown);
    TEST_ASSERT_FALSE(c.latest().flags&CvbsCadence::Timed);
    c.arm(2,3000000);c.ready(2,3000020);c.begin(2,3000030);c.end(2,3000040,true,false);c.drawn();c.submitted();
    c.window(0,20000,0,0,0); // Long UI stall could span multiple DWT wraps.
    c.presented(2,23000,1234);
    TEST_ASSERT_FALSE(c.latest().flags&CvbsCadence::Timed);
}
static void production_picture_counter_and_cadence_agree() {
    CvbsCadence c;CvbsPictureCounter p;start(c);
    for(unsigned seq=1;seq<=30;++seq) {
        c.begin(seq,seq*100);c.end(seq,seq*100+10,true,false);p.decoded(seq,seq*1000);
        if(seq%3==0) continue; // Decoded pictures sometimes never reach LCD.
        c.drawn();p.drawn();c.submitted();p.submitted();p.completed();
        c.presented(p.pictures(),seq*50,seq*100+20);
        c.submitted();p.submitted();p.completed(); // UI refresh of same picture.
        c.presented(p.pictures(),seq*50+5,seq*100+30);
    }
    c.window(p.pictures(),1600,0,0,0);
    TEST_ASSERT_EQUAL_UINT32(20,p.pictures());
    TEST_ASSERT_EQUAL_UINT32(p.pictures(),c.window().counts.shown);
    TEST_ASSERT_EQUAL_UINT32(30,c.window().counts.good);
    TEST_ASSERT_FALSE(c.latest().flags&CvbsCadence::Timed); // No live capture stamps.
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(overlap_and_pending_lcd_flip_are_separate_records);
    RUN_TEST(failures_deferred_and_repaint_are_not_new_pictures);
    RUN_TEST(context_changes_prime_a_full_window_and_hold_retains_it);
    RUN_TEST(integer_clock_wrap_is_safe);
    RUN_TEST(obsolete_slots_cannot_be_misattributed);
    RUN_TEST(old_obscured_pictures_have_no_cycle_latency_claim);
    RUN_TEST(production_picture_counter_and_cadence_agree);
    return UNITY_END();
}
