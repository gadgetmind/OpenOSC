#pragma once
#include <cstdint>

namespace openosc::plot::cvbs_colour {
// The 25-tap HQ prototype plus fractional interpolation has 26 signed taps.
// Keep the coefficient order, integer sums and rounding exactly unchanged.
// A fixed schedule avoids both tap-loop branches and GCC's full-unroll spills.
// All operands are CPU-only normal memory, including halfword-aligned samples.
// ADC <=128, mixed <=4096 and coefficient L1 <32768 keep sums within int32.
#if defined(__arm__) && defined(__ARM_FEATURE_DSP)
#define CVBS_FIR_PAIRS(M) M("0") M("4") M("8") M("12") M("16") M("20") M("24") M("28") M("32") M("36") M("40") M("44") M("48")
#define CVBS_FIR_Y(O) \
    "ldr %[a], [%[s], #" O "]\n\t" \
    "ldr %[b], [%[c], #" O "]\n\t" \
    "smlad %[y], %[a], %[b], %[y]\n\t"
[[gnu::always_inline]] inline int firLuma26(const int16_t *samples,const int16_t *coefficients) {
    int y;uint32_t a,b;
    asm("mov %[y], #0\n\t" CVBS_FIR_PAIRS(CVBS_FIR_Y)
        : [y]"=&r"(y),[a]"=&r"(a),[b]"=&r"(b)
        : [s]"r"(samples),[c]"r"(coefficients) : "memory","cc");
    return y;
}
#define CVBS_FIR_UV(O) \
    "ldr %[a], [%[c], #" O "]\n\t" \
    "ldr %[b], [%[su], #" O "]\n\t" \
    "smlad %[u], %[a], %[b], %[u]\n\t" \
    "ldr %[b], [%[sv], #" O "]\n\t" \
    "smlad %[v], %[a], %[b], %[v]\n\t"
[[gnu::always_inline]] inline void firChroma26(const int16_t *su,const int16_t *sv,const int16_t *c,int &u,int &v) {
    uint32_t a,b;
    asm("mov %[u], #0\n\tmov %[v], #0\n\t" CVBS_FIR_PAIRS(CVBS_FIR_UV)
        : [u]"=&r"(u),[v]"=&r"(v),[a]"=&r"(a),[b]"=&r"(b)
        : [su]"r"(su),[sv]"r"(sv),[c]"r"(c) : "memory","cc");
}
#define CVBS_FIR_QUADS(M) M("0","4") M("8","12") M("16","20") M("24","28") M("32","36") M("40","44")
#define CVBS_FIR_Y4(O,P) \
    "ldrd %[b], %[d], [%[c], #" O "]\n\t" \
    "ldr %[a], [%[s], #" O "]\n\t" \
    "smlad %[y], %[a], %[b], %[y]\n\t" \
    "ldr %[a], [%[s], #" P "]\n\t" \
    "smlad %[y], %[a], %[d], %[y]\n\t"
#define CVBS_FIR_UV4(O,P) \
    "ldrd %[a], %[d], [%[c], #" O "]\n\t" \
    "ldr %[b], [%[su], #" O "]\n\t" \
    "smlad %[u], %[a], %[b], %[u]\n\t" \
    "ldr %[b], [%[sv], #" O "]\n\t" \
    "smlad %[v], %[a], %[b], %[v]\n\t" \
    "ldr %[b], [%[su], #" P "]\n\t" \
    "smlad %[u], %[d], %[b], %[u]\n\t" \
    "ldr %[b], [%[sv], #" P "]\n\t" \
    "smlad %[v], %[d], %[b], %[v]\n\t"
// SECAM: low-pass before 2:1 or 4:1 decimation, compacting in-place. Each output
// consumes a full 13- or 25-tap window; discarded samples are never fed to the FM
// discriminator. Destinations trail the source, so future windows stay intact.
template<unsigned Taps=25>
[[gnu::always_inline]] inline void firFm(int16_t *u,int16_t *v,const int16_t *c,unsigned count,unsigned decimation) {
    if(!count)return;
    const int16_t *su=u,*sv=v;int re,im;uint32_t a,b,d;
#define CVBS_FM_KERNEL(PAIRS) \
    asm volatile("1:\n\tmov %[u], #0\n\tmov %[v], #0\n\t" PAIRS \
        "asr %[u], %[u], #17\n\tasr %[v], %[v], #17\n\t" \
        "strh %[u], [%[du]], #2\n\tstrh %[v], [%[dv]], #2\n\t" \
        "add %[su], %[su], %[advance]\n\tadd %[sv], %[sv], %[advance]\n\t" \
        "subs %[count], %[count], #1\n\tbne 1b" \
        : [du]"+&r"(u),[dv]"+&r"(v),[su]"+&r"(su),[sv]"+&r"(sv),[count]"+&r"(count), \
          [u]"=&r"(re),[v]"=&r"(im),[a]"=&r"(a),[b]"=&r"(b),[d]"=&r"(d) \
        : [c]"r"(c),[advance]"r"(decimation*2) : "memory","cc");
    static_assert(Taps==13 || Taps==25);
    if constexpr(Taps==13) {
        CVBS_FM_KERNEL(CVBS_FIR_UV4("0","4") CVBS_FIR_UV4("8","12") CVBS_FIR_UV4("16","20") CVBS_FIR_UV("24"))
    } else {
        CVBS_FM_KERNEL(CVBS_FIR_QUADS(CVBS_FIR_UV4) CVBS_FIR_UV("48"))
    }
#undef CVBS_FM_KERNEL
}
// The preview is 256 pixels wide. Its Q8 resampling step is exactly extent,
// so no remainder accumulator is needed. Keep the whole output loop in asm:
// the compiler cannot spill a live coordinate between successive pixels.
// Only ABI saves/restores outside these loops may touch the stack.
#define CVBS_FIR_POSITION \
    "and %[a], %[q], #224\n\t" \
    "add %[c], %[a], %[a], lsr #1\n\t" \
    "add %[c], %[c], %[a], lsr #3\n\t" \
    "add %[c], %[filters], %[c]\n\t" \
    "lsr %[a], %[q], #8\n\t" \
    "sub %[a], %[a], #12\n\t"
// Coefficient rows are word-aligned (26 halfwords = 52 bytes). Fetch two
// coefficient pairs together; samples may be only halfword-aligned and retain
// ordinary LDR accesses. One extra register avoids six coefficient-load
// instructions per pixel without changing any product or accumulation order.
[[gnu::always_inline]] inline void firLuma256(const int16_t *samples,const int16_t *filters,
                                             int16_t *dest,unsigned q,unsigned step,int black) {
    const auto *end=dest+256;
    const int16_t *s,*c;int y;uint32_t a,b,d;
    asm volatile("1:\n\t" CVBS_FIR_POSITION
        "add %[s], %[samples], %[a], lsl #1\n\t"
        "mov %[y], #0\n\t" CVBS_FIR_QUADS(CVBS_FIR_Y4) CVBS_FIR_Y("48")
        "sub %[y], %[y], %[black]\n\t"
        "asr %[a], %[y], #31\n\t"
        "add %[y], %[y], %[a], lsr #22\n\t"
        "asr %[y], %[y], #10\n\t"
        "strh %[y], [%[dest]], #2\n\t"
        "add %[q], %[q], %[step]\n\t"
        "cmp %[dest], %[end]\n\tbne 1b\n\t"
        : [dest]"+&r"(dest),[q]"+&r"(q),[s]"=&r"(s),[c]"=&r"(c),
          [y]"=&r"(y),[a]"=&r"(a),[b]"=&r"(b),[d]"=&r"(d)
        : [samples]"r"(samples),[filters]"r"(filters),[step]"r"(step),[black]"r"(black),[end]"r"(end)
        : "memory","cc");
}
[[gnu::always_inline]] inline void firChroma128(const int16_t *mixed,const int16_t *filters,
                                               int16_t *dest,unsigned q,unsigned step) {
    const auto *end=dest+128;
    const int16_t *su,*sv,*c;int u,v;uint32_t a,b,d;
    asm volatile("1:\n\t" CVBS_FIR_POSITION
        "add %[su], %[mixed], %[a], lsl #1\n\t"
        "add %[sv], %[su], #4096\n\t"
        "mov %[u], #0\n\tmov %[v], #0\n\t" CVBS_FIR_QUADS(CVBS_FIR_UV4) CVBS_FIR_UV("48")
        "asr %[a], %[u], #31\n\t"
        "add %[u], %[u], %[a], lsr #18\n\t"
        "asr %[u], %[u], #14\n\t"
        "asr %[a], %[v], #31\n\t"
        "add %[v], %[v], %[a], lsr #18\n\t"
        "asr %[v], %[v], #14\n\t"
        "strh %[v], [%[dest], #256]\n\t"
        "strh %[u], [%[dest]], #2\n\t"
        "add %[q], %[q], %[step]\n\t"
        "cmp %[dest], %[end]\n\tbne 1b\n\t"
        : [dest]"+&r"(dest),[q]"+&r"(q),[su]"=&r"(su),[sv]"=&r"(sv),[c]"=&r"(c),
          [u]"=&r"(u),[v]"=&r"(v),[a]"=&r"(a),[b]"=&r"(b),[d]"=&r"(d)
        : [mixed]"r"(mixed),[filters]"r"(filters),[step]"r"(step),[end]"r"(end)
        : "memory","cc");
}
#undef CVBS_FIR_POSITION
#undef CVBS_FIR_QUADS
#undef CVBS_FIR_Y4
#undef CVBS_FIR_UV4
#undef CVBS_FIR_UV
#undef CVBS_FIR_Y
#undef CVBS_FIR_PAIRS
#else
inline int firLuma26(const int16_t *samples,const int16_t *coefficients) {
    int sum=0;
    for(unsigned k=0;k<26;++k)sum+=samples[k]*coefficients[k];
    return sum;
}
inline void firChroma26(const int16_t *su,const int16_t *sv,const int16_t *c,int &u,int &v) {
    u=v=0;
    for(unsigned k=0;k<26;++k) {u+=su[k]*c[k];v+=sv[k]*c[k];}
}
template<unsigned Taps=25>
inline void firFm(int16_t *u,int16_t *v,const int16_t *c,unsigned count,unsigned decimation) {
    static_assert(Taps==13 || Taps==25);
    for(unsigned j=0;j<count;++j) {
        int re=0,im=0;
        for(unsigned k=0;k<Taps+1;++k) {re+=u[decimation*j+k]*c[k];im+=v[decimation*j+k]*c[k];}
        u[j]=int16_t(re>>17);v[j]=int16_t(im>>17);
    }
}
#endif
inline void firFm2(int16_t *u,int16_t *v,const int16_t *c,unsigned count) {firFm(u,v,c,count,2);}
}
