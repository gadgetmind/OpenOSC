#pragma once
#include <cstdint>
namespace openosc::plot::cvbs_mono {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
// Fixed 256-pixel output: Q8 position advances by span exactly, so no divider,
// remainder branch or loop-state spill is needed. Fourth argument packs span
// above the initial position. Input is the CPU-only, padded signed-ADC line.
__attribute__((naked,noinline))
inline void row256(const int16_t *,uint8_t *,const uint8_t *,uint32_t) {
    asm volatile(
        "push {r4-r11, lr}\n"
        "uxth r4, r3\n"
        "lsr r5, r3, #16\n"
        "add r6, r1, #256\n"
        "mov r10, #85\n"
        "1:\n"
        "lsr r7, r4, #8\n"
        "add r7, r0, r7, lsl #1\n"
        "uxtb r8, r4\n"
        "mul r11, r8, r10\n"
        "rsb r9, r11, #21760\n"
        "rsb r12, r8, #22016\n"
        "orr r9, r9, r12, lsl #16\n"
        "ldr r12, [r7, #-2]\n"
        "mov lr, #32768\n"
        "smlad lr, r12, r9, lr\n"
        "add r9, r8, #21760\n"
        "orr r9, r9, r11, lsl #16\n"
        "ldr r12, [r7, #2]\n"
        "smlad lr, r12, r9, lr\n"
        "asr lr, lr, #16\n"
        "add lr, lr, #128\n"
        "ldrb r7, [r2, lr]\n"
        "strb r7, [r1], #1\n"
        "add r4, r4, r5\n"
        "cmp r1, r6\n"
        "bne 1b\n"
        "pop {r4-r11, pc}\n");
}
#endif
inline int sample(const int16_t *s,int f) {
    return (s[-1]*85*(256-f)+s[0]*(22016-f)+s[1]*(21760+f)+s[2]*85*f+32768)>>16;
}
__attribute__((noinline,optimize("O3")))
inline void resample(const int16_t *samples,uint8_t *dest,const uint8_t *levels,
                     unsigned span,unsigned width,int fraction) {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    if(width==256) {row256(samples,dest,levels,(span<<16)|unsigned(5*256+fraction));return;}
#endif
    unsigned pos=5*256+fraction,error=0;
    const unsigned step=span*256/width,remainder=span*256%width;
    for(unsigned x=0;x<width;++x) {
        dest[x]=levels[unsigned(sample(samples+(pos>>8),int(pos&255))+128)];
        pos+=step;error+=remainder;
        if(error>=width) {error-=width;++pos;}
    }
}
}
