#pragma once

#include <stdint.h>

// Only a saved camera is eligible. Retrying starts a new scan and handshake,
// never a replay of a shutter, settings write, power command or wake beacon.
class ConnectionRetry {
public:
    enum class Action { Wait, Scan, Stop };

    bool schedule(uint32_t now, bool saved) {
        if (!saved || pending_ || count_ >= 2) return false;
        ++count_;
        scheduled_ = now;
        pending_ = true;
        return true;
    }

    Action poll(uint32_t now, bool released) {
        if (!pending_) return Action::Wait;
        const uint32_t elapsed = now - scheduled_;
        if (elapsed < delayMs()) return Action::Wait;
        if (!released && elapsed < delayMs() + 3000) return Action::Wait;
        pending_ = false;
        return released ? Action::Scan : Action::Stop;
    }

    void reset() { pending_ = false; count_ = 0; }
    bool pending() const { return pending_; }
    uint8_t count() const { return count_; }
    uint32_t delayMs() const { return count_ == 1 ? 1500 : 3000; }

private:
    uint32_t scheduled_ = 0;
    uint8_t count_ = 0;
    bool pending_ = false;
};
