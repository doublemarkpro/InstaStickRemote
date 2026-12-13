#pragma once
#include <array>
#include <cstdint>
#include "camera_modes.h"

// The camera decides what shutter and mode mean in the current shooting state.
namespace mini_keys {
enum class Context { Disabled, Offline, Standby, Ready };
enum class Action { None, Wake, Shutter, ModeMark, PowerHold };
enum class Capture { Unknown, Idle, Starting, Recording, Busy };
inline Capture captureStatus(uint8_t mode, uint8_t phase) {
    if (!phase) return Capture::Idle;
    if (!mode && phase == 1) return Capture::Starting;
    if (!mode && phase == 2) return Capture::Recording;
    return Capture::Busy;
}

// Ace Pro 3 CE81 0x52 codes, calibrated by switching on the touchscreen.
// These are independent of the UCD2 subMode and functionMode numbers.
inline CameraMode reportedMode(uint8_t value) {
    switch (value) {
        case 0x00: return CameraMode::Video;
        case 0x0B: return CameraMode::Photo;
        case 0x08: return CameraMode::FreeFrame;
        default: return CameraMode::Unknown;
    }
}

// The camera owns the list and its order. Open on the current item, then
// advance exactly once. Waiting for a report must never send another key.
class ModeAdvance {
public:
    enum class Event { None, Next, Timeout };
    // Usually 3.5-4 s after advancing, observed up to 7 s on reconnect.
    static constexpr uint32_t ConfirmationMs = 8500;
    void arm(uint32_t now, uint32_t epoch, unsigned received, Capture capture) {
        phase_ = idle(capture) ? Phase::Advance : Phase::Off;
        start_ = now;
        session_ = epoch;
        received_ = received;
    }
    bool pending() const { return phase_ != Phase::Off; }
    void cancel() { phase_ = Phase::Off; }
    Event poll(uint32_t now, uint32_t epoch, unsigned received, Capture capture, bool available) {
        // Any camera reply (including a recording mark), new gesture or
        // session change invalidates the pending key.
        if (!available || session_ != epoch || received_ != received || !idle(capture)) cancel();
        if (!pending()) return Event::None;
        const uint32_t elapsed = now - start_;
        if (phase_ == Phase::Waiting) {
            if (elapsed < ConfirmationMs) return Event::None;
            cancel();
            return Event::Timeout;
        }
        if (elapsed < 480) return Event::None;
        if (elapsed >= 900) {
            cancel();
            return Event::Timeout;
        }
        phase_ = Phase::Waiting;
        start_ = now;
        return Event::Next;
    }
private:
    static bool idle(Capture state) { return state == Capture::Idle || state == Capture::Unknown; }
    enum class Phase { Off, Advance, Waiting };
    Phase phase_ = Phase::Off;
    uint32_t start_ = 0, session_ = 0;
    unsigned received_ = 0;
};
using Frame = std::array<uint8_t, 9>;

inline Frame encode(Action key, uint8_t seq) {
    uint8_t button, state = 0;
    switch (key) {
        case Action::Shutter: button = 2; break;
        // The one-button Mini interprets both GPS button IDs with state 0
        // as a shutter click. Keep the shutter ID and vary the gesture byte.
        case Action::ModeMark: button = 2; state = 1; break;
        case Action::PowerHold: button = 0; state = 3; break;
        default: return {};
    }
    return {{0xFC, 0xEF, 0xFE, 0x86, seq, 3, 1, button, state}};
}

// Consumes physical edges only. Losing readiness invalidates the entire gesture,
// including a delayed single click, even when the GAP handle is reused.
class Button {
public:
    static constexpr uint32_t DoubleMs = 320, TapLimitMs = 800, HoldMs = 2000;
    static constexpr uint32_t RepeatMs = 20, PowerDurationMs = 2000;
    bool poweringOff() const { return streaming_; }
    bool pending() const { return down_ || waiting_ || streaming_; }
    void cancel() { down_ = second_ = waiting_ = streaming_ = false; }

    Action poll(uint32_t now, Context context, uint32_t epoch, bool press, bool release) {
        if (context != context_ || epoch != epoch_) {
            cancel();
            context_ = context;
            epoch_ = epoch;
        }
        if (context == Context::Disabled) return Action::None;
        if (streaming_) {
            if (now - start_ >= PowerDurationMs) {
                cancel();
            } else if (now - last_ >= RepeatMs) {
                last_ = now;
                return Action::PowerHold;
            }
            return Action::None;
        }
        // A late second press is the start of another gesture.
        const bool single = waiting_ && now - start_ >= DoubleMs;
        if (single) waiting_ = false;
        if (press && !down_) {
            second_ = waiting_;
            waiting_ = false;
            down_ = true;
            start_ = now;
        }
        if (down_ && now - start_ >= HoldMs && !second_) {
            down_ = false;
            if (context == Context::Offline || context == Context::Standby) return Action::Wake;
            streaming_ = true;
            start_ = last_ = now;
            return Action::PowerHold;
        }
        if (release && down_) {
            down_ = false;
            if (now - start_ < TapLimitMs) {
                if (context == Context::Offline) return Action::Wake;
                if (context == Context::Standby) return Action::None;
                if (second_) return Action::ModeMark;
                waiting_ = true;
                start_ = now;
            }
        }
        return single ? Action::Shutter : Action::None;
    }

private:
    Context context_ = Context::Disabled;
    uint32_t epoch_ = 0, start_ = 0, last_ = 0;
    bool down_ = false, waiting_ = false, second_ = false, streaming_ = false;
};
}  // namespace mini_keys
