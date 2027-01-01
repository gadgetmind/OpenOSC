#pragma once
#include "openosc/acquisition/frame.hpp"
#include <algorithm>
#include <cstring>

namespace openosc::plot::cvbs_samples {
// Four byte-wide DMA lanes -> consecutive signed samples in CPU scratch.
// Sixteen points per group: four aligned input word loads, eight output stores.
// No calls, spills, FP or wide arithmetic inside the ARM loop.
__attribute__((noinline)) inline void unpack16(const uint8_t *a,const uint8_t *b,const uint8_t *c,
                                              const uint8_t *d,int16_t *out,unsigned groups) {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
#define CVBS_UNPACK_PAIR(a,b) "pkhbt r8, " a ", " b ", lsl #16\n\tsxtb16 r8, r8\n\tstr r8, [%[out]], #4\n\t"
#define CVBS_UNPACK_FOUR CVBS_UNPACK_PAIR("r4","r5") CVBS_UNPACK_PAIR("r6","r7")
#define CVBS_UNPACK_SHIFT "lsr r4, r4, #8\n\tlsr r5, r5, #8\n\tlsr r6, r6, #8\n\tlsr r7, r7, #8\n\t"
    asm volatile(
        "1:\n\tldr r4, [%[a]], #4\n\tldr r5, [%[b]], #4\n\t"
        "ldr r6, [%[c]], #4\n\tldr r7, [%[d]], #4\n\t"
        CVBS_UNPACK_FOUR CVBS_UNPACK_SHIFT
        CVBS_UNPACK_FOUR CVBS_UNPACK_SHIFT
        CVBS_UNPACK_FOUR CVBS_UNPACK_SHIFT
        CVBS_UNPACK_FOUR
        "subs %[groups], %[groups], #1\n\tbne 1b"
        : [a] "+&r"(a),[b] "+&r"(b),[c] "+&r"(c),[d] "+&r"(d),[out] "+&r"(out),[groups] "+&r"(groups)
        : : "r4","r5","r6","r7","r8","cc","memory");
#undef CVBS_UNPACK_SHIFT
#undef CVBS_UNPACK_FOUR
#undef CVBS_UNPACK_PAIR
#else
    do {
        uint32_t w[4];
        std::memcpy(w,a,4); std::memcpy(w+1,b,4); std::memcpy(w+2,c,4); std::memcpy(w+3,d,4);
        for(unsigned j=0;j<4;++j) for(unsigned lane=0;lane<4;++lane) {
            const uint8_t v=uint8_t(w[lane]>>(8*j));
            *out++=int16_t(v<128 ? v : int(v)-256);
        }
        a+=4;b+=4;c+=4;d+=4;
    } while(--groups);
#endif
}

inline bool read(const scope::FrameView &frame,scope::Channel channel,uint32_t first,unsigned count,int16_t *out) {
    const auto &m=frame.metadata();
    if(!frame.valid() || unsigned(channel)>1 || !m.channels[unsigned(channel)].enabled ||
       first>m.samples || count>m.samples-first)return false;
    if(!count)return true;
    // Split history and interleaved ADC correction keep the canonical reader.
    // FourByteBanks has no interleave correction; suspect codes still use the
    // canonical neighbour repair below, including true 0x3f/0x7f signal levels.
    if(m.layout!=scope::Layout::FourByteBanks || frame.split().active() || m.interleaveMatch ||
       ((uintptr_t(frame.bank(0))|uintptr_t(frame.bank(1))|uintptr_t(frame.bank(2))|
         uintptr_t(frame.bank(3)))&3)) {
        auto cursor=frame.cursor(channel,first);
        return cursor.run(count,[&](int16_t v){*out++=v;})==count;
    }
    const uint8_t *banks[4];
    for(unsigned i=0;i<4;++i)banks[i]=reinterpret_cast<const uint8_t *>(frame.bank(i));
    uint32_t logical=m.origin+first,position=logical%m.ring;
    auto *dest=out; unsigned remaining=count;
    while(remaining) {
        unsigned n=std::min<unsigned>(remaining,m.ring-position);
        // FrameView wraps the uint32 logical origin BEFORE the ring modulo.
        if(n-1>UINT32_MAX-logical)n=UINT32_MAX-logical+1;
        unsigned head=std::min<unsigned>(n,(-position)&15u);
        for(unsigned i=0;i<head;++i) {
            const auto p=position+i; const uint8_t v=banks[p&3][p>>2];
            *dest++=int16_t(v<128 ? v : int(v)-256);
        }
        const unsigned groups=(n-head)/16;
        if(groups) {
            const unsigned offset=(position+head)/4;
            unpack16(banks[0]+offset,banks[1]+offset,banks[2]+offset,banks[3]+offset,dest,groups);
            dest+=groups*16;
        }
        for(unsigned i=head+groups*16;i<n;++i) {
            const auto p=position+i; const uint8_t v=banks[p&3][p>>2];
            *dest++=int16_t(v<128 ? v : int(v)-256);
        }
        remaining-=n;logical+=n;position+=n;
        if(!logical || position==m.ring)position=0;
    }
    // This pass is entirely over CPU scratch except rare suspect-code repair.
    for(unsigned i=0;i<count;++i)
        if(__builtin_expect(scope::AdcBusGlitch::suspect(uint8_t(out[i])),0))
            frame.signedCode(channel,first+i,out[i]);
    return true;
}
}
