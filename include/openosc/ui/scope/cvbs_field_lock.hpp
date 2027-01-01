#pragma once
#include "openosc/ui/scope/cvbs_config.hpp"
#include <cstdint>

namespace openosc::plot::cvbs_poc {
#if OPENOSC_CVBS_FIELD_LOCK
// Bounded post-capture field selection. Reuses the sync scan, not a second
// per-sample trigger search; no change to the sample planner or shared timers.
// Retain at most two unsuitable records, and never retain through loss of sync.
class FieldGate {
public:
    void reset() { *this={}; }
    bool skip(uint8_t wanted, uint8_t field, bool completePicture, bool progressive,
              bool keepPicture, uint32_t sequence, uint64_t timestamp) {
        if (!keepPicture) reset(); // HOLD must render its own record even after a deferred RUN record.
        if (seen_ && sequence==sequence_ && timestamp==timestamp_) return skipped_;
        seen_=true; sequence_=sequence; timestamp_=timestamp;
        skipped_=false;
        if (!wanted || !field || progressive || !keepPicture) { misses_=0; acceptedAt_=timestamp; return false; }
        if (field==wanted && completePicture) { misses_=0; acceptedAt_=timestamp; return false; }
        const bool expired=timestamp && acceptedAt_ &&
            (timestamp<acceptedAt_ || timestamp-acceptedAt_>=300000);
        if (misses_>=2 || expired) { misses_=0; acceptedAt_=timestamp; return false; }
        ++misses_; skipped_=true; return true;
    }
private:
    uint64_t timestamp_=0,acceptedAt_=0;
    uint32_t sequence_=0;
    uint8_t misses_=0;
    bool seen_=false,skipped_=false;
};
uint8_t preferredField();
void preferredField(uint8_t field); // 0:any, 1:first, 2:second. Session-only, HQ only.
bool fieldDeferred();
bool fieldFallback(); // The shown picture did not satisfy the preferred complete field.
#endif
}
