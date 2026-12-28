#pragma once
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_scratch.hpp"
#include "openosc/ui/scope/cvbs_colour.hpp"
namespace openosc::plot::cvbs_poc {
constexpr unsigned Width = 256, Height = 144;
// Timing, separate from colour-system identification. measured means H is known;
// fieldMilliHz/rasterLines stay zero without two usable V boundaries. Raster is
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
// Session-only colour choice; reboot defaults to Fast.
enum class ColourMode : uint8_t { Off, High, Fast };
ColourMode colourMode();
void colourMode(ColourMode mode);
bool colourActive();
bool decode(const scope::FrameView &frame, uint8_t *storage, size_t size, scope::VideoLineScratch *line=nullptr, scope::VideoMixScratch *mix=nullptr);
const uint8_t *pixels();
bool valid();
void reset();
void source(scope::Channel channel);
void system(cvbs_colour::System preference);
}
