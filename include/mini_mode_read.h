#pragma once

#include "mini_mode_sync.h"
#include "ucd2.h"

namespace mini_mode {
// Only GET_OPTIONS. Neither a shutter nor a SET_OPTIONS frame is needed.
inline ucd2::Bytes request(uint32_t id) {
    // Mode, battery and active storage. Do not sum the other media (option 176).
    const uint8_t fields[] = {8, 40, 8, 41, 8, 11, 8, 20};
    const auto message = ucd2::makeMessage(8, id, {fields, sizeof(fields)});
    auto frame = ucd2::makeHeader(static_cast<uint8_t>(id), message.size());
    frame.insert(frame.end(), message.begin(), message.end());
    ucd2::appendChecksum(frame);
    return frame;
}

inline CameraMode decodeMode(ucd2::View body, ucd2::View fields) {
    namespace pb = ucd2::proto;
    uint64_t photo = 0, video = 0;
    if ((!pb::getVarint(fields, 40, photo) && !pb::containsVarint(body, 1, 40)) ||
        (!pb::getVarint(fields, 41, video) && !pb::containsVarint(body, 1, 41)))
        return CameraMode::Unknown;
    for (uint8_t i = 0; i < CameraModeCount; ++i) {
        const auto& spec = CameraModes[i];
        if ((spec.option == 40 && video == 100 && photo == spec.subMode) ||
            (spec.option == 41 && photo == 100 && video == spec.subMode))
            return static_cast<CameraMode>(i);
    }
    return CameraMode::Unknown;
}

inline Snapshot response(const ucd2::Message& message, uint32_t id) {
    namespace pb = ucd2::proto;
    Snapshot result;
    ucd2::View fields, battery, storage;
    if (message.code != 200 || !id || message.id != id ||
        !pb::getBytes(message.body, 2, fields)) return result;
    result.mode = decodeMode(message.body, fields);
    uint64_t level, freeBytes, totalBytes, location;
    if (pb::getBytes(fields, 11, battery) && pb::getVarint(battery, 2, level) && level <= 100)
        result.stats.battery = static_cast<int>(level);
    if (pb::getBytes(fields, 20, storage) && pb::getVarint(storage, 2, freeBytes) &&
        pb::getVarint(storage, 3, totalBytes) && totalBytes && freeBytes <= totalBytes) {
        result.stats.freeBytes = freeBytes;
        result.stats.totalBytes = totalBytes;
        if (pb::getVarint(storage, 4, location) && (location == 2 || location == 3))
            result.stats.location = static_cast<uint8_t>(location);
    }
    return result;
}
} // namespace mini_mode
