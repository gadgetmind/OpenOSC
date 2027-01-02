#pragma once
#include "openosc/ui/scope/cvbs_position.hpp"
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_scratch.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
namespace openosc::plot::cvbs_poc {
constexpr unsigned Width = 256, Height = 144;
// Timing, separate from colour-system identification. measured means H is known;
// fieldMilliHz/rasterLines require two usable V boundaries, or (experimental
// overlap) a previously measured interval verified against the current V phase. Raster is
// 625/525 for half-line timing, or 312/313/262/263 for whole-line console frames.
// Field is 1/2 only when preceding H sync establishes its phase; zero is unknown.
struct SignalInfo {
    uint32_t lineHz=0, fieldMilliHz=0;
    uint16_t rasterLines=0;
    uint8_t field=0;
    bool measured=false, interlaced=false, progressive=false, partial=false;
    cvbs_colour::System system=cvbs_colour::System::Unknown;
};
const SignalInfo &signalInfo();
// Readout-only hysteresis; never used to select rows or identify colour.
const SignalInfo &displayInfo();
// Session-only picture choice; reboot defaults to Colour HQ.
// Keep the legacy 0/1/2 values for stored host replay commands.
enum class ColourMode : uint8_t { Off, High, Fast, MonoHigh };
constexpr bool isMono(ColourMode mode) { return mode==ColourMode::Off || mode==ColourMode::MonoHigh; }
constexpr bool isHigh(ColourMode mode) { return mode==ColourMode::High || mode==ColourMode::MonoHigh; }
constexpr ColourMode nextMode(ColourMode mode) {
    return mode==ColourMode::Off ? ColourMode::MonoHigh :
           mode==ColourMode::MonoHigh ? ColourMode::Fast :
           mode==ColourMode::Fast ? ColourMode::High :
           ColourMode::Off;
}
ColourMode colourMode();
void colourMode(ColourMode mode);
bool colourActive();
// Full-screen geometry is session-only; changing it re-renders a held record.
void fullPicture(bool enabled);
bool fullPicture();
Position position();
void position(Position);
bool decode(const scope::FrameView &frame, uint8_t *storage, size_t size, scope::VideoLineScratch *line=nullptr, scope::VideoMixScratch *mix=nullptr, bool live=true, scope::VideoAreaScratch *area=nullptr, scope::VideoSyncScratch *sync=nullptr);
const uint8_t *pixels();
bool valid();
// Changes when settings/reset invalidate the picture, not when decoding fails.
uint32_t revision();
void reset();
void source(scope::Channel channel);
void system(cvbs_colour::System preference);
}
