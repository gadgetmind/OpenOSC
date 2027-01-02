#include "openosc/ui/scope/cvbs_picture_counter.hpp"
#include <unity.h>
using openosc::plot::CvbsPictureCounter;
void setUp() {}
void tearDown() {}
static void flip(CvbsPictureCounter &counter) { counter.submitted(); counter.completed(); }

static void ui_refreshes_and_waiting_do_not_count() {
    CvbsPictureCounter c;
    for (unsigned i=0;i<20;++i) flip(c);
    TEST_ASSERT_EQUAL_UINT32(0,c.pictures());
    c.decoded(1,100);
    flip(c); // Decoded while obscured: no video draw.
    TEST_ASSERT_EQUAL_UINT32(0,c.pictures());
    c.drawn(); c.submitted();
    TEST_ASSERT_EQUAL_UINT32(0,c.pictures()); // Pending panel flip.
    c.completed();
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
    for (unsigned i=0;i<20;++i) flip(c); // Waiting screen or labels only.
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
}
static void hold_and_clipped_redraws_count_once() {
    CvbsPictureCounter c;
    for (unsigned i=0;i<20;++i) {
        c.decoded(1,100); // Re-decoding a held record after changing colour mode.
        c.drawn(); c.drawn(); flip(c);
    }
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
    c.decoded(1,200); c.drawn(); flip(c); // Sequence reuse, fresh timestamp.
    TEST_ASSERT_EQUAL_UINT32(2,c.pictures());
}
static void dropped_pictures_and_pending_flip() {
    CvbsPictureCounter c;
    c.decoded(1,100); c.decoded(2,200); c.drawn(); c.submitted();
    TEST_ASSERT_EQUAL_UINT32(2,c.readyToken());
    TEST_ASSERT_EQUAL_UINT32(2,c.drawnToken());
    TEST_ASSERT_EQUAL_UINT32(2,c.submittedToken());
    TEST_ASSERT_EQUAL_UINT32(0,c.completedToken());
    c.decoded(3,300); // Must not attribute this record to the pending flip.
    c.completed();
    TEST_ASSERT_EQUAL_UINT32(2,c.completedToken());
    TEST_ASSERT_EQUAL_UINT32(3,c.readyToken());
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
    flip(c);
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
    c.drawn(); flip(c);
    TEST_ASSERT_EQUAL_UINT32(2,c.pictures());
}
static void decoded_picture_waits_for_draw_but_not_for_flip() {
    CvbsPictureCounter c;
    TEST_ASSERT_FALSE(c.awaitingDraw());
    c.decoded(1,100);TEST_ASSERT_TRUE(c.awaitingDraw());
    c.submitted();c.completed();TEST_ASSERT_TRUE(c.awaitingDraw());
    c.drawn();TEST_ASSERT_FALSE(c.awaitingDraw());
    c.submitted();c.decoded(2,200);TEST_ASSERT_TRUE(c.awaitingDraw());
    c.completed();TEST_ASSERT_TRUE(c.awaitingDraw());
    TEST_ASSERT_EQUAL_UINT32(1,c.pictures());
    c.drawn();c.submitted();c.completed();TEST_ASSERT_FALSE(c.awaitingDraw());
    TEST_ASSERT_EQUAL_UINT32(2,c.pictures());
}
int main() {
    UNITY_BEGIN();
    RUN_TEST(decoded_picture_waits_for_draw_but_not_for_flip);
    RUN_TEST(ui_refreshes_and_waiting_do_not_count);
    RUN_TEST(hold_and_clipped_redraws_count_once);
    RUN_TEST(dropped_pictures_and_pending_flip);
    return UNITY_END();
}
