#include "openosc/application/cvbs_memory.hpp"
#include <initializer_list>
#include <unity.h>

using namespace openosc;
void setUp() {}
void tearDown() {}

static ScopeRequest previous() {
    ScopeRequest request;
    request.recordPoints = 65536;
    request.longerRecord = false;
    return request;
}

void test_recommendation_restores_memory_without_reverting_other_edits() {
    auto before = previous(), current = before;
    CvbsMemory memory;
    CvbsMemory::recommend(current);
    TEST_ASSERT_EQUAL_UINT32(524288, current.recordPoints);
    TEST_ASSERT_TRUE(current.longerRecord);
    memory.remember(before, current);
    current.timebaseNs = 100000;
    current.frontend.enabled[1] = true;
    current.trigger.mode = scope::TriggerMode::Normal;
    unsigned applied = 0;
    TEST_ASSERT_TRUE(memory.restore(current, [&](const ScopeRequest &next) {
        current = next; ++applied; return true;
    }));
    TEST_ASSERT_EQUAL_UINT32(before.recordPoints, current.recordPoints);
    TEST_ASSERT_FALSE(current.longerRecord);
    TEST_ASSERT_EQUAL_UINT64(100000, current.timebaseNs);
    TEST_ASSERT_TRUE(current.frontend.enabled[1]);
    TEST_ASSERT_TRUE(current.trigger.mode == scope::TriggerMode::Normal);
    TEST_ASSERT_FALSE(memory.pending());
    memory.restore(current, [&](const ScopeRequest &) { ++applied; return true; });
    TEST_ASSERT_EQUAL_UINT32(1, applied);
}

void test_manual_memory_edits_are_kept_independently_even_after_round_trip() {
    for (bool editDepth : {false, true}) {
        auto before = previous(), current = before;
        CvbsMemory memory;
        CvbsMemory::recommend(current);
        memory.remember(before, current);
        if (editDepth) current.recordPoints = 262144;
        else current.longerRecord = false;
        memory.observe(current);
        // The user then chooses the CVBS value again: it is still their edit, not ours to undo.
        CvbsMemory::recommend(current);
        memory.observe(current);
        memory.restore(current, [&](const ScopeRequest &next) { current = next; return true; });
        TEST_ASSERT_EQUAL_UINT32(editDepth ? 524288 : before.recordPoints, current.recordPoints);
        TEST_ASSERT_EQUAL(!editDepth, current.longerRecord);
    }
}

void test_busy_restore_retries_and_reentry_keeps_original_snapshot() {
    auto before = previous(), current = before;
    CvbsMemory memory;
    CvbsMemory::recommend(current);
    memory.remember(before, current);
    TEST_ASSERT_FALSE(memory.restore(current, [](const ScopeRequest &) { return false; }));
    TEST_ASSERT_TRUE(memory.pending());
    TEST_ASSERT_EQUAL_UINT32(524288, current.recordPoints);
    memory.remember(current, current); // Re-enter before the blocked restore has completed.
    TEST_ASSERT_TRUE(memory.restore(current, [&](const ScopeRequest &next) { current = next; return true; }));
    TEST_ASSERT_TRUE(before.same(current));
    TEST_ASSERT_FALSE(memory.pending());
}

void test_keep_cancel_failed_setup_and_boot_have_no_undo() {
    CvbsMemory memory;
    auto current = previous();
    unsigned applied = 0;
    // Only a successfully applied recommendation calls remember().
    CvbsMemory::recommend(current);
    TEST_ASSERT_TRUE(memory.restore(current, [&](const ScopeRequest &) { ++applied; return true; }));
    TEST_ASSERT_EQUAL_UINT32(0, applied);
    TEST_ASSERT_EQUAL_UINT32(524288, current.recordPoints);
    memory.remember(current, current); // Already recommended: no restart needed on exit.
    TEST_ASSERT_FALSE(memory.pending());
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_recommendation_restores_memory_without_reverting_other_edits);
    RUN_TEST(test_manual_memory_edits_are_kept_independently_even_after_round_trip);
    RUN_TEST(test_busy_restore_retries_and_reentry_keeps_original_snapshot);
    RUN_TEST(test_keep_cancel_failed_setup_and_boot_have_no_undo);
    return UNITY_END();
}
