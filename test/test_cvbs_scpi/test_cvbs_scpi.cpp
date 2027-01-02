// This integration test uses the scripts/test_cvbs_scpi.py link harness.
#if OPENOSC_CVBS_FLOW_TRACE && OPENOSC_CVBS_PROFILE
// Parser -> actual Engine dispatcher -> actual system handler regression.
// Hardware backend and unrelated command families are stubs; the path under
// test is linked directly from production engine.cpp and system.cpp.
#include "openosc/scpi/engine.hpp"
#include "openosc/ui/scope/cvbs_flow_trace.hpp"
#include "openosc/ui/scope/cvbs_picture_counter.hpp"
#include <unity.h>
#include <string>
using namespace openosc;
using namespace openosc::scpi;
namespace openosc::plot::cvbs_flow {
Trace trace;
Trace::Stamp now() { return {100,28000000}; }
}
struct FakeBackend final : Backend {
    const ScopeRequest &scopeRequest() const override { static ScopeRequest r; return r; }
    const scope::FrameMetadata *configuration() const override { return nullptr; }
    const scope::FrameView *frame(bool) override { return nullptr; }
    const dmm::Result &meter() const override { static dmm::Result r; return r; }
    const char *serial() const override { return "test"; }
    const char *version() const override { return "test"; }
    bool multimeter() const override { return {}; }
    bool configureScope(const ScopeRequest &) override { return {}; }
    bool run(bool single) override { return {}; }
    void stop() override {  }
    bool held() const override { return {}; }
    bool waiting() const override { return {}; }
    void releaseFrame() override {  }
    DataStatus meterStatus() const override { return {}; }
    bool selectFunction(dmm::Function) override { return {}; }
    bool setAuto(bool) override { return {}; }
    bool setRange(unsigned) override { return {}; }
    bool holdMeter(bool) override { return {}; }
    bool relativeMeter(bool) override { return {}; }
    dmm::StatisticsView meterStatistics() const override { return {}; }
    void resetMeterStatistics() override {  }
    MeasurementMode screen() const override { return {}; }
    bool screen(MeasurementMode) override { return {}; }
    bool busy() const override { return {}; }
    DataStatus operationStatus() const override { return {}; }
    generator::Snapshot generator() const override { return {}; }
    bool configureGenerator(const generator::Settings &) override { return {}; }
    bool output(bool enabled) override { return {}; }
    bool generatorStartup() const override { return {}; }
    bool generatorStartup(bool restore) override { return {}; }
    bool remote() const override { return {}; }
    bool remote(bool enabled) override { return {}; }
    dmm::Function meterFunction() const override { return {}; }
};
namespace openosc::scpi {
bool Engine::common(const Command &) { return false; }
bool Engine::settingsCommand(const Command &) { return false; }
bool Engine::pluginCommand(const Command &) { return false; }
bool Engine::uploadCommand(const Command &) { return false; }
bool Engine::generatorCommand(const Command &) { return false; }
bool Engine::decodeCommand(const Command &) { return false; }
bool Engine::analysisDataCommand(const Command &) { return false; }
bool Engine::menuCommand(const Command &) { return false; }
bool Engine::meterPrefixed(const Command &) { return false; }
bool Engine::meterSystemCommand(const Command &) { return false; }
bool Engine::meterProfileCommand(const Command &) { return false; }
bool Engine::scopeStateCommand(const Command &) { return false; }
bool Engine::scopeCommand(const Command &) { return false; }
bool Engine::arbitraryCommand(const Command &) { return false; }
bool Engine::menuQuery(const char *) { return false; }
int16_t Engine::uploadBegin(const Command &, uint32_t) { return -113; }
int16_t Engine::arbitraryBegin(const Command &, uint32_t) { return -113; }
}
static FakeBackend backend;
static int lastError;
static std::string command(const char *text) {
    Engine engine(backend);
    for(const char *p=text;*p;++p) TEST_ASSERT_TRUE(engine.feed(*p,100));
    TEST_ASSERT_TRUE(engine.feed('\n',100));
    Command c;
    TEST_ASSERT_TRUE(engine.parser_.take(c));
    engine.dispatch(c);
    lastError=engine.errors_.pop();
    return std::string(engine.response_,engine.responseSize_);
}
void setUp() { plot::cvbs_flow::trace.start(90,1000); lastError=0; }
void tearDown() {}
static void frozen_index_queries_reach_system_handler() {
    using namespace plot::cvbs_flow;
    trace.append(Event::Arm,{91,1},42,257152,262144,2);
    trace.append(Event::Published,{92,2},42,257152,262144);
    trace.stop(93);
    TEST_ASSERT_EQUAL_STRING("3,1",command("SYST:CVBS:TCO? 3").c_str());
    TEST_ASSERT_EQUAL_INT(0,lastError);
    TEST_ASSERT_EQUAL_STRING("0,91,1,42,3,2,257152,262144;1,92,2,42,8,0,257152,262144",command("SYST:CVBS:TEV? 0").c_str());
    TEST_ASSERT_EQUAL_INT(0,lastError);
    TEST_ASSERT_EQUAL_STRING("1,92,2,42,8,0,257152,262144",command("SYSTEM:CVBS:TEVENT? 1").c_str());
    TEST_ASSERT_EQUAL_INT(0,lastError);
}
static void live_queries_are_rejected_by_handler() {
    TEST_ASSERT_EQUAL_STRING("NAN",command("SYST:CVBS:TCO? 0").c_str());
    TEST_ASSERT_EQUAL_INT(-221,lastError);
}
static void invalid_indexes_and_unrelated_arguments_stay_rejected() {
    plot::cvbs_flow::trace.stop(99);
    for(const char *c:{"SYST:CVBS:TCO? -1","SYST:CVBS:TCO? 0.5","SYST:CVBS:TCO? 4294967296","SYST:CVBS:TCO? 68","SYST:CVBS:TEV? 0"}) {
        TEST_ASSERT_EQUAL_STRING("NAN",command(c).c_str());
        TEST_ASSERT_EQUAL_INT(-222,lastError);
    }
    TEST_ASSERT_EQUAL_STRING("NAN",command("SYST:CVBS:TRACE? 0").c_str());
    TEST_ASSERT_EQUAL_INT(-108,lastError);
    TEST_ASSERT_EQUAL_STRING("NAN",command("SYST:CVBS:LAST? 0").c_str());
    TEST_ASSERT_EQUAL_INT(-108,lastError);
}
static void start_stop_and_status_use_real_parser() {
    command("SYST:CVBS:TRACE 20");
    TEST_ASSERT_EQUAL_INT(0,lastError);
    TEST_ASSERT_EQUAL_UINT32(20000,plot::cvbs_flow::trace.duration());
    TEST_ASSERT_TRUE(command("SYST:CVBS:TRACE?").find("ACTIVE=1,START=100") == 0);
    command("SYST:CVBS:TRACE 0");
    TEST_ASSERT_FALSE(plot::cvbs_flow::trace.active());
}
int main() {
 UNITY_BEGIN();
 RUN_TEST(frozen_index_queries_reach_system_handler);
 RUN_TEST(live_queries_are_rejected_by_handler);
 RUN_TEST(invalid_indexes_and_unrelated_arguments_stay_rejected);
 RUN_TEST(start_stop_and_status_use_real_parser);
 return UNITY_END();
}

#else
#include <unity.h>
void setUp() {}
void tearDown() {}
static void dedicated_trace_harness_required() { TEST_IGNORE_MESSAGE("Run scripts/test_cvbs_scpi.py for SCPI trace integration"); }
int main() { UNITY_BEGIN(); RUN_TEST(dedicated_trace_harness_required); return UNITY_END(); }
#endif
