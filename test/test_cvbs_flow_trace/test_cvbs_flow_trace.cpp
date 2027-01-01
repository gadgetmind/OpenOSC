#include <unity.h>
#include "openosc/ui/scope/cvbs_flow_trace.hpp"
using namespace openosc::plot::cvbs_flow;
static Trace trace;
void setUp() { trace.start(100,1000); }
void tearDown() {}
static void wraps_without_touching_guards() {
    for(unsigned n=0;n<Trace::Capacity+7;++n) trace.append(Event::Arm,{101,1000+n},n,n+1);
    Trace::Entry e;
    TEST_ASSERT_FALSE(trace.entry(7,e)); // Never export a mutable ring.
    trace.stop(102);
    TEST_ASSERT_EQUAL_UINT32(7,trace.first());
    TEST_ASSERT_FALSE(trace.entry(6,e));
    TEST_ASSERT_TRUE(trace.entry(7,e));
    TEST_ASSERT_EQUAL_UINT32(7,e.sequence);
    TEST_ASSERT_EQUAL_UINT32(Trace::Capacity+7,trace.count(Event::Arm));
}
static void quiet_timeout_and_hold_freeze() {
    trace.context(true,true,280000000,{101,1});
    trace.append(Event::DecodeBegin,{1100,2},1);
    TEST_ASSERT_FALSE(trace.active());
    TEST_ASSERT_EQUAL_UINT32(2,trace.stopReason());
    TEST_ASSERT_EQUAL_UINT32(0,trace.count(Event::DecodeBegin));
    trace.start(2000,1000);
    trace.context(true,false,280000000,{2000,3});
    TEST_ASSERT_TRUE(trace.active()); // Can arm the measurement while held.
    trace.context(true,true,280000000,{2010,4});
    trace.context(true,false,280000000,{2050,5});
    TEST_ASSERT_FALSE(trace.active());
    TEST_ASSERT_EQUAL_UINT32(3,trace.stopReason());
}
static void reasons_count_checks_but_coalesce_entries() {
    trace.block(Reason::SlotReaders,{101,1},7,3,1);
    trace.block(Reason::SlotReaders,{102,2},7,3,1);
    trace.block(Reason::Companion,{103,3},7);
    TEST_ASSERT_EQUAL_UINT32(2,trace.count(Reason::SlotReaders));
    TEST_ASSERT_EQUAL_UINT32(2,trace.count(Event::Block));
    trace.arm({104,4},8,257152,262144,2);
    trace.block(Reason::Companion,{105,5},8);
    TEST_ASSERT_EQUAL_UINT32(3,trace.count(Event::Block));
}
static void mailbox_preserves_isr_time_and_sequence() {
    trace.arm({101,1},9,257152,262144,2);
    trace.scheduled({102,2},1234567,20000000,1);
    trace.triggered({104,4}); trace.frozen({124,24});
    trace.append(Event::DecodeEnd,{130,30},8,1);
    trace.published({131,31},9,257152,262144);
    trace.stop(132);
    Trace::Entry e;
    TEST_ASSERT_TRUE(trace.entry(2,e));
    TEST_ASSERT_EQUAL_UINT32(unsigned(Event::Scheduled),unsigned(e.event));
    TEST_ASSERT_EQUAL_UINT32(102,e.ms);
    TEST_ASSERT_EQUAL_UINT32(9,e.sequence);
    TEST_ASSERT_EQUAL_UINT32(1234567,e.a);
    TEST_ASSERT_EQUAL_UINT32(20000000,e.b);
    TEST_ASSERT_TRUE(trace.entry(4,e));
    TEST_ASSERT_EQUAL_UINT32(unsigned(Event::Frozen),unsigned(e.event));
    TEST_ASSERT_EQUAL_UINT32(124,e.ms);
}
static void decode_display_and_timer_wrap() {
    trace.start(0xffffff00U,1000);
    trace.decoded({0xffffff01U,1},10,true,false);
    trace.drawn({0xffffff02U,2}); trace.submitted({0xffffff03U,3});
    trace.decoded({0xffffff04U,4},11,true,false);
    trace.presented({1,5},44);
    TEST_ASSERT_TRUE(trace.active());
    trace.stop(2);
    Trace::Entry e; TEST_ASSERT_TRUE(trace.entry(4,e));
    TEST_ASSERT_EQUAL_UINT32(10,e.sequence); // New decode cannot relabel the submitted picture.
    TEST_ASSERT_EQUAL_UINT32(44,e.a);
}
static void separate_poll_sites_do_not_flood_ring() {
    for(unsigned n=0;n<100;++n) {
        trace.block(Reason::Busy,{101+n,1},4);
        trace.block(Reason::UnknownPhase,{101+n,1},4);
        trace.block(Reason::PendingDraw,{101+n,1},4);
        trace.block(Reason::LcdPending,{101+n,1},4);
    }
    TEST_ASSERT_EQUAL_UINT32(4,trace.total());
    TEST_ASSERT_EQUAL_UINT32(100,trace.count(Reason::Busy));
    TEST_ASSERT_EQUAL_UINT32(100,trace.count(Reason::LcdPending));
}
static void result_counts_reset_and_unmatched_mailbox_is_ignored() {
    trace.arm({101,1},9,257152,262144,2);
    trace.triggered({102,2});
    trace.published({103,3},10,257152,262144);
    TEST_ASSERT_EQUAL_UINT32(0,trace.count(Event::Triggered));
    trace.decoded({104,4},10,true,false);
    trace.decoded({105,5},11,false,true);
    trace.decoded({106,6},12,false,false);
    TEST_ASSERT_EQUAL_UINT32(1,trace.count(Event::DecodeGood));
    TEST_ASSERT_EQUAL_UINT32(1,trace.count(Event::DecodeDeferred));
    TEST_ASSERT_EQUAL_UINT32(1,trace.count(Event::DecodeRejected));
    trace.start(200,1000);
    TEST_ASSERT_EQUAL_UINT32(0,trace.total());
    TEST_ASSERT_EQUAL_UINT32(0,trace.count(Event::DecodeGood));
    trace.published({201,1},9,257152,262144);
    TEST_ASSERT_EQUAL_UINT32(0,trace.count(Event::Triggered));
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(wraps_without_touching_guards);
    RUN_TEST(quiet_timeout_and_hold_freeze);
    RUN_TEST(reasons_count_checks_but_coalesce_entries);
    RUN_TEST(mailbox_preserves_isr_time_and_sequence);
    RUN_TEST(decode_display_and_timer_wrap);
    RUN_TEST(separate_poll_sites_do_not_flood_ring);
    RUN_TEST(result_counts_reset_and_unmatched_mailbox_is_ignored);
    return UNITY_END();
}
