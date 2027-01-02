#include "openosc/ui/scope/cvbs_checkpoint.hpp"
#include "openosc/companion/capture_window.hpp"
#include "openosc/ui/frame_flip.hpp"
#include <unity.h>
#include <initializer_list>

using namespace openosc;
namespace {
void retry_serviced_window_during_decode() {
    for(uint32_t start : {100u,UINT32_MAX-8}) {
        companion::CaptureWindow window;
        plot::CvbsCheckpoint check(start);
        TEST_ASSERT_TRUE(window.defer(start,true,false));
        window.service(start);
        unsigned firstStart=0,attempts=0;
        for(unsigned elapsed=0;elapsed<80;++elapsed) {
            if(!check.due(start+elapsed)) continue;
            ++attempts;
            if(!window.defer(start+elapsed,true,false)) { firstStart=elapsed; break; }
        }
        TEST_ASSERT_EQUAL_UINT32(12,firstStart);
        TEST_ASSERT_EQUAL_UINT32(4,attempts);
    }
}
void unserviced_window_is_not_stolen() {
    companion::CaptureWindow window;
    plot::CvbsCheckpoint check(0);
    TEST_ASSERT_TRUE(window.defer(0,true,false));
    for(unsigned ms=0;ms<80;++ms)
        if(check.due(ms)) TEST_ASSERT_TRUE(window.defer(ms,true,false));
    window.service(80); // Foreground finally gives the wire its real turn.
    TEST_ASSERT_TRUE(window.defer(91,true,false));
    TEST_ASSERT_FALSE(window.defer(92,true,false));
}
struct Panel : FrameFlip::Port {
    bool reload=false;
    void show(const void *,bool) override { reload=true; }
    bool reloading() const override { return reload; }
    bool scanning() const override { return true; }
    bool restart(const void *) override { TEST_FAIL_MESSAGE("Unexpected LCD restart"); return false; }
};
void flip_acknowledged_once_between_decode_rows() {
    Panel panel;
    int oldImage=0,newImage=1;
    FrameFlip flip(panel,&oldImage);
    plot::CvbsCheckpoint check(0);
    flip.present(&newImage,0);
    unsigned acknowledged=0,at=0;
    for(unsigned ms=0;ms<80;++ms) {
        if(ms==1) panel.reload=false; // Physical reload, independent of decode.
        if(!check.due(ms)) continue;
        if(const void *shown=flip.done(ms)) {
            TEST_ASSERT_EQUAL_PTR(&newImage,shown);
            ++acknowledged;at=ms;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(1,acknowledged);
    TEST_ASSERT_EQUAL_UINT32(4,at);
    TEST_ASSERT_FALSE(flip.pending());
}
}
void setUp() {}
void tearDown() {}
int main() {
    UNITY_BEGIN();
    RUN_TEST(retry_serviced_window_during_decode);
    RUN_TEST(unserviced_window_is_not_stolen);
    RUN_TEST(flip_acknowledged_once_between_decode_rows);
    return UNITY_END();
}
