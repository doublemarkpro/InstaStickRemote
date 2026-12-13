#include "controls.h"

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace ucd2;
using lab::Buttons;
using Key = Buttons::Key;

namespace {
const Bytes photo = {8, 40, 8, 41, 0x12, 6, 0xC0, 2, 0, 0xC8, 2, 100};
const Bytes video = {8, 41, 0x12, 3, 0xC0, 2, 100};  // echoed zero for option 41
const Bytes idle = {10, 2, 8, 0}, recording = {10, 2, 8, 1};
const Bytes readModes = {8, 40, 8, 41};
const Bytes setPhoto = {8, 40, 18, 3, 0xC0, 2, 0};
const Bytes setVideo = {8, 41, 18, 3, 0xC8, 2, 0};

Bytes modelReply(const char* model) {
    Bytes fields, body;
    proto::putBytes(fields, 48, {reinterpret_cast<const uint8_t*>(model), strlen(model)});
    proto::putBytes(body, 2, View(fields));
    return body;
}

struct Camera {
    Buttons control;
    uint32_t id = 0;
    uint32_t now = 100;
    void expect(uint16_t code, const Bytes& body = {}) {
        const Bytes frame = control.takeFrame();
        assert(control.takeFrame().empty() && !control.ready());
        assert(frame.size() == 25 + body.size());
        // Exercise the same checksum, framing and fragmentation path as the BLE lab.
        Receiver receiver;
        Bytes decoded;
        receiver.append({frame.data(), 20});
        assert(!receiver.next(decoded));
        receiver.append({frame.data() + 20, frame.size() - 20});
        assert(receiver.next(decoded) && decoded == frame);
        Message msg;
        assert(decodeMessage({decoded.data() + 12, decoded.size() - 16}, msg));
        assert(msg.code == code && msg.id == id + 1);
        assert(!body.size() || !memcmp(body.data(), msg.body.data, body.size()));
        id = msg.id;
    }
    void answer(const Bytes& body = {}, uint16_t code = 200) {
        control.receive({code, id, View(body)}, ++now);
    }
    void state(const Bytes& mode, const Bytes& status) {
        expect(8, readModes);
        answer(mode);
        expect(15);
        answer(status);
    }
    void connect() {
        control.begin(now);
        assert(!control.press(Key::Mode, now));
        expect(8, {8, 48});
        answer(modelReply("Insta360 Ace Pro 3"));
        state(photo, idle);
        assert(control.ready() && control.takeFrame().empty());
    }
    void press(Key key, const Bytes& mode, const Bytes& status) {
        assert(control.press(key, now));
        assert(!control.press(key, now));
        state(mode, status);
    }
};

void clicks() {
    lab::Clicks key;
    uint8_t out;
    assert(key.start(true, 0));
    assert(!key.start(false, 0));
    assert(key.poll(0, true, out) && out == 1);
    assert(!key.poll(79, true, out));
    assert(key.poll(80, true, out) && out == 0);
    assert(!key.poll(199, true, out));
    assert(key.poll(200, true, out) && out == 1);
    assert(key.poll(280, true, out) && out == 0);
    assert(!key.poll(500, true, out));
    assert(key.start(false, UINT32_MAX - 39));
    assert(key.poll(UINT32_MAX - 39, true, out) && out == 1);
    assert(!key.poll(39, true, out));
    assert(key.poll(40, true, out) && out == 0 && key.edges == 0);
    assert(key.start(true, 500) && key.poll(500, true, out));
    assert(!key.poll(501, false, out) && !key.poll(600, true, out));
    puts("PASS HID single/double, busy, rollover, subscription loss");
}

void actions() {
    Camera c;
    c.connect();
    c.press(Key::Shutter, photo, idle);
    c.expect(3);
    c.answer();
    c.expect(15);
    c.answer(idle);
    assert(!strcmp(c.control.result(), "Photo ACK"));
    c.press(Key::Mode, photo, idle);
    c.expect(7, setVideo);
    c.answer();
    c.state(video, idle);
    assert(!strcmp(c.control.result(), "Mode confirmed"));
    c.press(Key::Shutter, video, idle);
    c.expect(4);
    c.answer();
    c.expect(15);
    c.answer(recording);
    c.press(Key::Mode, video, recording);
    assert(c.control.ready() && c.control.takeFrame().empty());
    c.press(Key::Shutter, video, recording);
    c.expect(5);
    c.now += 10000;
    c.answer();
    c.expect(15);
    c.answer(idle);
    c.press(Key::Mode, video, idle);
    c.expect(7, setPhoto);
    c.answer();
    c.state(video, idle);
    assert(!strcmp(c.control.result(), "Check mode"));
    puts("PASS model, photo, video start/stop, mode write/readback, recording guard");
}

void blocked() {
    Camera wrong;
    wrong.control.begin(0);
    wrong.expect(8, {8, 48});
    wrong.answer(modelReply("Insta360 Ace Pro 30"));
    assert(wrong.control.failed() && wrong.control.takeFrame().empty());
    Camera bad;
    bad.connect();
    bad.press(Key::Shutter, {18, 3, 0xC0, 2, 100}, idle);
    assert(bad.control.takeFrame().empty());
    bad.press(Key::Shutter, photo, {10, 0});
    assert(bad.control.failed() && bad.control.takeFrame().empty());
    Camera late;
    late.connect();
    late.press(Key::Shutter, photo, idle);
    late.expect(3);
    late.control.receive({200, late.id - 1, {}}, ++late.now);
    assert(!late.control.ready() && late.control.takeFrame().empty());
    late.now += 5000;
    late.answer();
    assert(late.control.failed() && late.control.takeFrame().empty());
    assert(!late.control.press(Key::Shutter, late.now));
    Camera denied;
    denied.connect();
    denied.press(Key::Shutter, video, idle);
    denied.expect(4);
    denied.answer({}, 400);
    assert(denied.control.failed() && denied.control.takeFrame().empty());
    puts("PASS unknown model/mode, missing state, stale reply, timeout, rejection, no retry");
}
}  // namespace

static void ceShutter() {
    lab::CeShutter key;
    lab::CeShutter::Frame output{};
    const lab::CeShutter::Frame first = {{0xFC,0xEF,0xFE,0x86,0,3,1,2,0}};
    assert(key.take(1, 0xFFFFFF00u, output) && output == first);
    assert(!key.take(1, 393, output));
    assert(key.take(1, 394, output) && output[4] == 2);
    for (unsigned i = 2; i <= 128; ++i) {
        assert(key.take(1, 394 + (i-1)*650, output));
        assert(output[4] == uint8_t(2*i));
    }
    assert(key.take(2, 83000, output) && output == first);
    puts("PASS CE82 shutter, debounce, clock and sequence rollover, new subscription");
}

int main() {
    ceShutter();
    clicks();
    actions();
    blocked();
}
