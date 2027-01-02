#pragma once
#include <cstdint>

namespace openosc::plot::cvbs_colour {
// A source line contributes at most 256 Q8 vertical units. Signed halfword
// multiplies therefore cover both the decoded YUV values and the positive
// weight. The 512 components and their sums are in aligned CPU-only DTCM.
template<bool Add> inline void accumulateArea(const int16_t *line,int32_t *sum,int weight) {
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
    const auto *end=sum+512;
    uint32_t pair;int a,b;
#define CVBS_AREA_PAIR_INIT \
    "ldr %[pair], [%[line]], #4\n\t" \
    "smulbb %[a], %[pair], %[weight]\n\t" \
    "smultb %[b], %[pair], %[weight]\n\t" \
    "strd %[a], %[b], [%[sum]], #8\n\t"
#define CVBS_AREA_PAIR_ADD \
    "ldr %[pair], [%[line]], #4\n\t" \
    "ldrd %[a], %[b], [%[sum]]\n\t" \
    "smlabb %[a], %[pair], %[weight], %[a]\n\t" \
    "smlatb %[b], %[pair], %[weight], %[b]\n\t" \
    "strd %[a], %[b], [%[sum]], #8\n\t"
#define CVBS_AREA_BODY(PAIR) \
    asm volatile("1:\n\t" PAIR PAIR "cmp %[sum], %[end]\n\tbne 1b\n\t" \
        : [line]"+&r"(line),[sum]"+&r"(sum),[pair]"=&r"(pair),[a]"=&r"(a),[b]"=&r"(b) \
        : [weight]"r"(weight),[end]"r"(end) : "memory","cc")
    if constexpr(Add) {CVBS_AREA_BODY(CVBS_AREA_PAIR_ADD);}
    else {CVBS_AREA_BODY(CVBS_AREA_PAIR_INIT);}
#undef CVBS_AREA_PAIR_INIT
#undef CVBS_AREA_PAIR_ADD
#undef CVBS_AREA_BODY
#else
    for(unsigned x=0;x<512;++x) {
        if constexpr(Add)sum[x]+=line[x]*weight;
        else sum[x]=line[x]*weight;
    }
#endif
}
}
