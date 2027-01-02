#pragma once
#include <cstdint>

namespace openosc::plot {
// Stack-local to one decode. Check only at row boundaries, never per pixel;
// preserve a companion service window but retry before the whole decode ends.
class CvbsCheckpoint {
public:
    static constexpr uint32_t IntervalMs=4;
    explicit CvbsCheckpoint(uint32_t now) : last_(now-IntervalMs) {}
    bool due(uint32_t now) {
        if(uint32_t(now-last_)<IntervalMs) return false;
        last_=now;
        return true;
    }
private:
    uint32_t last_;
};
}
