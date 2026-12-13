// c++ -std=c++11 -Iinclude tests/display_power_test.cpp -o display_power_test
#include "display_power.h"
#include <cassert>
#include <cstdio>

using namespace display_power;

int main() {
    assert(checked(Count) == Linked && checked(255) == Linked);
    assert(decide(Linked, 29999, false, false, true) == Action::Idle);
    assert(decide(Linked, 30000, false, false, true) == Action::BacklightOff);
    assert(decide(Linked, AutoOffMs, false, false, true) == Action::PowerOff);
    assert(decide(Linked, AutoOffMs, false, false, false) == Action::BacklightOff); // Standby
    assert(decide(Linked, 30000, true, false, true) == Action::KeepAwake);
    assert(decide(Linked, AutoOffMs, true, false, true) == Action::KeepAwake);
    assert(decide(255, AutoOffMs, true, false, true) == Action::KeepAwake);
    assert(decide(Always, UINT32_MAX, false, false, true) == Action::KeepAwake);
    assert(decide(Always, UINT32_MAX, true, false, true) == Action::KeepAwake);
    const uint32_t times[] = {30000, 0, 15000, 30000, 60000, 120000};
    static_assert(sizeof(times) / sizeof(times[0]) == Count, "Check all presets");
    for (uint8_t i = 0; i < Count; ++i) {
        assert(checked(i) == i && Presets[i].timeoutMs == times[i]);
        assert(decide(i, UINT32_MAX, false, true, true) == Action::KeepAwake); // capture/sync
        if (i <= Always) continue;
        const uint32_t start = 0xffffff00u;
        const uint32_t now = start + times[i];
        assert(decide(i, now - start - 1, true, false, false) == Action::Idle);
        assert(decide(i, now - start, true, false, false) == Action::BacklightOff);
        assert(decide(i, AutoOffMs, true, false, false) == Action::BacklightOff);
        assert(decide(i, AutoOffMs, false, false, true) == Action::PowerOff);
    }
    std::puts("PASS 6 display settings, invalid NVS, 30s/5min, standby, active work and millis rollover");
}
