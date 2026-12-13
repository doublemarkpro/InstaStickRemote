#include <Arduino.h>
#include <atomic>
#include "peer.h"
#include "nimble/nimble/host/src/ble_att_priv.h"

// NimBLE-Arduino 1.4.3 dispatches these requests after stripping the ATT opcode.
// Log only discovery UUIDs and attribute handles, never write payloads. The
// original handler still owns the buffer, validation, permissions and reply.
namespace {
enum Counter {
    ReadGroup, FindType, Declarations, FindInfo, MapRead, MapBlob, MapType,
    RefRead, RefBlob, RefType, CccdWrite, CccdCommand, ReadMult, MapMult,
    RefMult, Prepare, Execute, Count
};
std::atomic<unsigned> counts[Count]{};

// A local read of a declaration returns the same structure exposed by service
// discovery. Do not invoke characteristic, report or descriptor value callbacks.
bool declaration(uint16_t handle, uint8_t* bytes, size_t prefix, ble_uuid_any_t& uuid) {
    os_mbuf* om = nullptr;
    if (ble_att_svr_read_local(handle, &om) != 0) return false;
    const auto len = OS_MBUF_PKTLEN(om);
    const bool ok = (len == prefix + 2 || len == prefix + 16) &&
                    !os_mbuf_copydata(om, 0, len, bytes) &&
                    !ble_uuid_init_from_buf(&uuid, bytes + prefix, len - prefix);
    os_mbuf_free_chain(om);
    return ok;
}

void traceMult(uint16_t conn, const os_mbuf* om) {
    ++counts[ReadMult];
    const unsigned len = OS_MBUF_PKTLEN(om);
    for (unsigned offset = 0; offset + 2 <= len; offset += 2) {
        uint8_t bytes[2];
        if (os_mbuf_copydata(om, offset, 2, bytes)) break;
        const uint16_t handle = bytes[0] | (bytes[1] << 8);
        const auto* entry = ble_att_svr_find_by_handle(handle);
        const uint16_t type = entry ? ble_uuid_u16(entry->ha_uuid) : 0;
        if (type == 0x2A4B) ++counts[MapMult];
        if (type == 0x2908) ++counts[RefMult];
        // Keep the host task responsive even for a long handle list.
        if (offset < 16 || type == 0xCE81 || type == 0xCE82)
            Serial.printf("[ATT<-] conn=%u read_mult %u/%u handle=%04X uuid16=%04X\n",
                          conn, offset / 2 + 1, len / 2, handle, type);
    }
}

void trace(const char* op, uint16_t conn, const os_mbuf* om, uint8_t prefix, bool uuid) {
    if (!strcmp(op, "read_mult")) return traceMult(conn, om);
    if (!strcmp(op, "exec_write")) {
        ++counts[Execute];
        Serial.printf("[ATT<-] conn=%u exec_write\n", conn);
        return;
    }
    uint8_t b[22];
    const auto len = OS_MBUF_PKTLEN(om);
    if (len < prefix || os_mbuf_copydata(om, 0, len > sizeof(b) ? sizeof(b) : len, b)) return;
    char id[37] = "";
    // Find By Type Value only carries a service UUID for service declarations.
    if (prefix == 6 && (b[5] != 0x28 || b[4] > 1)) uuid = false;
    if (uuid && (len == prefix + 2 || len == prefix + 16)) {
        const NimBLEUUID requested(b + prefix, len - prefix, false);
        snprintf(id, sizeof(id), "%s", requested.toString().c_str());
        if (!strcmp(op, "read_type")) {
            if (requested == NimBLEUUID(uint16_t(0x2A4B))) ++counts[MapType];
            if (requested == NimBLEUUID(uint16_t(0x2908))) ++counts[RefType];
            for (uint16_t code = 0x2800; code <= 0x2803; ++code)
                if (requested == NimBLEUUID(code)) ++counts[Declarations];
        }
    }
    const uint16_t first = b[0] | (b[1] << 8);
    const bool blob = !strcmp(op, "read_blob");
    const bool prepare = !strcmp(op, "prep_write");
    if (prefix == 2 || blob || prepare) {
        // Resolve the live server table. Repeated 2A4D characteristics make
        // position-based guesses about their descriptors unreliable.
        const auto* entry = ble_att_svr_find_by_handle(first);
        const uint16_t type = entry ? ble_uuid_u16(entry->ha_uuid) : 0;
        if (prepare) ++counts[Prepare];
        else if (blob || !strcmp(op, "read")) {
            if (type == 0x2A4B) ++counts[blob ? MapBlob : MapRead];
            if (type == 0x2908) ++counts[blob ? RefBlob : RefRead];
        } else if (type == 0x2902) {
            ++counts[!strcmp(op, "write") ? CccdWrite : CccdCommand];
        }
        Serial.printf("[ATT<-] conn=%u %s handle=%04X uuid16=%04X\n", conn, op, first, type);
    } else {
        if (!strcmp(op, "find_info")) ++counts[FindInfo];
        if (!strcmp(op, "find_type_value")) ++counts[FindType];
        if (!strcmp(op, "read_group_type")) ++counts[ReadGroup];
        const uint16_t last = b[2] | (b[3] << 8);
        const uint16_t type = prefix == 6 ? (b[4] | (b[5] << 8)) : 0;
        Serial.printf("[ATT<-] conn=%u %s range=%04X-%04X type=%04X uuid=%s\n",
                      conn, op, first, last, type, id);
    }
}
}  // namespace

namespace lab_att {
void reset() {
    for (auto& count : counts) count = 0;
}

void print() {
    // Count requests, including unsuccessful or range-limited searches.
    Serial.printf("[ATT<-] group=%u findType=%u decl=%u findInfo=%u CCCD(req/cmd)=%u/%u\n",
                  counts[ReadGroup].load(), counts[FindType].load(), counts[Declarations].load(),
                  counts[FindInfo].load(), counts[CccdWrite].load(), counts[CccdCommand].load());
    Serial.printf("[ATT<-] req(read/blob/type) 2A4B=%u/%u/%u 2908=%u/%u/%u\n",
                  counts[MapRead].load(), counts[MapBlob].load(), counts[MapType].load(),
                  counts[RefRead].load(), counts[RefBlob].load(), counts[RefType].load());
    Serial.printf("[ATT<-] read_mult=%u (2A4B=%u 2908=%u) prepare=%u execute=%u\n",
                  counts[ReadMult].load(), counts[MapMult].load(), counts[RefMult].load(),
                  counts[Prepare].load(), counts[Execute].load());
}

void dumpTable() {
    const uint16_t last = ble_att_svr_prev_handle();
    uint16_t owner = 0;
    unsigned services = 0, characteristics = 0;
    Serial.printf("[GATT] local table last=%04X\n", last);
    for (unsigned h = 1; h <= last; ++h) {
        const auto* entry = ble_att_svr_find_by_handle(h);
        if (!entry) continue;
        const uint16_t type = ble_uuid_u16(entry->ha_uuid);
        char id[BLE_UUID_STR_LEN];
        if (type == 0x2800 || type == 0x2803) {
            uint8_t bytes[3 + 16];
            ble_uuid_any_t uuid{};
            owner = 0;
            if (!declaration(h, bytes, type == 0x2803 ? 3 : 0, uuid)) {
                Serial.printf("[GATT] %04X declaration unavailable\n", h);
                continue;
            }
            ble_uuid_to_str(&uuid.u, id);
            if (type == 0x2800) {
                Serial.printf("[GATT] S%u %04X service=%s\n", ++services, h, id);
            } else {
                owner = bytes[1] | (bytes[2] << 8);
                Serial.printf("[GATT] C%u %04X value=%04X uuid=%s props=%02X\n",
                              ++characteristics, h, owner, id, bytes[0]);
            }
            continue;
        }
        if (type == 0x2801 || type == 0x2802) owner = 0;
        if (h == owner) continue;  // Value handle was printed with its declaration.
        Serial.printf("[GATT] %04X uuid=%s owner=%04X att=%02X\n",
                      h, ble_uuid_to_str(entry->ha_uuid, id), owner, entry->ha_flags);
    }
    Serial.printf("[GATT] end services=%u characteristics=%u\n", services, characteristics);
}
}  // namespace lab_att

#define TRACE_ATT(name, prefix, uuid) \
    extern "C" int __real_ble_att_svr_rx_##name(uint16_t, os_mbuf**); \
    extern "C" int __wrap_ble_att_svr_rx_##name(uint16_t conn, os_mbuf** om) { \
        trace(#name, conn, *om, prefix, uuid); \
        return __real_ble_att_svr_rx_##name(conn, om); \
    }
TRACE_ATT(find_type_value, 6, true)
TRACE_ATT(read_group_type, 4, true)
TRACE_ATT(read_type, 4, true)
TRACE_ATT(find_info, 4, false)
TRACE_ATT(read, 2, false)
TRACE_ATT(read_blob, 4, false)
TRACE_ATT(read_mult, 4, false)
TRACE_ATT(write, 2, false)
TRACE_ATT(write_no_rsp, 2, false)
TRACE_ATT(prep_write, 4, false)
TRACE_ATT(exec_write, 1, false)
