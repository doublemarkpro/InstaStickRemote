#pragma once

namespace mini_hid {

struct Status {
    bool available = false;
    bool advertising = false;
    bool linked = false;
    bool secure = false;
    bool subscribed = false;
    bool orbitAvailable = false;
    bool waking = false;
    bool wakeFailed = false;
};

enum class WakeResult { Hid, Orbit, Busy, NoTarget, Failed };

void begin();
bool advertise();
WakeResult sendWake();
void update();
void stop();
Status status();

}  // namespace mini_hid
