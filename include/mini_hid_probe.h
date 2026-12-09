#pragma once

namespace mini_hid {

struct Status {
    bool available = false;
    bool advertising = false;
    bool linked = false;
    bool secure = false;
    bool subscribed = false;
};

void begin();
bool advertise();
bool sendWake();
void update();
void stop();
Status status();

}  // namespace mini_hid
