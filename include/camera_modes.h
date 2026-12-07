#pragma once

#include <stdint.h>

enum class CameraMode : uint8_t {
    Video, Photo, PureVideo, FreeFrame, Timelapse, TimeShift, Loop, SlowMotion, Interval, Starlapse,
    Count, Unknown = Count
};

struct CameraModeSpec {
    const char* label;
    const char* heading;
    uint16_t option;
    uint8_t subMode;
    uint8_t functionMode;
    uint8_t start;
    uint8_t stop;
    uint8_t timelapseType;
};

constexpr CameraModeSpec CameraModes[] = {
    {"Video",       "Normal",      41, 0,  7,  4,  5,  0},
    {"Photo",       "Single",      40, 0,  6,  3,  0,  0},
    {"PureVideo",   "PureVideo",   41, 11, 27, 4,  5,  0},
    {"FreeFrame",   "FreeFrame",   41, 5,  16, 4,  5,  0},
    {"Timelapse",   "Timelapse",   41, 2,  11, 22, 23, 3},
    {"TimeShift",   "TimeShift",   41, 4,  12, 61, 62, 0},
    {"Loop",        "Loop",        41, 6,  17, 69, 70, 0},
    {"Slow Motion", "Slow Motion", 41, 9,  21, 4,  5,  0},
    {"Interval",    "Interval",    40, 2,  3,  22, 23, 2},
    {"Starlapse",   "Starlapse",   40, 7,  18, 22, 23, 5},
};
constexpr uint8_t CameraModeCount = sizeof(CameraModes) / sizeof(CameraModes[0]);
static_assert(CameraModeCount == static_cast<uint8_t>(CameraMode::Count), "Camera mode table is incomplete");

inline const CameraModeSpec* cameraModeSpec(CameraMode mode) {
    const auto index = static_cast<uint8_t>(mode);
    return index < CameraModeCount ? &CameraModes[index] : nullptr;
}
