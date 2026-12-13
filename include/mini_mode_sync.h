#pragma once
#include "camera_modes.h"

namespace mini_mode {
struct Stats {
    int battery = -1;
    uint8_t location = 0;
    uint64_t freeBytes = 0;
    uint64_t totalBytes = 0;
};

struct Snapshot {
    CameraMode mode = CameraMode::Unknown;
    Stats stats;
};

bool prepare(bool start);
bool active();
Snapshot take(uint16_t connection);
}
