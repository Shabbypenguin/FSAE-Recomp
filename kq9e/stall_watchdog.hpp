#pragma once

#include <cstdint>

namespace kq9e {

class StallTracker {
public:
    enum class Event { None, Stall, Resumed };

    explicit constexpr StallTracker(uint64_t timeout_ms = 5000) : timeout_ms_(timeout_ms) {}
    constexpr void arm(uint64_t now_ms) {
        armed_ = true;
        stalled_ = false;
        resumed_pending_ = false;
        last_frame_ms_ = now_ms;
    }
    constexpr void disarm() {
        armed_ = false;
        stalled_ = false;
        resumed_pending_ = false;
    }
    constexpr void frame(uint64_t now_ms) {
        if (!armed_) return;
        if (stalled_) resumed_pending_ = true;
        stalled_ = false;
        last_frame_ms_ = now_ms;
    }
    constexpr Event poll(uint64_t now_ms) {
        if (!armed_) return Event::None;
        if (resumed_pending_) {
            resumed_pending_ = false;
            return Event::Resumed;
        }
        const uint64_t elapsed = now_ms >= last_frame_ms_ ? now_ms - last_frame_ms_ : 0;
        if (!stalled_ && elapsed >= timeout_ms_) {
            stalled_ = true;
            return Event::Stall;
        }
        return Event::None;
    }

private:
    uint64_t timeout_ms_;
    uint64_t last_frame_ms_ = 0;
    bool armed_ = false;
    bool stalled_ = false;
    bool resumed_pending_ = false;
};

} // namespace kq9e
