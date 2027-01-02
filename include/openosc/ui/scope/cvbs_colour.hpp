#pragma once
#include "openosc/ui/scope/cvbs_system.hpp"
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_scratch.hpp"
namespace openosc::plot::cvbs_colour {
// Scratch is shared by successive lines; never owns or changes capture memory.
// PAL-N here denotes the 3.582056-MHz combination-N variant (Argentina).
// Profile level conversion, used by mono acquisition too; no per-pixel dispatch.
void levels(System system, uint16_t raster, int blank, int tip, int &black, int &white);
uint16_t raster(System system);
void bind(scope::VideoLineScratch *,scope::VideoMixScratch *);
void invalidate();
void source(scope::Channel channel);
void system(System preference);
// One shared bank/ring reader for all colour systems; hot samples land in DTCM.
bool readSamples(const scope::FrameView &,scope::Channel,uint32_t,unsigned,int16_t *);
// Burst identification also runs with rendering Off; that only reads short windows.
// Raster is the selected 625/525 timing family, or zero to try both on a partial record.
System prepare(const scope::FrameView &, const uint32_t *lines, unsigned count,
               uint16_t raster, bool render, bool live=true, uint32_t first=0, uint32_t extent=0);
bool row(const scope::FrameView &, uint32_t start, uint16_t *dest, unsigned width, bool fast, int fraction=0,bool finalLine=false);
// HQ averages signed components before clipping; Fast writes RGB directly.
bool rowLinear(const scope::FrameView &,uint32_t,int16_t *,unsigned,int fraction=0,bool finalLine=false);
// Current prepared format/rate permits the experimental comb scratch overlay.
bool combAvailable();
void finishRow(const int32_t *,unsigned,uint16_t *,unsigned);
bool monoFraction(const scope::FrameView &,uint32_t,uint32_t,uint8_t *,unsigned,const uint8_t *,int,bool filter=false);
}
