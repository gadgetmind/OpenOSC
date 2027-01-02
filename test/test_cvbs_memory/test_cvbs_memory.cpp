#include "openosc/application/cvbs_memory.hpp"
#include "openosc/acquisition/cvbs_setup.hpp"
#include "openosc/application/plugin_capture.hpp"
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
    CvbsAcquisition{}.apply(current);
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
        CvbsAcquisition{}.apply(current);
        memory.remember(before, current);
        if (editDepth) current.recordPoints = 262144;
        else current.longerRecord = false;
        memory.observe(current);
        // The user then chooses the CVBS value again: it is still their edit, not ours to undo.
        CvbsAcquisition{}.apply(current);
        memory.observe(current);
        memory.restore(current, [&](const ScopeRequest &next) { current = next; return true; });
        TEST_ASSERT_EQUAL_UINT32(editDepth ? 524288 : before.recordPoints, current.recordPoints);
        TEST_ASSERT_EQUAL(!editDepth, current.longerRecord);
    }
}

void test_busy_restore_retries_and_reentry_keeps_original_snapshot() {
    auto before = previous(), current = before;
    CvbsMemory memory;
    CvbsAcquisition{}.apply(current);
    memory.remember(before, current);
    TEST_ASSERT_FALSE(memory.restore(current, [](const ScopeRequest &) { return false; }));
    TEST_ASSERT_TRUE(memory.pending());
    TEST_ASSERT_EQUAL_UINT32(524288, current.recordPoints);
    memory.remember(current, current); // Re-enter before the blocked restore has completed.
    TEST_ASSERT_TRUE(memory.restore(current, [&](const ScopeRequest &next) { current = next; return true; }));
    TEST_ASSERT_EQUAL_UINT32(before.recordPoints,current.recordPoints);
    TEST_ASSERT_EQUAL(before.longerRecord,current.longerRecord);
    TEST_ASSERT_FALSE(memory.pending());
}

void test_keep_cancel_failed_setup_and_boot_have_no_undo() {
    CvbsMemory memory;
    auto current = previous();
    unsigned applied = 0;
    // Only a successfully applied recommendation calls remember().
    CvbsAcquisition{}.apply(current);
    TEST_ASSERT_TRUE(memory.restore(current, [&](const ScopeRequest &) { ++applied; return true; }));
    TEST_ASSERT_EQUAL_UINT32(0, applied);
    TEST_ASSERT_EQUAL_UINT32(524288, current.recordPoints);
    memory.remember(current, current); // Already recommended: no restart needed on exit.
    TEST_ASSERT_FALSE(memory.pending());
}

void test_reapply_different_profiles_preserves_original_memory() {
    for (bool originalPolicy : {false,true}) {
        auto initial=previous(); initial.longerRecord=originalPolicy;
        auto current=initial;
        CvbsMemory memory;
        // Include a round trip, and a reapply while a previous restore is busy.
        for (bool higher : {false,true,false,true}) {
            const auto before=current;
            auto transaction=memory;
            CvbsAcquisition{higher}.apply(current);
            memory.observe(current); // applyScope's normal edit observer.
            transaction.remember(before,current);
            memory=transaction;
        }
        TEST_ASSERT_FALSE(memory.restore(current,[](const ScopeRequest &) { return false; }));
        TEST_ASSERT_TRUE(memory.restore(current,[&](const ScopeRequest &next) { current=next; return true; }));
        TEST_ASSERT_EQUAL_UINT32(initial.recordPoints,current.recordPoints);
        TEST_ASSERT_EQUAL(initial.longerRecord,current.longerRecord);
        TEST_ASSERT_EQUAL_UINT64(500000,current.timebaseNs); // Only deep settings are borrowed.
    }
}

void test_reapply_after_manual_edit_borrows_the_new_value() {
    const auto initial=previous(); auto current=initial;
    CvbsMemory memory;
    CvbsAcquisition{}.apply(current); memory.remember(initial,current);
    current.recordPoints=262144; memory.observe(current);
    const auto before=current;
    auto transaction=memory;
    CvbsAcquisition{true}.apply(current); memory.observe(current);
    transaction.remember(before,current); memory=transaction;
    memory.restore(current,[&](const ScopeRequest &next) { current=next; return true; });
    TEST_ASSERT_EQUAL_UINT32(262144,current.recordPoints);
    TEST_ASSERT_EQUAL(initial.longerRecord,current.longerRecord);
}

void test_profile_uses_actual_run_mode_and_explicit_policy() {
    for (uint32_t mode=0;mode<=RunModeCount;++mode) {
        auto request=previous();
        const bool higher=mode<RunModeCount && RunModes[mode].coreHz==360000000;
        const auto profile=CvbsAcquisition::forRunMode(mode);
        request.longerRecord=false; // Never rely on another firmware's saved policy.
        profile.apply(request);
        TEST_ASSERT_EQUAL_UINT32(524288,request.recordPoints);
        TEST_ASSERT_TRUE(request.longerRecord);
        TEST_ASSERT_EQUAL(higher,profile.invertedAdc);
        TEST_ASSERT_EQUAL_UINT64(500000,request.timebaseNs);
    }
}

void test_plugin_preset_is_a_nested_memory_loan() {
    for (bool edited : {false,true}) {
        auto original=previous(), current=original;
        CvbsMemory memory;
        CvbsAcquisition{}.apply(current);
        memory.remember(original,current);
        PluginCapture plugin;
        plugin.before=current;
        current=PluginCapture::with(PluginCapture::Preset::Stream,current,0);
        plugin.set=current;
        if (edited) current.recordPoints=262144;
        memory.observe(plugin.restored(current));
        current=plugin.restored(current);
        TEST_ASSERT_TRUE(memory.restore(current,[&](const ScopeRequest &next) { current=next; return true; }));
        TEST_ASSERT_EQUAL_UINT32(edited ? 262144 : original.recordPoints,current.recordPoints);
        TEST_ASSERT_EQUAL(original.longerRecord,current.longerRecord);
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_plugin_preset_is_a_nested_memory_loan);
    RUN_TEST(test_recommendation_restores_memory_without_reverting_other_edits);
    RUN_TEST(test_manual_memory_edits_are_kept_independently_even_after_round_trip);
    RUN_TEST(test_busy_restore_retries_and_reentry_keeps_original_snapshot);
    RUN_TEST(test_keep_cancel_failed_setup_and_boot_have_no_undo);
    RUN_TEST(test_reapply_different_profiles_preserves_original_memory);
    RUN_TEST(test_reapply_after_manual_edit_borrows_the_new_value);
    RUN_TEST(test_profile_uses_actual_run_mode_and_explicit_policy);
    return UNITY_END();
}
