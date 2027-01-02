#pragma once
#include "openosc/acquisition/frame.hpp"
#include "openosc/acquisition/video_scratch.hpp"
namespace openosc::plot::cvbs_secam {
// Experimental line-ident SECAM. No capture ownership or persistent frame store.
void bind(scope::VideoLineScratch *,scope::VideoMixScratch *);
void invalidate();
bool prepare(const scope::FrameView &,scope::Channel,const uint32_t *,unsigned,bool live,unsigned first,unsigned extent);
void boundaries(const uint32_t *,unsigned);
int black();
int span();
bool row(const scope::FrameView &,uint32_t,int16_t *linear,uint16_t *rgb,unsigned width,bool fast=false);
}
