#pragma once

#include <cstdint>
#include <string>

namespace mini_hid {

struct Status {
    bool available = false;
    bool advertising = false;
    bool linked = false;
    bool secure = false;
    bool subscribed = false;
    bool orbitAvailable = false;
    bool waking = false;
    bool syncing = false;
    bool wakeFailed = false;
};

enum class WakeResult { Hid, Orbit, Busy, NoTarget, Failed };

// Shared advertising format for the Mini Remote and optional lab variants.
struct PairingOptions {
    std::string manufacturerData;
    bool manufacturerInPrimary = false;
    bool centralFirst = false;
};
using ConfigurePairing = void (*)(const char* savedSuffix, PairingOptions& options);
using ExtendGatt = bool (*)();
using PrepareLink = bool (*)(bool start);

void configureM21(const char* savedSuffix, PairingOptions& options);
void begin(ConfigurePairing configure = nullptr, ExtendGatt extendGatt = nullptr, PrepareLink prepare = nullptr);
bool advertise(bool refresh = false);
bool useControllerAddress();
WakeResult sendWake(bool offlineOnly = false);
void update();
void stop();
bool released();
Status status();

}  // namespace mini_hid
