#pragma once

#include <NimBLEDevice.h>

namespace ble_controller {
// The camera knows the public address as its paired Mini Remote. Use a
// separate local address when acting as its UCD2 client, without deleting
// the remote bond or changing the saved camera address.
inline bool selectAddress() {
    ble_addr_t local{};
    if (ble_hs_id_gen_rnd(0, &local) || ble_hs_id_set_rnd(local.val)) return false;
    NimBLEDevice::setDeviceName("StickS3-Remote");
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_RANDOM);
    return true;
}

inline bool findBond(const String& address, NimBLEAddress& target) {
    if (address.length() != 17) return false;
    const int count = NimBLEDevice::getNumBonds();
    for (int i = 0; i < count; ++i) {
        const auto peer = NimBLEDevice::getBondedAddress(i);
        if (address == peer.toString().c_str()) {
            target = peer;
            return true;
        }
    }
    return false;
}
} // namespace ble_controller
