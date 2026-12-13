#pragma once

#include <cstdint>

namespace display_power {
// Indices are stored in stick-ui/screen. Append future choices at the end.
constexpr uint8_t Linked = 0;
constexpr uint8_t Always = 1;
struct Preset {
    const char* label;
    uint32_t timeoutMs;
};
constexpr Preset Presets[] = {
    {"Linked", 30000}, {"Always", 0}, {"15s", 15000},
    {"30s", 30000}, {"1m", 60000}, {"2m", 120000}
};
constexpr uint8_t Count = sizeof(Presets) / sizeof(Presets[0]);
constexpr uint32_t AutoOffMs = 300000;

inline uint8_t checked(uint8_t index) { return index < Count ? index : Linked; }

enum class Action { KeepAwake, Idle, BacklightOff, PowerOff };
inline Action decide(uint8_t index, uint32_t idleMs, bool ready, bool busy, bool allowPowerOff) {
    index = checked(index);
    if (busy || index == Always || (index == Linked && ready)) return Action::KeepAwake;
    if (allowPowerOff && idleMs >= AutoOffMs) return Action::PowerOff;
    return idleMs >= Presets[index].timeoutMs ? Action::BacklightOff : Action::Idle;
}
} // namespace display_power
