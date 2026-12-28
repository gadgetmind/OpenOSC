#pragma once
#include "openosc/acquisition/request.hpp"

namespace openosc {
// The two acquisition-menu settings borrowed by CVBS Enable/Apply. Cancelling setup does
// not arm this. A session-only undo: booting into a saved CVBS view has no previous values.
class CvbsMemory {
public:
    static void recommend(ScopeRequest &request) {
        request.recordPoints = 524288;
        request.longerRecord = true; // More capture time, not a higher sample rate.
    }
    void remember(const ScopeRequest &before, const ScopeRequest &applied) {
        if (pending()) return; // A re-entry while restoration was busy keeps the original undo.
        points_ = before.recordPoints;
        longer_ = before.longerRecord;
        appliedPoints_ = applied.recordPoints;
        appliedLonger_ = applied.longerRecord;
        restorePoints_ = points_ != appliedPoints_;
        restoreLonger_ = longer_ != appliedLonger_;
    }
    bool pending() const { return restorePoints_ || restoreLonger_; }
    // A later edit takes ownership of that setting, even if it is subsequently changed back.
    void observe(const ScopeRequest &current) {
        if (current.recordPoints != appliedPoints_) restorePoints_ = false;
        if (current.longerRecord != appliedLonger_) restoreLonger_ = false;
    }
    template<class Apply> bool restore(const ScopeRequest &current, Apply apply) {
        observe(current);
        if (!pending()) return true;
        auto next = current;
        if (restorePoints_) next.recordPoints = points_;
        if (restoreLonger_) next.longerRecord = longer_;
        if (!apply(next)) return false; // A host may own the record: retry without losing the undo.
        restorePoints_ = restoreLonger_ = false;
        return true;
    }
private:
    uint32_t points_ = 0, appliedPoints_ = 0;
    bool longer_ = false, appliedLonger_ = false, restorePoints_ = false, restoreLonger_ = false;
};
} // namespace openosc
