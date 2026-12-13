#pragma once

#include "camera_modes.h"
#include "ucd2.h"
#include "mini_keys.h"

namespace lab {
inline bool due(uint32_t now, uint32_t deadline) {
    return int32_t(now - deadline) >= 0;
}

// One notification per physical click. There is no matching release frame.
struct CeShutter {
    using Frame = mini_keys::Frame;
    uint32_t epoch = 0, last = 0;
    uint8_t seq = 0;
    bool sent = false;
    bool take(uint32_t subscription, uint32_t now, Frame& out) {
        if (epoch != subscription) {
            epoch = subscription;
            seq = 0;
            sent = false;
        }
        if (sent && now - last < 650) return false;
        sent = true;
        last = now;
        out = mini_keys::encode(mini_keys::Action::Shutter, seq);
        seq += 2;
        return true;
    }
};

// Run on the Arduino task. Cancel the whole gesture on a link/CCCD change.
struct Clicks {
    uint8_t edges = 0;
    uint32_t next = 0;
    bool start(bool twice, uint32_t now) {
        if (edges) return false;
        edges = twice ? 4 : 2;
        next = now;
        return true;
    }
    bool poll(uint32_t now, bool available, uint8_t& value) {
        if (!available) edges = 0;
        if (!edges || !due(now, next)) return false;
        value = (--edges & 1);
        next = now + (value ? 80 : 120);
        return true;
    }
};

// Only one request in flight. Each new press gets a fresh mode and capture
// status. A failed write, missing response or late event never replays a key.
class Buttons {
public:
    enum class Key { None, Shutter, Mode };
    void begin(uint32_t now);
    bool press(Key key, uint32_t now);
    void receive(const ucd2::Message& message, uint32_t now);
    void tick(uint32_t now);
    bool ready() const { return confirmed_ && !pending_; }
    bool failed() const { return failed_; }
    const char* label() const;
    const char* result() const { return result_; }
    ucd2::Bytes takeFrame();

private:
    void request(uint16_t code, const ucd2::Bytes& body, uint32_t now);
    void refresh(uint32_t now);
    void act(uint32_t now);
    void fail(const char* reason);
    CameraMode mode_ = CameraMode::Unknown;
    CameraMode expected_ = CameraMode::Unknown;
    int state_ = -1;
    Key key_ = Key::None;
    bool confirmed_ = false;
    bool failed_ = false;
    uint16_t pending_ = 0;
    uint32_t id_ = 0;
    uint32_t deadline_ = 0;
    const char* result_ = "";
    ucd2::Bytes frame_;
};
}  // namespace lab
