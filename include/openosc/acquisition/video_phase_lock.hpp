#pragma once
#include "openosc/acquisition/trigger_holdoff.hpp"
#include <cstdint>

namespace openosc::scope {
// A prediction from a measured V boundary, not a claim that the next record is
// locked. The decoder must verify every record. No frame buffer or per-sample
// work; copied into the gate before DMA starts, so its ISR reads immutable state.
class VideoPhaseLock {
public:
    using Stamp = TriggerHoldoff::Stamp;
    static constexpr uint32_t MaximumAgeMs = 1000;
    void clear() { *this = {}; }
    uint32_t periodNs() const { return periodNs_; }
    uint8_t kind() const { return kind_; }
    void observe(Stamp anchor, int64_t boundaryNs, uint32_t periodNs, uint8_t field, uint8_t kind) {
        if (!anchor.clockHz || periodNs < 15000000 || periodNs > 21000000 || field > 2 || kind > 2) {
            clear(); return;
        }
        anchor_ = anchor; boundaryNs_ = boundaryNs; periodNs_ = periodNs;
        field_ = field; kind_ = kind;
    }
    // Enough settled prehistory must already exist when called. Schedule no
    // more than two field periods ahead. Unknown scan uses either phase until
    // a complete V interval establishes interlace/progressive evidence.
    bool next(Stamp now, uint8_t wanted, uint64_t &waitNs) const {
        waitNs = 0;
        const uint32_t ms = now.milliseconds - anchor_.milliseconds;
        if (!periodNs_ || wanted > 2 || now.clockHz != anchor_.clockHz || ms > MaximumAgeMs) return false;
        const uint64_t elapsed = TriggerHoldoff::elapsed(anchor_, now);
        // A reset/stopped DWT is not a wrapped running clock. Reject inconsistent
        // clocks, allowing the two millisecond boundaries around our snapshots.
        const uint64_t coarse = uint64_t(ms)*1000000;
        if (elapsed > coarse+2000000 || coarse > elapsed+2000000) return false;
        const int64_t since = int64_t(elapsed)-boundaryNs_;
        if (since < 0 || since > int64_t(MaximumAgeMs)*1000000) return false;
        uint32_t fields = uint32_t(since/periodNs_)+1;
        if (kind_ == 1 && wanted && field_) {
            const uint8_t nextField = uint8_t((field_-1+(fields&1))%2+1);
            if (nextField != wanted) ++fields;
        }
        waitNs = uint64_t(fields)*periodNs_-uint64_t(since);
        return waitNs && waitNs <= uint64_t(periodNs_)*2;
    }
private:
    Stamp anchor_{};
    int64_t boundaryNs_ = 0;
    uint32_t periodNs_ = 0;
    uint8_t field_ = 0, kind_ = 0;
};
} // namespace openosc::scope
