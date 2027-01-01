#pragma once
#include "openosc/acquisition/request.hpp"
#include "openosc/settings/run_mode.hpp"

namespace openosc {
// Chosen when opening/applying setup, never in the decoder's hot path. This does
// not select a CPU clock. Unknown profiles keep the longer-record recommendation.
struct CvbsAcquisition {
    bool invertedAdc = false;
    static constexpr CvbsAcquisition forRunMode(uint32_t mode) {
        return {mode < RunModeCount && RunModes[mode].coreHz == 360000000 &&
                RunModes[mode].maximumSampleRate() == 90000000};
    }
    constexpr uint64_t timebaseNs() const { return 500000; }
    void apply(ScopeRequest &request) const {
        request.timebaseNs = timebaseNs();
        request.recordPoints = 524288;
        request.longerRecord = true;
    }
};
} // namespace openosc
