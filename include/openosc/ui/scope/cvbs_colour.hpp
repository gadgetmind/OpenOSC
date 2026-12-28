#pragma once
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_scratch.hpp"
namespace openosc::plot::cvbs_colour {
// Scratch is shared by successive lines; never owns or changes capture memory.
// PAL / NTSC-M burst encoding at 12..30 MSa/s, including whole-line 288p/240p.
// Scan timing is reported separately. Other encodings remain Unknown.
enum class System : uint8_t { Unknown, Pal, Ntsc };
void bind(scope::VideoLineScratch *,scope::VideoMixScratch *);
void invalidate();
void source(scope::Channel channel);
void system(System preference);
// Burst identification also runs with rendering Off; that only reads short windows.
// Raster is the selected 625/525 timing family, or zero to try both on a partial record.
System prepare(const scope::FrameView &, const uint32_t *lines, unsigned count,
               uint16_t raster, bool render);
bool row(const scope::FrameView &, uint32_t start, uint16_t *dest, unsigned width, bool fast);
}
