#include "controls.h"

#include <string>

namespace lab {
using namespace ucd2;
namespace pb = ucd2::proto;

static CameraMode modeFrom(View options, View fields, bool event) {
    uint64_t photo = 0, video = 0;
    if (event) {
        pb::getVarint(fields, 1, photo);
        pb::getVarint(fields, 2, video);
    } else {
        // Proto3 can omit the selected zero, provided the option is listed.
        if (!pb::getVarint(fields, 40, photo) && !pb::containsVarint(options, 1, 40)) return CameraMode::Unknown;
        if (!pb::getVarint(fields, 41, video) && !pb::containsVarint(options, 1, 41)) return CameraMode::Unknown;
    }
    if (photo == 0 && video == 100) return CameraMode::Photo;
    if (photo == 100 && video == 0) return CameraMode::Video;
    return CameraMode::Unknown;
}

static int captureState(View fields) {
    pb::Reader reader(fields);
    pb::Field field;
    uint64_t state = UINT64_MAX;
    while (reader.next(field)) {
        if (field.number != 1) continue;
        if (field.wire != pb::Varint || state != UINT64_MAX) return -1;
        state = field.numberValue;
    }
    return reader.valid() && state <= 255 ? int(state) : -1;
}

void Buttons::request(uint16_t code, const Bytes& body, uint32_t now) {
    pending_ = code;
    deadline_ = now + (code == 5 ? 30000 : 5000);
    if (++id_ >= MessageIdMask) id_ = 1;
    const auto msg = makeMessage(code, id_, View(body));
    frame_ = makeHeader(uint8_t(id_), msg.size());
    frame_.insert(frame_.end(), msg.begin(), msg.end());
    appendChecksum(frame_);
}

Bytes Buttons::takeFrame() {
    Bytes out;
    out.swap(frame_);
    return out;
}

void Buttons::begin(uint32_t now) {
    const auto previous = id_;
    *this = Buttons{};
    id_ = previous;
    request(8, {0x08, 48}, now);  // Model only. Do not read or replace the saved UCD2 target.
}

void Buttons::refresh(uint32_t now) {
    request(8, {0x08, 40, 0x08, 41}, now);
}

bool Buttons::press(Key key, uint32_t now) {
    if (!ready() || key == Key::None) return false;
    result_ = "";
    key_ = key;
    refresh(now);
    return true;
}

void Buttons::act(uint32_t now) {
    const Key key = key_;
    key_ = Key::None;
    if (key == Key::None) {
        if (expected_ != CameraMode::Unknown) {
            result_ = mode_ == expected_ ? "Mode confirmed" : "Check mode";
            expected_ = CameraMode::Unknown;
        }
        return;
    }
    const auto* spec = cameraModeSpec(mode_);
    if (!spec) { result_ = "Use Photo/Video"; return; }
    if (key == Key::Mode && state_ == 0) {
        expected_ = mode_ == CameraMode::Video ? CameraMode::Photo : CameraMode::Video;
        const auto* next = cameraModeSpec(expected_);
        Bytes fields, body;
        pb::putVarint(fields, next->option, next->subMode);
        pb::putVarint(body, 1, next->option);
        pb::putBytes(body, 2, View(fields));
        request(7, body, now);
    } else if (key == Key::Shutter && state_ == 0) {
        request(spec->start, {}, now);
    } else if (key == Key::Shutter && state_ == 1 && mode_ == CameraMode::Video) {
        request(spec->stop, {}, now);
    } else {
        result_ = "Camera busy";
    }
}

void Buttons::fail(const char* reason) {
    failed_ = true;
    confirmed_ = false;
    key_ = Key::None;
    pending_ = 0;
    frame_.clear();
    result_ = reason;
}

void Buttons::tick(uint32_t now) {
    if (pending_ && due(now, deadline_)) fail("Reply timeout");
}

void Buttons::receive(const Message& message, uint32_t now) {
    tick(now);
    if (failed_) return;
    if (message.code == 8208) { state_ = captureState(message.body); return; }
    if (message.code == 8275) { mode_ = modeFrom({}, message.body, true); return; }
    if (message.code >= 8192 || !pending_ || !frame_.empty() || message.id != id_) return;
    if (message.code != 200) return fail("Rejected");
    const uint16_t code = pending_;
    pending_ = 0;
    View fields;
    if (code == 8) {
        if (!pb::getBytes(message.body, 2, fields)) return fail("No options");
        if (!confirmed_) {
            View name;
            if (!pb::getBytes(fields, 48, name) || !name.size || name.size > 160) return fail("No model");
            std::string model(reinterpret_cast<const char*>(name.data), name.size);
            for (char& c : model) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (model != "ace pro 3" && model != "insta360 ace pro 3") return fail("Wrong model");
            confirmed_ = true;
            refresh(now);
        } else {
            mode_ = modeFrom(message.body, fields, false);
            request(15, {}, now);
        }
    } else if (code == 15) {
        if (!pb::getBytes(message.body, 1, fields) || (state_ = captureState(fields)) < 0)
            return fail("No status");
        act(now);
    } else if (code == 7) {
        refresh(now);
    } else {
        result_ = code == 3 ? "Photo ACK" : (code == 4 ? "Start ACK" : "Stop ACK");
        request(15, {}, now);
    }
}

const char* Buttons::label() const {
    if (failed_) return result_;
    if (pending_) return confirmed_ ? "Checking" : "Model?";
    if (mode_ == CameraMode::Unknown) return "Other mode";
    if (state_ == 1) return "Recording";
    if (state_ != 0) return "Busy";
    return cameraModeSpec(mode_)->label;
}
}  // namespace lab
