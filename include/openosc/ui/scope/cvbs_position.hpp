#pragma once
#include <algorithm>
#include <cstdint>
#include "openosc/platform/input.hpp"

namespace openosc::plot::cvbs_poc {
// Horizontal units are 0.1 us; vertical units are source field lines.
// Positive offsets move the picture right/down (sample earlier).
struct Position {
    int horizontal=0, vertical=0;
    bool keys(uint32_t events, uint32_t held) {
        const auto before=*this;
        const auto axis=[&](int &value,uint32_t negative,uint32_t positive) {
            if(!(events&(negative|positive)))return;
            const auto down=events|held;
            if((down&(negative|positive))==(negative|positive))value=0;
            else value=std::clamp(value+((events&positive)?1:-1),-32,32);
        };
        axis(horizontal,Keypad::Left,Keypad::Right);
        axis(vertical,Keypad::Up,Keypad::Down);
        return horizontal!=before.horizontal || vertical!=before.vertical;
    }
};
// Keep an axis centred until both strokes of its reset chord have ended.
// A fresh press starts another adjustment; repeats from the remaining held
// key after releasing its partner must not undo the reset.
struct PositionKeys {
    uint32_t reset=0;
    void apply(Position &p,uint32_t events,uint32_t held,uint32_t repeated) {
        for(auto pair : {uint32_t(Keypad::Left|Keypad::Right),uint32_t(Keypad::Up|Keypad::Down)}) {
            if(events & ~repeated & pair)reset&=~pair;
            if(((events|held)&pair)==pair)reset|=pair;
            if(reset&pair) {
                if(pair&Keypad::Left)p.horizontal=0; else p.vertical=0;
                events&=~pair;
            }
        }
        p.keys(events,held);
    }
};
struct HorizontalWindow {
    unsigned firstNs,spanNs;
    int limit;
};
// Centred crops, retaining the existing widths. Nominal apertures from
// BT.1700/SMPTE170M and CCIR 624-2: see docs/CVBS_POSITION.md.
// Bound trims to the safe active aperture, including the filter halo. No
// adjustment can sample the next line or bring sync/burst into the picture.
constexpr HorizontalWindow horizontalWindow(unsigned raster) {
    return raster==405 ? HorizontalWindow{16760,80000,5} :
           raster==819 ? HorizontalWindow{9070,38000,6} :
           raster==525 ? HorizontalWindow{10630,50000,14} :
                         HorizontalWindow{11500,50000,10};
}
inline unsigned horizontalFirstNs(unsigned raster, int position) {
    const auto w=horizontalWindow(raster);
    return unsigned(int(w.firstNs)-100*std::clamp(position,-w.limit,w.limit));
}
}
