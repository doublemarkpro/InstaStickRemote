// c++ -std=c++11 -Iinclude tests/mini_recording_test.cpp src/ucd2.cpp -o mini_recording_test
#include "mini_recording.h"
#include <cassert>
#include <cstdio>

using namespace mini_keys;

int main() {
    RecordingClock clock;
    const uint32_t start = UINT32_MAX - 800;
    uint8_t data[12] = {1};
    clock.setState(captureStatus(0, 1), start - 2000);
    clock.report({data, sizeof(data)});
    assert(clock.seconds(start) == 0);
    clock.setState(captureStatus(0, 2), start);
    assert(clock.seconds(start + 999) == 0);
    assert(clock.seconds(start + 1001) == 1);

    // Recorded CE81 events. Alternate 1024 and 975 ms delivery intervals.
    data[0] = 2;
    for (uint8_t i = 1; i <= 11; ++i) {
        const uint32_t now = start + uint32_t(i) * 1000 + (i % 2 ? 24 : -5);
        clock.setState(captureStatus(0, 2), now);
        data[4] = i;
        clock.report({data, sizeof(data)});
        assert(clock.seconds(now) == i);
    }
    data[4] = 9;
    clock.report({data, sizeof(data)});
    assert(clock.seconds(start + 11500) == 11);
    data[4] = 12;
    clock.report({data, 11});
    assert(clock.seconds(start + 11500) == 11);
    data[0] = 4;
    clock.report({data, sizeof(data)});
    assert(clock.seconds(start + 11600) == 11);
    clock.setState(captureStatus(0, 4), start + 11800);
    clock.report({data, sizeof(data)});
    assert(clock.seconds(start + 12000) == 0);
    clock.setState(captureStatus(0, 0), start + 13000);
    clock.setState(captureStatus(1, 2), start + 14000);
    assert(clock.seconds(start + 16000) == 0);
    clock.setState(captureStatus(0, 2), start + 17000);
    clock.setState(captureStatus(0, 2), start + 18000);
    assert(clock.seconds(start + 18000) == 1);
    data[0] = 2;
    data[4] = 0x10;
    data[5] = 0x0e;
    clock.report({data, sizeof(data)});
    assert(clock.seconds(start + 18000) == 3600);
    clock = {};
    assert(clock.state() == Capture::Unknown && clock.seconds(start + 19000) == 0);
    std::puts("PASS Mini CE81 clock, repeated 55, 63 jitter, saving, photo, restart, hour, wrap");
}
