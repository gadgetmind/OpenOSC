#pragma once
#include "openosc/ui/scope/cvbs_config.hpp"
#include <cstdint>
#include "openosc/ui/scope/cvbs_flow_trace.hpp"
#ifndef OPENOSC_CVBS_PROFILE
#define OPENOSC_CVBS_PROFILE 0
#endif
#if OPENOSC_CVBS_FLOW_TRACE && !OPENOSC_CVBS_PROFILE
#error "CVBS flow tracing requires the stage profiler"
#endif
#if OPENOSC_CVBS_PROFILE
#include "openosc/ui/scope/cvbs_cadence.hpp"
#ifdef __arm__
#include "stm32h7xx.h"
#else
#include <chrono>
#endif
#endif
namespace openosc::plot::cvbs_profile {
enum Stage { Threshold, Sync, Coefficients, Carrier, Levels, Read, Burst, Mix, FilterRgb, Mono, Draw,
             Vertical, Finish, Decode, Acquisition, Gap, TriggerSearch, PostCapture, PresentGap, Count };
#if OPENOSC_CVBS_PROFILE
// Per-frame intervals fit a 32-bit DWT interval (over 11 seconds at 360 MHz).
// Avoid wide arithmetic and uncached state in the diagnostic hooks themselves.
struct Counter { uint32_t ticks=0, calls=0; };
extern Counter counters[Count];
inline uint32_t clock() {
#ifdef __arm__
    return DWT->CYCCNT;
#else
    return uint32_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}
inline void clear() { for(auto &c:counters)c={}; }
inline uint32_t captureSequence=0,captureStartedAt=0,completedSequence=0,captureTicks=0;
inline uint32_t publishedAt=0,triggerSequence=0,triggerTicks=0,triggerCalls=0;
inline uint32_t previousPresentAt=0,presentTicks=0;
inline bool visible=false;
inline CvbsCadence cadence;
inline uint32_t previousDecodeAt=0;
inline bool havePreviousDecode=false;
#if OPENOSC_CVBS_OVERLAP
inline volatile uint32_t frozenSequence=0,frozenAt=0;
inline void captureFrozen(uint32_t sequence) { frozenAt=clock();frozenSequence=sequence; }
#endif
inline void captureStart(uint32_t sequence) {
#if OPENOSC_CVBS_OVERLAP
    frozenSequence=0;
#endif
    captureSequence=sequence;captureStartedAt=clock();
    cadence.arm(sequence,captureStartedAt);
}
inline void captureEnd(uint32_t sequence) {
    if(sequence==captureSequence) {
        completedSequence=sequence;publishedAt=clock();
#if OPENOSC_CVBS_OVERLAP
        // A frozen next slot may wait for the current decode. Charge that to
        // post-capture latency (U), not physical acquisition time (A).
        if (frozenSequence==sequence) publishedAt=frozenAt;
#endif
        captureTicks=publishedAt-captureStartedAt;
        cadence.ready(sequence,publishedAt);
    }
}
inline void frame(uint32_t sequence) {
    const uint32_t now=clock();
    cvbs_flow::event(cvbs_flow::Event::DecodeBegin,sequence);
    cadence.begin(sequence,now);
    if(havePreviousDecode)counters[Gap]={now-previousDecodeAt,1};
    previousDecodeAt=now;havePreviousDecode=true;
    if(sequence==completedSequence && captureTicks) {
        counters[Acquisition]={captureTicks,1};
        counters[PostCapture]={now-publishedAt,1};
    }
    if(sequence==triggerSequence)counters[TriggerSearch]={triggerTicks,triggerCalls};
    if(presentTicks)counters[PresentGap]={presentTicks,1};
}
// Only new CVBS pictures reaching the panel advance this interval. UI redraws
// and repeated presentation of the same frozen record are not video frames.
inline void presented(uint32_t picture,uint32_t milliseconds) {
    const uint32_t previous=cadence.lastPicture();
    if(picture==previous)return;
    const uint32_t now=clock();
    cadence.presented(picture,milliseconds,now);
#if OPENOSC_CVBS_FLOW_TRACE
    cvbs_flow::trace.presented({milliseconds,now},picture);
#endif
    if(previous)presentTicks=now-previousPresentAt;
    previousPresentAt=now;
}
inline void frameEnd(uint32_t sequence,bool good,bool deferred) {
    cadence.end(sequence,clock(),good,deferred);
#if OPENOSC_CVBS_FLOW_TRACE
    cvbs_flow::trace.decoded(cvbs_flow::now(),sequence,good,deferred);
#endif
}
inline void drawn() {
    cadence.drawn();
#if OPENOSC_CVBS_FLOW_TRACE
    cvbs_flow::trace.drawn(cvbs_flow::now());
#endif
}
inline void submitted() {
    cadence.submitted();
#if OPENOSC_CVBS_FLOW_TRACE
    cvbs_flow::trace.submitted(cvbs_flow::now());
#endif
}
struct TriggerProbe {
    uint32_t sequence,start;
    explicit TriggerProbe(uint32_t s):sequence(s),start(clock()){}
    ~TriggerProbe() {
        if(sequence!=triggerSequence) {triggerSequence=sequence;triggerTicks=triggerCalls=0;}
        triggerTicks+=clock()-start; ++triggerCalls;
    }
};
inline double milliseconds(Stage s) {
#ifdef __arm__
    return double(counters[s].ticks)*1000/SystemCoreClock;
#else
    return double(counters[s].ticks)*1e-6;
#endif
}
struct Scope {
    Stage stage; uint32_t start;
    explicit Scope(Stage s):stage(s),start(clock()){}
    ~Scope(){counters[stage].ticks+=uint32_t(clock()-start);++counters[stage].calls;}
};
#else
inline void clear() {}
inline void frame(uint32_t) {}
inline void captureStart(uint32_t) {}
inline void captureEnd(uint32_t) {}
#if OPENOSC_CVBS_OVERLAP
inline void captureFrozen(uint32_t) {}
#endif
inline void presented(uint32_t,uint32_t) {}
inline void frameEnd(uint32_t,bool,bool) {}
inline void drawn() {}
inline void submitted() {}
struct TriggerProbe { explicit TriggerProbe(uint32_t) {} };
struct Scope { explicit Scope(Stage) {} };
#endif
}
