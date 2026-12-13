// c++ -std=c++11 -Iinclude tests/mini_mode_read_test.cpp src/ucd2.cpp -o mini_mode_read_test
#include "mini_mode_read.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace ucd2;
namespace pb = ucd2::proto;

int main() {
    const auto frame = mini_mode::request(123);
    Receiver rx;
    Bytes packet;
    rx.append({frame.data(), 20});
    assert(!rx.next(packet));
    rx.append({frame.data() + 20, frame.size() - 20});
    assert(rx.next(packet) && packet[6] == 4);
    Message request{};
    assert(decodeMessage({packet.data() + packet[5], readLE32(packet.data() + 8)}, request));
    const uint8_t expected[] = {0x08, 0x28, 0x08, 0x29, 0x08, 0x0B, 0x08, 0x14};
    assert(request.id == 123 && request.code == 8 && request.body.size == sizeof(expected));
    assert(!std::memcmp(request.body.data, expected, sizeof(expected)));
    const auto second = mini_mode::request(2);
    rx.append(View(second));
    assert(rx.next(packet) && packet[7] == 2);
    assert(decodeMessage({packet.data() + packet[5], readLE32(packet.data() + 8)}, request));
    assert(request.id == 2 && request.code == 8 && request.body.size == sizeof(expected));
    assert(!std::memcmp(request.body.data, expected, sizeof(expected)));
    for (uint8_t i = 0; i < CameraModeCount; ++i) {
        const auto& spec = CameraModes[i];
        Bytes fields, body;
        pb::putVarint(body, 1, 40);
        pb::putVarint(body, 1, 41);
        if (spec.subMode) pb::putVarint(fields, spec.option, spec.subMode);
        pb::putVarint(fields, spec.option == 40 ? 41 : 40, 100);
        pb::putBytes(body, 2, View(fields));
        const Message reply{200, 123, View(body)};
        const auto result = mini_mode::response(reply, 123);
        assert(result.mode == static_cast<CameraMode>(i));
        assert(result.stats.battery == -1 && !result.stats.totalBytes);
        assert(mini_mode::response(reply, 122).mode == CameraMode::Unknown);
        assert(mini_mode::response({400, 123, View(body)}, 123).mode == CameraMode::Unknown);
    }
    Bytes body, fields;
    pb::putVarint(fields, 40, 100);
    pb::putBytes(body, 2, View(fields));
    assert(mini_mode::response({200, 123, View(body)}, 123).mode == CameraMode::Unknown);
    assert(mini_mode::response({200, 123, {}}, 123).mode == CameraMode::Unknown);

    // Captured option 20 for the active SD card. Both counters exceed 32 bits.
    const Bytes sd{8, 0, 16, 0x80, 0x80, 0xC8, 0xD2, 0x80, 6,
                  24, 0x80, 0x80, 0x80, 0xC8, 0xA4, 7, 32, 3};
    auto metadata = [](uint32_t level, const Bytes& storage, uint32_t id) {
        Bytes battery, options, data;
        pb::putVarint(battery, 2, level);
        pb::putBytes(options, 11, View(battery));
        pb::putBytes(options, 20, View(storage));
        pb::putBytes(data, 2, View(options));
        return mini_mode::response({200, id, View(data)}, 123);
    };
    const auto card = metadata(67, sd, 123);
    assert(card.mode == CameraMode::Unknown && card.stats.battery == 67);
    assert(card.stats.freeBytes == 206331576320ULL && card.stats.totalBytes == 250332839936ULL);
    assert(card.stats.location == 3);
    const auto other = metadata(67, sd, 124);
    assert(other.stats.battery == -1 && !other.stats.totalBytes);
    const auto full = metadata(0, {16, 0, 24, 1, 32, 2}, 123).stats;
    assert(full.battery == 0 && full.totalBytes == 1 && !full.freeBytes && full.location == 2);
    assert(metadata(101, sd, 123).stats.battery == -1);
    assert(!metadata(100, {16, 2, 24, 1}, 123).stats.totalBytes);
    assert(!metadata(100, {16, 0, 24, 0}, 123).stats.totalBytes);
    assert(!metadata(100, {24, 1}, 123).stats.totalBytes);
    std::puts("PASS GET_OPTIONS 40/41/11/20, fragmentation, modes, SD, internal, invalid/missing data, wrong id");
}
