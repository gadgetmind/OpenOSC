#pragma once
#include <cstdint>

namespace openosc::plot {
// Fresh video pictures reaching the panel, not decoder calls or UI refreshes.
// UI-thread hooks: another record may be decoded while a flip is pending.
class CvbsPictureCounter {
public:
    void decoded(uint32_t sequence, uint64_t timestamp) {
        if (!haveRecord_ || sequence != sequence_ || timestamp != timestamp_) {
            haveRecord_ = true;
            sequence_ = sequence;
            timestamp_ = timestamp;
            ++ready_;
        }
    }
    bool awaitingDraw() const { return ready_ != drawn_; }
    void drawn() { drawn_ = ready_; }
    void submitted() { submitted_ = drawn_; }
    void completed() {
        if (submitted_ != shown_) {
            shown_ = submitted_;
            ++pictures_;
        }
    }
    // Monotonic decode-generation tokens, not separate counts of each stage.
    uint32_t readyToken() const { return ready_; }
    uint32_t drawnToken() const { return drawn_; }
    uint32_t submittedToken() const { return submitted_; }
    uint32_t completedToken() const { return shown_; }
    uint32_t pictures() const { return pictures_; }
private:
    uint64_t timestamp_ = 0;
    uint32_t sequence_ = 0, ready_ = 0, drawn_ = 0, submitted_ = 0, shown_ = 0, pictures_ = 0;
    bool haveRecord_ = false;
};
inline CvbsPictureCounter cvbsPictures;
}
