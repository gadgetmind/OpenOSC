#pragma once
#include <cstdint>

namespace openosc::plot {
// Diagnostic accounting only. All calls are foreground/UI calls; the existing
// freeze mailbox supplies its ISR timestamp at publication. Two bounded slots
// distinguish an acquisition overlapping decode from the picture awaiting LCD
// flip. No sample buffers, locks, allocation, or per-line hooks.
class CvbsCadence {
public:
    enum Flag : uint32_t { Armed=1, Ready=2, Begun=4, Ended=8, Good=16, Deferred=32, Shown=64, Timed=128 };
    struct Record {
        uint32_t sequence=0, flags=0, arm=0, ready=0, begin=0, end=0;
    };
    struct Counts {
        uint16_t armed=0, ready=0, decoded=0, good=0, deferred=0, rejected=0, shown=0, overlap=0;
    };
    struct Presented {
        uint32_t sequence=0;
        uint16_t flags=0, acquisitionMs=0, queueMs=0, decodeMs=0, lcdMs=0, totalMs=0;
    };
    struct Window {
        Counts counts{};
        uint32_t milliseconds=0;
        uint16_t number=0, gapMinMs=0, gapMaxMs=0, scheduled=0, checked=0, matched=0;
    };
    void context(bool active, bool running, uint32_t hz) {
        if (active==state_.active && running==state_.running && hz==hz_) return;
        state_.active=active; state_.running=running; hz_=hz;
        // HOLD preserves the last completed window for inspection. Resuming,
        // entering, or changing clock starts a fresh, full accounting window.
        state_.primed=false; state_.havePresent=false; state_.decoding=false;
        if (active && running) {
            for (auto &r:records_) r={};
            current_={}; window_={}; latest_={};
            fpsFrames_=0;
            state_.readyKnown=state_.drawnKnown=state_.submittedKnown=false;
        }
    }
    void arm(uint32_t sequence, uint32_t tick) {
        if (!collecting()) return;
        auto &r=records_[sequence%Slots]; r={}; r.sequence=sequence;
        r.flags=Armed; r.arm=tick; r.flags|=uint32_t(epoch_)<<8; bump(current_.armed);
        if (state_.decoding) bump(current_.overlap);
    }
    void ready(uint32_t sequence, uint32_t tick) {
        if (!collecting()) return;
        auto &r=record(sequence);
        if (r.flags&Ready) return;
        r.flags|=Ready; r.ready=tick; bump(current_.ready);
    }
    void begin(uint32_t sequence, uint32_t tick) {
        if (!collecting()) return;
        auto &r=record(sequence);
        if (r.flags&Begun) return; // A held/repainted record is not another attempt.
        r.flags|=Begun; r.begin=tick; bump(current_.decoded); state_.decoding=true;
    }
    void end(uint32_t sequence, uint32_t tick, bool good, bool deferred) {
        if (!collecting()) return;
        auto &r=record(sequence);
        if (!(r.flags&Begun) || (r.flags&Ended)) return;
        r.flags|=Ended; r.end=tick; state_.decoding=false;
        if (good) { r.flags|=Good; bump(current_.good); readySequence_=sequence; state_.readyKnown=true; }
        else if (deferred) { r.flags|=Deferred; bump(current_.deferred); }
        else bump(current_.rejected);
    }
    void drawn() { drawnSequence_=readySequence_; state_.drawnKnown=state_.readyKnown; }
    void submitted() { submittedSequence_=drawnSequence_; state_.submittedKnown=state_.drawnKnown; }
    void presented(uint32_t picture, uint32_t ms, uint32_t tick) {
        if (picture==previousPicture_) return;
        previousPicture_=picture;
        if (!collecting()) return;
        bump(current_.shown);
        if (state_.havePresent) {
            const uint16_t gap=bounded(ms-previousMs_);
            if (!state_.gaps || gap<gapMin_) gapMin_=gap;
            if (!state_.gaps || gap>gapMax_) gapMax_=gap;
            state_.gaps=true;
        }
        previousMs_=ms; state_.havePresent=true;
        if (state_.submittedKnown) {
            auto &r=records_[submittedSequence_%Slots];
            if (r.sequence==submittedSequence_ && (r.flags&Good)) {
                r.flags=(r.flags|Shown)&~Timed;
                // Exclude old menu-obscured pictures from cycle-based spans:
                // the DWT wraps in about 12 seconds at 360 MHz. Two normal
                // accounting windows are safely below that. HOLD resets slots.
                if ((r.flags&(Armed|Ready|Begun|Ended))==(Armed|Ready|Begun|Ended) && uint8_t(epoch_-uint8_t(r.flags>>8))<=1)
                    r.flags|=Timed;
                latest_={}; latest_.sequence=r.sequence; latest_.flags=r.flags&255;
                if (r.flags&Timed) {
                    latest_.acquisitionMs=bounded(milliseconds(r.ready-r.arm));
                    latest_.queueMs=bounded(milliseconds(r.begin-r.ready));
                    latest_.decodeMs=bounded(milliseconds(r.end-r.begin));
                    latest_.lcdMs=bounded(milliseconds(tick-r.end));
                    latest_.totalMs=bounded(milliseconds(tick-r.arm));
                }
            }
        }
    }
    // Called at the same boundary as the application's FPS update. Keep its
    // exact numerator and elapsed time, not a second approximation to FPS.
    void window(uint32_t frames, uint32_t ms, uint32_t scheduled, uint32_t checked, uint32_t matched) {
        if (!collecting()) return;
        // A stalled UI cannot provide the expected one-second cycle bounds.
        for (auto &r:records_)
            if (ms>2000 || uint8_t(epoch_-uint8_t(r.flags>>8))>1) r.flags&=~Armed;
        if (state_.primed) {
            fpsFrames_=bounded(frames);
            window_={current_,ms,uint16_t(window_.number+1),uint16_t(state_.gaps ? gapMin_ : 0),uint16_t(state_.gaps ? gapMax_ : 0),
                     bounded(scheduled-scheduled_),bounded(checked-checked_),bounded(matched-matched_)};
        }
        // Discard a partial first window after entry/resume/clock change.
        state_.primed=true; current_={}; state_.gaps=false; gapMin_=gapMax_=0;
        scheduled_=scheduled; checked_=checked; matched_=matched;
        ++epoch_;
    }
    const Window &window() const { return window_; }
    const Presented &latest() const { return latest_; }
    uint32_t fpsFrames() const { return fpsFrames_; }
    uint32_t fpsMs() const { return window_.milliseconds; }
    uint32_t lastPicture() const { return previousPicture_; }
    uint32_t hz() const { return hz_; }
    bool collecting() const { return state_.active && state_.running; }
    // Stage spans are bounded by acquisition/decode timeouts; LCD/HOLD gaps
    // use milliseconds above and never rely on the wrapping cycle counter.
    uint32_t milliseconds(uint32_t ticks) const { return hz_>=1000 ? ticks/(hz_/1000) : 0; }
private:
    static constexpr unsigned Slots=2;
    static uint16_t bounded(uint32_t value) { return uint16_t(value>65535 ? 65535 : value); }
    static void bump(uint16_t &value) { if (value<65535) ++value; }
    Record &record(uint32_t sequence) {
        auto &r=records_[sequence%Slots];
        if (!r.flags || r.sequence!=sequence) { r={}; r.sequence=sequence; }
        return r;
    }
    Record records_[Slots]{};
    Presented latest_{};
    Counts current_{};
    Window window_{};
    uint32_t hz_=0,previousPicture_=0,previousMs_=0;
    uint16_t gapMin_=0,gapMax_=0;
    uint32_t readySequence_=0,drawnSequence_=0,submittedSequence_=0;
    uint32_t scheduled_=0,checked_=0,matched_=0;
    uint16_t fpsFrames_=0;
    uint8_t epoch_=0;
    struct State {
        bool active:1, running:1, primed:1, havePresent:1, decoding:1;
        bool readyKnown:1, drawnKnown:1, submittedKnown:1, gaps:1;
    } state_{};
};
static_assert(sizeof(CvbsCadence)<=168,"Keep the diagnostic within the existing DTCM/stack budget");
} // namespace openosc::plot
