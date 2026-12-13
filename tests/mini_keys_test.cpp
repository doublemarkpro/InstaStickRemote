// Host test: c++ -std=c++11 -Iinclude tests/mini_keys_test.cpp -o mini_keys_test
#include "mini_keys.h"
#include <cassert>
#include <cstdio>

using namespace mini_keys;

namespace {
struct Input {
    Button key;
    Context context = Context::Ready;
    uint32_t epoch = 1;

    Action at(uint32_t now, bool press = false, bool release = false) {
        return key.poll(now, context, epoch, press, release);
    }
    void press(uint32_t now) { assert(at(now, true) == Action::None); }
    void release(uint32_t now) { assert(at(now, false, true) == Action::None); }
    void tap(uint32_t now) { press(now); release(now + 40); }
};

void singleAndDouble(uint32_t start) {
    Input one;
    one.tap(start);
    const uint32_t due = start + 40 + Button::DoubleMs;
    assert(one.key.pending());
    assert(one.at(due - 1) == Action::None);
    assert(one.at(due) == Action::Shutter);
    assert(!one.key.pending());
    assert(one.at(due + 2000) == Action::None);

    // Second press is within the window. Its release may be outside.
    Input two;
    two.tap(start);
    two.press(due - 1);
    assert(two.at(due) == Action::None);
    assert(two.at(due + 70, false, true) == Action::ModeMark);
    assert(!two.key.pending());
    assert(two.at(due + Button::DoubleMs + 100) == Action::None);

    Input late;
    late.tap(start);
    assert(late.at(due, true) == Action::Shutter);
    late.release(due + 50);
    assert(late.at(due + 50 + Button::DoubleMs) == Action::Shutter);
    assert(!late.key.pending());

    // Holding the second press must not trigger shutdown or a delayed shutter.
    Input mixed;
    mixed.tap(start);
    mixed.press(start + 100);
    assert(mixed.at(start + 2100) == Action::None);
    mixed.release(start + 2200);
    assert(mixed.at(start + 3000) == Action::None);
    assert(!mixed.key.pending());
}

void hold(uint32_t start) {
    for (uint32_t duration : {Button::TapLimitMs, Button::HoldMs - 1}) {
        Input ignored;
        ignored.press(start);
        ignored.release(start + duration);
        assert(!ignored.key.pending());
        assert(ignored.at(start + duration + 2500) == Action::None);
    }
    Input held;
    held.press(start);
    assert(held.at(start + 1999) == Action::None);
    const uint32_t begin = start + 2000;
    unsigned frames = 0;
    for (uint32_t i = 0; i <= 2050; ++i) {
        // Release after the threshold. New taps during shutdown are ignored.
        const Action result = held.at(begin + i, i == 111, i == 1 || i == 128);
        if (i < 2000 && i % 20 == 0) {
            assert(result == Action::PowerHold);
            ++frames;
        } else {
            assert(result == Action::None);
        }
        assert(held.key.poweringOff() == (i < 2000));
    }
    assert(frames == 100 && !held.key.pending());
    assert(held.at(begin + 3000) == Action::None);

    Input slow;
    slow.press(start);
    assert(slow.at(begin, false, true) == Action::PowerHold);
    assert(slow.at(begin + 1920) == Action::PowerHold);
    assert(slow.at(begin + 1920) == Action::None);
    assert(slow.at(begin + 2300) == Action::None);
    assert(!slow.key.pending());
}

void cancellation() {
    for (int stage = 0; stage < 4; ++stage) {
        for (int reason = 0; reason < 4; ++reason) {
            Input in;
            in.press(0);
            if (stage == 1 || stage == 2) in.release(40);
            if (stage == 2) in.press(100);
            if (stage == 3) assert(in.at(2000) == Action::PowerHold);
            assert(in.key.pending());
            switch (reason) {
                case 0: in.key.cancel(); break;
                case 1: in.context = Context::Offline; break;
                case 2: in.context = Context::Disabled; break;
                case 3: ++in.epoch; break; // Reused connection handle or new CCCD.
            }
            // Invalidate even if the next event coincides with a pending action.
            const uint32_t now = stage == 3 ? 2020 : 360;
            assert(in.at(now) == Action::None);
            assert(!in.key.pending());
            in.context = Context::Ready;
            in.release(now + 10);
            assert(in.at(now + 3000) == Action::None);
            in.tap(now + 4000);
            assert(in.at(now + 4400) == Action::Shutter);
        }
    }
}

void wakeAndScreen() {
    Input in;
    in.context = Context::Disabled;
    in.press(0);
    assert(!in.key.pending());
    in.context = Context::Ready; // The press that lit the display cannot shoot.
    in.release(50);
    assert(in.at(500) == Action::None);
    in.context = Context::Offline;
    in.press(600);
    assert(in.at(650, false, true) == Action::Wake);
    assert(!in.key.pending());
    in.press(800);
    assert(in.at(2900) == Action::Wake);
    in.release(3000);
    assert(in.at(3500) == Action::None);
    in.press(4000);
    in.context = Context::Ready;
    in.release(4050);
    assert(in.at(5000) == Action::None);
    in.context = Context::Standby;
    in.tap(5100);
    assert(in.at(5600) == Action::None);
    in.press(5700);
    assert(in.at(7699) == Action::None);
    assert(in.at(7700) == Action::Wake);
    assert(!in.key.poweringOff());
    in.context = Context::Ready;
    in.release(8100);
    assert(in.at(9000) == Action::None);
}

void modePicker(uint32_t start) {
    assert(captureStatus(0,0) == Capture::Idle);
    assert(captureStatus(0,1) == Capture::Starting);
    assert(captureStatus(0,2) == Capture::Recording);
    assert(captureStatus(0,4) == Capture::Busy);
    assert(captureStatus(1,2) == Capture::Busy);
    assert(reportedMode(0x00) == CameraMode::Video);
    assert(reportedMode(0x0B) == CameraMode::Photo);
    assert(reportedMode(0x08) == CameraMode::FreeFrame);
    assert(reportedMode(0x07) == CameraMode::Unknown);
    using E = ModeAdvance::Event;
    ModeAdvance menu;
    auto step = [&](uint32_t t, unsigned n) {
        return menu.poll(start + t, 1, n, Capture::Idle, true);
    };
    for (auto state : {Capture::Idle, Capture::Unknown}) {
        menu.arm(start, 1, 4, state);
        assert(step(479, 4) == E::None);
        assert(step(480, 4) == E::Next);
        // No additional key regardless of menu length, order, or cold start.
        assert(step(960, 4) == E::None);
        assert(step(1500, 4) == E::None);
        assert(menu.pending());
        assert(step(4200, 6) == E::None); // 52, 72 received together
        assert(!menu.pending());
        assert(step(4680, 6) == E::None);
        assert(step(5160, 6) == E::None);
        assert(step(6000, 8) == E::None); // independent touchscreen change
    }
    menu.arm(start, 1, 4, Capture::Unknown);
    assert(step(480, 4) == E::Next);
    assert(step(7487, 4) == E::None && menu.pending());
    assert(step(7488, 5) == E::None && !menu.pending()); // delayed first 52
    menu.arm(start, 1, 4, Capture::Idle);
    assert(step(480, 4) == E::Next);
    const uint32_t deadline = 480 + ModeAdvance::ConfirmationMs;
    assert(step(deadline - 1, 4) == E::None);
    assert(step(deadline, 4) == E::Timeout);
    assert(!menu.pending());
    assert(step(deadline + 1000, 4) == E::None);
    for (auto state : {Capture::Starting, Capture::Recording, Capture::Busy}) {
        menu.arm(start, 1, 4, state);
        assert(step(500, 4) == E::None);
        menu.arm(start, 1, 4, Capture::Idle);
        assert(menu.poll(start + 480, 1, 4, state, true) == E::None);
        assert(!menu.pending());
    }
    menu.arm(start, 1, 4, Capture::Unknown);
    assert(step(500, 5) == E::None); // A7 or another status received
    menu.arm(start, 1, 4, Capture::Unknown);
    assert(menu.poll(start + 500, 2, 4, Capture::Unknown, true) == E::None);
    menu.arm(start, 1, 4, Capture::Idle);
    assert(menu.poll(start + 500, 1, 4, Capture::Idle, false) == E::None);
    menu.arm(start, 1, 4, Capture::Idle);
    assert(step(950, 4) == E::Timeout);
}
void frames() {
    const uint8_t sequence[] = {0, 2, 254, 255};
    for (uint8_t seq : sequence) {
        const Frame shutter = {{0xFC, 0xEF, 0xFE, 0x86, seq, 3, 1, 2, 0}};
        const Frame mode = {{0xFC, 0xEF, 0xFE, 0x86, seq, 3, 1, 2, 1}};
        const Frame power = {{0xFC, 0xEF, 0xFE, 0x86, seq, 3, 1, 0, 3}};
        assert(encode(Action::Shutter, seq) == shutter);
        assert(encode(Action::ModeMark, seq) == mode);
        assert(encode(Action::PowerHold, seq) == power);
        assert(encode(Action::Wake, seq) == Frame{});
        assert(encode(Action::None, seq) == Frame{});
    }
}
}  // namespace

int main() {
    for (uint32_t start : {0u, 0xffffff00u, 0xfffff800u}) {
        singleAndDouble(start);
        hold(start);
        modePicker(start);
    }
    cancellation();
    wakeAndScreen();
    frames();
    std::puts("PASS Mini A gestures, rollover, cancellation, wake, CE82, mode reports and one-step picker");
}
