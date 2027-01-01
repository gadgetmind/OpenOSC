#include "openosc/ui/scope/cvbs_config.hpp"
#include "openosc/ui/scope/cvbs_readout.hpp"
#include "openosc/ui/scope/cvbs_field_lock.hpp"
#include <unity.h>
using namespace openosc::plot::cvbs_poc;
void setUp() {}
void tearDown() {}
SignalInfo full() {
    SignalInfo s; s.lineHz=15625; s.fieldMilliHz=50000; s.rasterLines=625;
    s.measured=s.interlaced=true; s.system=openosc::plot::cvbs_colour::System::Pal;
    return s;
}
void test_three_distinct_partials_expire_timing() {
    ReadoutHistory h; auto s=full(); h.update(s,1,100000);
    s.partial=true; s.fieldMilliHz=0; s.rasterLines=0; s.interlaced=false;
    h.update(s,2,200000);
    TEST_ASSERT_FALSE(h.info().partial); TEST_ASSERT_EQUAL(50000,h.info().fieldMilliHz);
    for(unsigned i=0;i<20;++i)h.update(s,2,200000);
    TEST_ASSERT_FALSE(h.info().partial);
    h.update(s,3,300000); TEST_ASSERT_FALSE(h.info().partial);
    h.update(s,4,400000); TEST_ASSERT_TRUE(h.info().partial);
    TEST_ASSERT_EQUAL(0,h.info().fieldMilliHz); TEST_ASSERT_FALSE(h.info().interlaced);
    h.update(full(),5,500000); TEST_ASSERT_FALSE(h.info().partial);
}
void test_initial_partial_does_not_invent_timing() {
    ReadoutHistory h;auto s=full();s.partial=true;s.fieldMilliHz=0;s.rasterLines=0;s.interlaced=false;
    h.update(s,1,100000); TEST_ASSERT_TRUE(h.info().partial); TEST_ASSERT_EQUAL(0,h.info().fieldMilliHz);
}
void test_readout_time_loss_and_standard_reset() {
    ReadoutHistory h;auto s=full();h.update(s,1,100000);
    s.partial=true;s.fieldMilliHz=0;s.rasterLines=0;
    h.update(s,2,1200000); TEST_ASSERT_TRUE(h.info().partial);
    h.update(full(),3,1300000);
    s.system=openosc::plot::cvbs_colour::System::Ntsc;s.lineHz=15734;
    h.update(s,4,1400000); TEST_ASSERT_TRUE(h.info().partial); TEST_ASSERT_EQUAL(0,h.info().fieldMilliHz);
    h.clear(); TEST_ASSERT_FALSE(h.info().measured);
}
#if OPENOSC_CVBS_FIELD_LOCK
void test_field_gate_is_bounded_and_hold_is_not_retry() {
    FieldGate g;
    TEST_ASSERT_FALSE(g.skip(1,1,true,false,false,1,100000));
    TEST_ASSERT_TRUE(g.skip(1,2,true,false,true,2,150000));
    for(unsigned i=0;i<10;++i)TEST_ASSERT_TRUE(g.skip(1,2,true,false,true,2,150000));
    TEST_ASSERT_TRUE(g.skip(1,2,true,false,true,3,200000));
    TEST_ASSERT_FALSE(g.skip(1,2,true,false,true,4,250000));
    TEST_ASSERT_FALSE(g.skip(1,1,true,false,true,5,300000));
    TEST_ASSERT_FALSE(g.skip(1,2,true,false,true,6,700000));
}
void test_field_gate_requires_complete_known_field() {
    FieldGate g;TEST_ASSERT_FALSE(g.skip(1,1,true,false,false,1,0));
    TEST_ASSERT_TRUE(g.skip(1,1,false,false,true,2,0));
    TEST_ASSERT_FALSE(g.skip(1,0,false,false,true,3,0));
    TEST_ASSERT_FALSE(g.skip(1,2,true,true,true,4,0));
    TEST_ASSERT_FALSE(g.skip(0,2,true,false,true,5,0));
}
#endif
int main(int,char**) {
    UNITY_BEGIN();
    RUN_TEST(test_three_distinct_partials_expire_timing);
    RUN_TEST(test_initial_partial_does_not_invent_timing);
    RUN_TEST(test_readout_time_loss_and_standard_reset);
#if OPENOSC_CVBS_FIELD_LOCK
    RUN_TEST(test_field_gate_is_bounded_and_hold_is_not_retry);
    RUN_TEST(test_field_gate_requires_complete_known_field);
#endif
    return UNITY_END();
}
