#pragma once
#include "openosc/ui/scope/cvbs_poc.hpp"

namespace openosc::plot::cvbs_poc {
// Display-only grace: raw SignalInfo still describes exactly the current record.
// Two partial records may retain recent measured V/scan data; the third expires
// it. Repainting a held record neither earns evidence nor consumes the grace.
class ReadoutHistory {
public:
    void clear() { *this={}; }
    void update(const SignalInfo &info, uint32_t sequence, uint64_t timestamp) {
        if (seen_ && sequence==sequence_ && timestamp==timestamp_) return;
        const bool changed=seen_ && (info.system!=shown_.system ||
            (info.lineHz>15680)!=(shown_.lineHz>15680));
        if (changed) clear();
        seen_=true; sequence_=sequence; timestamp_=timestamp;
        shown_=info;
        if (!info.partial) {
            timing_=info; partials_=0; measuredAt_=timestamp;
        } else {
            if (partials_<3) ++partials_;
            const bool recent=!timestamp || !measuredAt_ ||
                (timestamp>=measuredAt_ && timestamp-measuredAt_<=1000000);
            if (partials_<3 && timing_.fieldMilliHz && recent) {
                shown_.partial=false;
                shown_.fieldMilliHz=timing_.fieldMilliHz;
                shown_.rasterLines=timing_.rasterLines;
                shown_.interlaced=timing_.interlaced;
                shown_.progressive=timing_.progressive;
            }
        }
    }
    const SignalInfo &info() const { return shown_; }
private:
    SignalInfo shown_{},timing_{};
    uint64_t timestamp_=0,measuredAt_=0;
    uint32_t sequence_=0;
    uint8_t partials_=0;
    bool seen_=false;
};
}
