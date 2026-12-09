#include "camera_wake.h"

#include <NimBLEDevice.h>
#include <Preferences.h>
#include <cstring>

namespace camera_wake {

bool validSuffix(const String& suffix) {
    if (suffix.length() != 6) return false;
    for (size_t i = 0; i < suffix.length(); ++i) {
        const char c = suffix[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z'))) return false;
    }
    return true;
}

String loadSavedSuffix() {
    Preferences prefs;
    if (!prefs.begin("camera", true)) return {};
    String suffix = prefs.getString("suffix");
    if (!validSuffix(suffix)) return {};
    return suffix;
}

bool setAdvertisementData(NimBLEAdvertisementData& packet) {
    auto* advertising = NimBLEDevice::getAdvertising();
    if (advertising->isAdvertising()) return false;
    // NimBLE 1.x uses this setter to select a custom payload, but discards the
    // controller result. Confirm the write before starting the new advertisement.
    advertising->setAdvertisementData(packet);
    const auto payload = packet.getPayload();
    const int rc = ble_gap_adv_set_data(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    if (rc != 0) Serial.printf("[BLE] Advertising data rejected rc=%d\n", rc);
    return rc == 0;
}

bool startOrbit(const String& suffix) {
    if (!validSuffix(suffix)) return false;
    auto* advertising = NimBLEDevice::getAdvertising();
    if (advertising->isAdvertising()) return false;

    uint8_t data[] = {
        0x02, 0x01, 0x05, 0x1B, 0xFF, 0x4C, 0x00, 0x02, 0x15,
        0x09, 'O', 'R', 'B', 'I', 'T', 0x09, 0xFF, 0x0F, 0x00,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE4, 0x01
    };
    static_assert(sizeof(data) == 31, "ORBIT requires a 31-byte legacy advertisement");
    std::memcpy(data + 19, suffix.c_str(), 6);
    NimBLEAdvertisementData packet;
    packet.addData(reinterpret_cast<char*>(data), sizeof(data));
    advertising->setAdvertisementType(BLE_GAP_CONN_MODE_UND);
    advertising->setScanResponse(false);
    advertising->setMinInterval(160);
    advertising->setMaxInterval(160);
    return setAdvertisementData(packet) && advertising->start(OrbitDurationMs / 1000);
}

}  // namespace camera_wake
