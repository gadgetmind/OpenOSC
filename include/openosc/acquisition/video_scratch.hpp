#pragma once
#include <cstdint>
namespace openosc::scope {
// CPU-only scratch overlaid on FFT's two transient 8-KiB buffers. Video and
// FFT/Eye are exclusive projections; neither capture nor DMA borrows this RAM.
// One active polyphase FIR bank fits inside the already reserved 8 KiB union.
// Rebuilt from prototype coefficients only when the mode/profile changes.
// Threshold histogram and sync positions are used in successive phases.
// This borrows Spectrum amplitude storage only while CVBS is the active view.
struct VideoSyncScratch { uint32_t words[832]; };
struct VideoPhaseFilters { int16_t y[8][26],uv[8][26]; };
struct VideoLineScratch {
    int16_t samples[2048];
    // Half a carrier cycle: cosine in the low halfword, sine in the high.
    // The other half negates both. One aligned load feeds both DSP multiplies,
    // using the same 2 KiB as the former full-cycle sine table.
    uint32_t quadrature[512];
    int16_t luma[25],chroma[25],fastLuma[25],fastChroma[25];
    uint16_t columns[256];
    union { VideoPhaseFilters phase; int16_t secamChroma[256]; };
    // UHQ classifier only; fits the existing FFT union's spare bytes.
    int8_t combLuma[2][128];
};
struct VideoMixScratch { int16_t u[2048],v[2048]; };
// HQ's retained source row and weighted output row borrow the FFT window.
// Both are CPU-only and initialized before use. Invalidate windowCount when
// entering video so Spectrum regenerates weights before its next transform.
struct VideoRowArea { int32_t low,high;uint16_t first,last; };
struct VideoAreaScratch {
    int16_t line[512]; int32_t sum[512];
    int32_t centres[832]; VideoRowArea rows[144];
};
static_assert(sizeof(VideoLineScratch)<=8192 && sizeof(VideoMixScratch)==8192);
static_assert(sizeof(VideoAreaScratch)<=8192);
}
