#pragma once
#include <algorithm>
#include <cstdint>

namespace openosc::plot::cvbs_colour {
// Track electrical blank/sync references, never picture content. Initial lock
// and explicit setup changes calibrate immediately; drift takes several seconds.
// Repainting HOLD must not repeatedly advance an automatic level adjustment.
struct LevelTracker {
    float black=0, span=0;
    uint64_t sampledAt=0;
    uint32_t sequence=0;
    uint8_t profile=0;

    bool due(uint8_t key, uint32_t seq, uint64_t now, bool live) const {
        if (span<=0 || profile!=key) return true;
        return live && seq!=sequence && now>sampledAt && now-sampledAt>=250000;
    }
    void observe(float nextBlack, float nextSpan, uint8_t key, uint32_t seq, uint64_t now) {
        if (span<=0 || profile!=key) {
            black=nextBlack; span=nextSpan;
        } else {
            // Eight-second time constant; cap elapsed time so a long pause does
            // not turn the first new record into an abrupt correction.
            const float seconds=float(std::min<uint64_t>(now-sampledAt,500000))*1e-6f;
            const float alpha=seconds/(8.f+seconds);
            const float blackLimit=span*(2.f/255)*seconds;
            const float spanLimit=span*.02f*seconds;
            black+=std::clamp((nextBlack-black)*alpha,-blackLimit,blackLimit);
            span+=std::clamp((nextSpan-span)*alpha,-spanLimit,spanLimit);
        }
        sampledAt=now; sequence=seq; profile=key;
    }
};
}
