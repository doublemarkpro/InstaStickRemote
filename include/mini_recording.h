#pragma once

#include "mini_keys.h"
#include "ucd2.h"

namespace mini_keys {
// CE81 55 determines whether the camera is actually recording. On the
// Ace Pro 3 it repeats once a second, immediately before the 63 time report.
class RecordingClock {
public:
    void setState(Capture next, uint32_t now) {
        if (next == state_) return;
        state_ = next;
        started_ = now;
        reported_ = UINT32_MAX;
    }

    void report(ucd2::View payload) {
        // 63 also reports phases 1 (starting) and 4 (saving). The latter
        // can count backwards as the duration is finalized.
        if (state_ != Capture::Recording || payload.size != 12 ||
            ucd2::readLE32(payload.data) != 2) return;
        const uint32_t seconds = ucd2::readLE32(payload.data + 4);
        if (seconds <= UINT32_MAX / 1000 && (reported_ == UINT32_MAX || seconds >= reported_))
            reported_ = seconds;
    }

    Capture state() const { return state_; }
    uint32_t seconds(uint32_t now) const {
        if (state_ != Capture::Recording) return 0;
        // Cameras without 63 still get a timer anchored to the first 55/00/02.
        return reported_ != UINT32_MAX ? reported_ : (now - started_) / 1000;
    }

private:
    Capture state_ = Capture::Unknown;
    uint32_t started_ = 0;
    uint32_t reported_ = UINT32_MAX;
};
} // namespace mini_keys
