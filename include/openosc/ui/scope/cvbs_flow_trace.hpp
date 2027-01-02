#pragma once
#include <cstdint>
#include <atomic>

#ifndef OPENOSC_CVBS_FLOW_TRACE
#define OPENOSC_CVBS_FLOW_TRACE 0
#endif

namespace openosc::plot::cvbs_flow {
// Diagnostic IDs are also the wire format; keep their order stable.
enum class Event : uint16_t {
    Context, Prefetch, Plan, Arm, Started, Scheduled, Triggered, Frozen, Published,
    DecodeBegin, DecodeEnd, Drawn, Submitted, Presented, Block, Observation,
    BufferFree, Stopped, Rate, DecodeGood, DecodeDeferred, DecodeRejected, Count
};
enum class Reason : uint16_t {
    None, Held, Inactive, ModeChange, CaptureFault, Zero, Busy, Retry, Quiet,
    Paused, Companion, Usb, SlotReaders, SlotUnconsumed, SlotHost, SlotDrop,
    SlotUnavailable, ArenaClaim, StartRefused, StartFailed, PendingDraw,
    NoOverlapMode, Depth, Interleave, Channels, ClockSuspended, ArenaPlan, RatePlan,
    SyncDisabled, SyncOff, AwaitObservation, Unqualified, ContextMismatch,
    InputDisabled, Rolling, Layout, UnknownPhase, ClockRate, StalePhase,
    SlotBudget, RecordBudget, Storage, StoreBusy, PublishFailed, LcdPending, CompanionAbort, Count
};

// Foreground ring writer only. The capture ISR writes a separate mailbox after
// its timing-critical cursor/timer work; publish imports it after DMA has frozen.
// No allocation, sample data, per-line hooks or new framebuffer/record leases.
class Trace {
public:
    static constexpr uint32_t Capacity=512;
    struct Entry {
        uint32_t ms=0,tick=0,sequence=0,a=0,b=0;
        Event event=Event::Context;
        uint16_t detail=0;
    };
    struct Stamp { uint32_t ms=0,tick=0; };
    struct Gate {
        uint32_t sequence=0,waitNs=0,periodNs=0,wanted=0;
        Stamp scheduled{},triggered{},frozen{};
        volatile uint32_t flags=0;
    };
    void start(uint32_t ms,uint32_t durationMs) {
        active_=false; // On this single-core target an ISR cannot outlive this store.
        std::atomic_signal_fence(std::memory_order_seq_cst);
        started_=ms; stopped_=ms; duration_=durationMs; total_=0;
        for(auto &n:events_) n=0;
        for(auto &n:blocks_) n=0;
        for(auto &last:lastBlock_) last=Reason::None;
        hz_=0; context_=0; haveContext_=false;
        decoded_=drawn_=submitted_=0; gate_={}; stopReason_=0;
        std::atomic_signal_fence(std::memory_order_seq_cst);
        active_=true;
    }
    void stop(uint32_t ms,uint32_t why=1) { if(active_) { active_=false; stopped_=ms; stopReason_=why; } }
    bool poll(uint32_t ms) {
        if(active_ && uint32_t(ms-started_)>=duration_) stop(ms,2);
        return active_;
    }
    void context(bool enabled,bool running,uint32_t hz,Stamp at) {
        if(!poll(at.ms)) return;
        const uint32_t value=unsigned(enabled)|unsigned(running)<<1;
        if(!haveContext_ || hz!=hz_ || context_!=value) {
            const bool wasRunning=haveContext_ && (context_&3)==3;
            append(Event::Context,at,0,hz,value);
            hz_=hz; context_=value; haveContext_=true;
            if(wasRunning && value!=3) stop(at.ms,3); // HOLD/exit preserves the quiet run.
        }
    }
    void append(Event kind,Stamp at,uint32_t sequence,uint32_t a=0,uint32_t b=0,uint16_t detail=0) {
        if(!poll(at.ms)) return;
        ++events_[unsigned(kind)];
        entries_[total_%Capacity]={at.ms,at.tick,sequence,a,b,kind,detail};
        ++total_;
    }
    void block(Reason why,Stamp at,uint32_t sequence,uint32_t a=0,uint32_t b=0) {
        if(!poll(at.ms)) return;
        ++blocks_[unsigned(why)]; // Checks, not lost frames or independent episodes.
        // Independent poll sites must not alternate two persistent reasons into
        // thousands of ring entries per second. Counts still include every check.
        const unsigned group=why==Reason::PendingDraw ? 2 : why==Reason::LcdPending ? 3 :
            why>=Reason::NoOverlapMode && why<=Reason::RecordBudget ? 1 : 0;
        if(why!=lastBlock_[group]) append(Event::Block,at,sequence,a,b,unsigned(why));
        lastBlock_[group]=why;
    }
    void arm(Stamp at,uint32_t sequence,uint32_t count,uint32_t ring,uint16_t region) {
        if(!poll(at.ms)) return;
        gate_={}; gate_.sequence=sequence;
        for(auto &last:lastBlock_) last=Reason::None;
        append(Event::Arm,at,sequence,count,ring,region);
    }
    void scheduled(Stamp at,uint32_t waitNs,uint32_t periodNs,uint8_t wanted) {
        if(!active_) return;
        gate_.scheduled=at; gate_.waitNs=waitNs; gate_.periodNs=periodNs; gate_.wanted=wanted;
        std::atomic_signal_fence(std::memory_order_release);
        gate_.flags|=1;
    }
    void triggered(Stamp at) { if(active_) { gate_.triggered=at; std::atomic_signal_fence(std::memory_order_release); gate_.flags|=2; } }
    void frozen(Stamp at) { if(active_) { gate_.frozen=at; std::atomic_signal_fence(std::memory_order_release); gate_.flags|=4; } }
    void published(Stamp at,uint32_t sequence,uint32_t count,uint32_t ring) {
        if(!poll(at.ms)) return;
        std::atomic_signal_fence(std::memory_order_acquire);
        if(gate_.sequence==sequence) {
            // Entries are in append order, with their original ISR timestamps.
            // A timestamp may precede the most recently appended decode event.
            if(gate_.flags&1) append(Event::Scheduled,gate_.scheduled,sequence,gate_.waitNs,gate_.periodNs,uint16_t(gate_.wanted));
            if(gate_.flags&2) append(Event::Triggered,gate_.triggered,sequence);
            if(gate_.flags&4) append(Event::Frozen,gate_.frozen,sequence);
            gate_.flags=0;
        }
        append(Event::Published,at,sequence,count,ring);
    }
    void decoded(Stamp at,uint32_t sequence,bool good,bool deferred) {
        if(!poll(at.ms)) return;
        if(good) decoded_=sequence;
        ++events_[unsigned(good ? Event::DecodeGood : deferred ? Event::DecodeDeferred : Event::DecodeRejected)];
        append(Event::DecodeEnd,at,sequence,unsigned(good),unsigned(deferred));
    }
    void drawn(Stamp at) { if(poll(at.ms)) { drawn_=decoded_; append(Event::Drawn,at,drawn_); } }
    void submitted(Stamp at) { if(poll(at.ms)) { submitted_=drawn_; append(Event::Submitted,at,submitted_); } }
    void presented(Stamp at,uint32_t pictures) { append(Event::Presented,at,submitted_,pictures); }
    bool active() const { return active_; }
    uint32_t total() const { return total_; }
    uint32_t first() const { return total_>Capacity ? total_-Capacity : 0; }
    uint32_t started() const { return started_; }
    uint32_t stopped() const { return stopped_; }
    uint32_t duration() const { return duration_; }
    uint32_t stopReason() const { return stopReason_; }
    uint32_t hz() const { return hz_; }
    uint32_t count(Event kind) const { return events_[unsigned(kind)]; }
    uint32_t count(Reason why) const { return blocks_[unsigned(why)]; }
    bool entry(uint32_t id,Entry &out) const {
        if(active_ || id<first() || id>=total_) return false;
        out=entries_[id%Capacity]; return true;
    }
private:
    Entry entries_[Capacity]{};
    uint32_t events_[unsigned(Event::Count)]{},blocks_[unsigned(Reason::Count)]{};
    Gate gate_{};
    uint32_t started_=0,stopped_=0,duration_=0,total_=0,hz_=0,context_=0,stopReason_=0;
    uint32_t decoded_=0,drawn_=0,submitted_=0;
    Reason lastBlock_[4]{};
    volatile bool active_=false;
    bool haveContext_=false;
};
static_assert(sizeof(Trace::Entry)==24);
static_assert(sizeof(Trace)<=12800,"Bound the diagnostic arena; never borrow capture slots or stack");

#if OPENOSC_CVBS_FLOW_TRACE
extern Trace trace;
Trace::Stamp now();
void event(Event kind,uint32_t sequence=0,uint32_t a=0,uint32_t b=0,uint16_t detail=0);
void block(Reason why,uint32_t sequence=0,uint32_t a=0,uint32_t b=0);
#else
inline void event(Event,uint32_t=0,uint32_t=0,uint32_t=0,uint16_t=0) {}
inline void block(Reason,uint32_t=0,uint32_t=0,uint32_t=0) {}
#endif
} // namespace openosc::plot::cvbs_flow
