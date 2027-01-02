#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include "openosc/acquisition/video_scratch.hpp"
namespace openosc::plot::cvbs_comb {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
// All four bases and the index stay in registers. Only input/output/history
// accesses occur inside the loop; the ABI save/restore is outside it.
__attribute__((naked,noinline))
inline void combineRow(int16_t *,int16_t *,const int16_t *,int8_t *) {
    asm volatile(
        "push {r4-r11, lr}\n"
        "movs r4, #0\n"
        "1:\n"
        "ldr r7, [r0, r4, lsl #2]\n"
        "sxth r8, r7\n"
        "add r8, r8, r7, asr #16\n"
        "add r8, r8, #32\n"
        "ssat r7, #8, r8, asr #6\n"
        "ldrsb r8, [r3, r4]\n"
        "strb r7, [r3, r4]\n"
        "sub r8, r7, r8\n"
        "add r8, r8, #1\n"
        "add r12, r0, r4, lsl #1\n"
        "ldrsh r5, [r12, #512]\n"
        "ldrsh r6, [r12, #768]\n"
        "cmp r8, #2\n"
        "bhi 2f\n"
        "cmp r4, #126\n"
        "bhs 2f\n"
        "ldrsh r7, [r12, #516]\n"
        "ldrsh r8, [r12, #772]\n"
        "sub r7, r5, r7\n"
        "sub r8, r6, r8\n"
        "cmp r7, #0\n"
        "it lt\n"
        "rsblt r7, r7, #0\n"
        "cmp r8, #0\n"
        "it lt\n"
        "rsblt r8, r8, #0\n"
        "add r7, r7, r8\n"
        "cmp r7, #64\n"
        "blt 2f\n"
        "ldr r7, [r2, r4, lsl #2]\n"
        "sxth r8, r7\n"
        "asr r9, r7, #16\n"
        "add r10, r5, r8\n"
        "add r11, r6, r9\n"
        "sub r8, r5, r8\n"
        "sub r9, r6, r9\n"
        "cmp r8, #0\n"
        "it lt\n"
        "rsblt r8, r8, #0\n"
        "cmp r9, #0\n"
        "it lt\n"
        "rsblt r9, r9, #0\n"
        "add lr, r8, r9\n"
        "eor r7, r10, r10, asr #31\n"
        "sub r7, r7, r10, asr #31\n"
        "eor r8, r11, r11, asr #31\n"
        "sub r8, r8, r11, asr #31\n"
        "add r7, r7, r8\n"
        "cmp lr, r7, lsl #1\n"
        "ble 2f\n"
        "ldr r7, [r1, r4, lsl #2]\n"
        "sxth r8, r7\n"
        "asr r9, r7, #16\n"
        "sub r8, r5, r8\n"
        "sub r9, r6, r9\n"
        "cmp r8, #0\n"
        "it lt\n"
        "rsblt r8, r8, #0\n"
        "cmp r9, #0\n"
        "it lt\n"
        "rsblt r9, r9, #0\n"
        "add r7, r8, r9\n"
        "add lr, lr, lr, lsl #1\n"
        "cmp lr, r7, lsl #2\n"
        "ble 2f\n"
        "add r10, r10, r10, lsr #31\n"
        "add r11, r11, r11, lsr #31\n"
        "asr r10, r10, #1\n"
        "asr r11, r11, #1\n"
        "strh r10, [r12, #512]\n"
        "strh r11, [r12, #768]\n"
        "2:\n"
        "uxth r7, r5\n"
        "orr r7, r7, r6, lsl #16\n"
        "str r7, [r1, r4, lsl #2]\n"
        "adds r4, r4, #1\n"
        "cmp r4, #128\n"
        "bne 1b\n"
        "pop {r4-r11, pc}\n");
}
#else
__attribute__((noinline,optimize("O3")))
inline void combineRow(int16_t *row,int16_t *old,const int16_t *near,int8_t *ys) {
    for(unsigned x=0;x<128;++x) {
        const int y=std::clamp((int(row[2*x])+row[2*x+1]+32)>>6,-128,127);
        const int u=row[256+x],v=row[384+x];
        const int pu=near[2*x],pv=near[2*x+1];
        const int difference=std::abs(u-pu)+std::abs(v-pv);
        if(std::abs(y-int(ys[x]))<2 &&
            x<126 && std::abs(u-int(row[258+x]))+std::abs(v-int(row[386+x]))>=64 &&
            difference>2*(std::abs(u+pu)+std::abs(v+pv)) &&
            4*(std::abs(u-old[2*x])+std::abs(v-old[2*x+1]))<3*difference) {
            row[256+x]=int16_t((u+pu)/2);row[384+x]=int16_t((v+pv)/2);
        }
        old[2*x]=int16_t(u);old[2*x+1]=int16_t(v);ys[x]=int8_t(y);
    }
}
#endif
// Each mixer array has 2048 samples. When the complete line fits in 1536,
// retain two 256-halfword UV rows in each unused tail. Other modes/rates may
// use every sample: prepare()/invalidate() must reset this history each time.
constexpr unsigned MixLimit=1536;
struct History {
    uint32_t previous=0;
    unsigned slot=0,count=0;
    void reset() { previous=0;slot=count=0; }
    __attribute__((noinline,optimize("O3")))
    void process(int16_t *row,unsigned width,uint32_t start,unsigned period,bool ntsc,
                 scope::VideoMixScratch &mix,int8_t luma[2][128]) {
        if(width!=256 || period>MixLimit || !period) {reset();return;}
        const unsigned lag=ntsc ? 1 : 2, mask=2*lag-1;
        if(!previous || start<=previous || start-previous+2<period || start-previous>period+2)
            slot=count=0;
        auto history=[&](unsigned index) {
            return (index<2 ? mix.u : mix.v)+MixLimit+(index&1)*256;
        };
        auto *old=history(slot);const auto *near=history((slot+lag)&mask);
        auto *ys=luma[slot&(lag-1)];
        if(count>=2*lag)combineRow(row,old,near,ys);
        else for(unsigned x=0;x<128;++x) {
            const int y=std::clamp((int(row[2*x])+row[2*x+1]+32)>>6,-128,127);
            old[2*x]=row[256+x];old[2*x+1]=row[384+x];ys[x]=int8_t(y);
        }
        slot=(slot+1)&mask;count=std::min(count+1,2*lag);previous=start;
    }
};
static_assert(sizeof(History)==12);
static_assert(MixLimit+2*256==2048);
}
