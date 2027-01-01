#pragma once
#include <cstdint>

namespace openosc::plot::cvbs_colour {
// SECAM's FM discriminator retains two extra fractional bits and negative Q.
// One packed quadrature load supplies both products; no calls or stack traffic
// inside the ARM loop. Arithmetic shifts preserve the original Q7 rounding.
inline void mixFmLine(const int16_t *samples,unsigned count,const uint32_t *table,
                      int16_t *u,int16_t *v,uint32_t step) {
    if(!count)return;
    uint32_t phase=0;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    int sample,re,im;uint32_t carrier;
    asm volatile(
        "1:\n\tldrsh %[sample], [%[samples]], #2\n\t"
        "ubfx %[carrier], %[phase], #22, #9\n\t"
        "ldr %[carrier], [%[table], %[carrier], lsl #2]\n\t"
        "cmp %[phase], #0\n\tit mi\n\trsbmi %[sample], %[sample], #0\n\t"
        "add %[phase], %[phase], %[step]\n\t"
        "smulbb %[re], %[carrier], %[sample]\n\t"
        "smultb %[im], %[carrier], %[sample]\n\t"
        "rsb %[im], %[im], #0\n\tasr %[re], %[re], #7\n\tasr %[im], %[im], #7\n\t"
        "strh %[re], [%[u]], #2\n\tstrh %[im], [%[v]], #2\n\t"
        "subs %[count], %[count], #1\n\tbne 1b"
        : [samples]"+&r"(samples),[count]"+&r"(count),[u]"+&r"(u),[v]"+&r"(v),
          [phase]"+&r"(phase),[sample]"=&r"(sample),[re]"=&r"(re),[im]"=&r"(im),[carrier]"=&r"(carrier)
        : [table]"r"(table),[step]"r"(step) : "memory","cc");
#else
    for(unsigned i=0;i<count;++i,phase+=step) {
        const uint32_t q=table[(phase>>22)&511];
        const int sample=phase>>31 ? -int(samples[i]) : int(samples[i]);
        u[i]=int16_t((sample*int16_t(q))>>7);
        v[i]=int16_t((-sample*int16_t(q>>16))>>7);
    }
#endif
}
// Input is signed ADC data in CPU-only scratch. A Q14 carrier and division by
// 512 produce signed Q5 mixed samples, exactly as in the scalar decoder.
// Folding the upper half-cycle into the input sign preserves truncation towards
// zero. vMask is either zero or -1, selected once per source line for PAL V.
inline void mixLine(const int16_t *samples,unsigned count,const uint32_t *table,
                    int16_t *u,int16_t *v,uint32_t phase,uint32_t step,int vMask) {
    if(!count)return;
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    const auto *end=samples+count;
    int sample,re,im;uint32_t index,carrier;
    asm volatile(
        "1:\n\t"
        "ldrsh %[sample], [%[samples]], #2\n\t"
        "ubfx %[index], %[phase], #22, #9\n\t"
        "ldr %[carrier], [%[table], %[index], lsl #2]\n\t"
        "cmp %[phase], #0\n\tit mi\n\trsbmi %[sample], %[sample], #0\n\t"
        "add %[phase], %[phase], %[step]\n\t"
        "smulbb %[re], %[carrier], %[sample]\n\t"
        "smultb %[im], %[carrier], %[sample]\n\t"
        "asr %[index], %[re], #31\n\t"
        "add %[re], %[re], %[index], lsr #23\n\t"
        "asr %[re], %[re], #9\n\t"
        "asr %[index], %[im], #31\n\t"
        "add %[im], %[im], %[index], lsr #23\n\t"
        "asr %[im], %[im], #9\n\t"
        "eor %[im], %[im], %[vMask]\n\t"
        "sub %[im], %[im], %[vMask]\n\t"
        "strh %[re], [%[u]], #2\n\t"
        "strh %[im], [%[v]], #2\n\t"
        "cmp %[samples], %[end]\n\tbne 1b\n\t"
        : [samples]"+&r"(samples),[u]"+&r"(u),[v]"+&r"(v),[phase]"+&r"(phase),
          [sample]"=&r"(sample),[re]"=&r"(re),[im]"=&r"(im),
          [index]"=&r"(index),[carrier]"=&r"(carrier)
        : [table]"r"(table),[step]"r"(step),[vMask]"r"(vMask),[end]"r"(end)
        : "memory","cc");
#else
    for(unsigned j=0;j<count;++j,phase+=step) {
        const uint32_t carrier=table[(phase>>22)&511];
        const int value=(phase>>31) ? -int(samples[j]) : samples[j];
        u[j]=int16_t(value*int16_t(carrier)/512);
        const int im=value*int16_t(carrier>>16)/512;
        v[j]=int16_t((im^vMask)-vMask);
    }
#endif
}
}
