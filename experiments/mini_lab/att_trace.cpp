#include <Arduino.h>
#include <NimBLEDevice.h>

// NimBLE-Arduino 1.4.3 dispatches these requests after stripping the ATT opcode.
// Log only discovery UUIDs and attribute handles, never write payloads. The
// original handler still owns the buffer, validation, permissions and reply.
namespace {
void trace(const char* op, uint16_t conn, const os_mbuf* om, uint8_t prefix, bool uuid) {
    uint8_t b[22];
    const auto len = OS_MBUF_PKTLEN(om);
    if (len < prefix || os_mbuf_copydata(om, 0, len > sizeof(b) ? sizeof(b) : len, b)) return;
    char id[37] = "";
    if (uuid && (len == prefix + 2 || len == prefix + 16)) {
        const NimBLEUUID requested(b + prefix, len - prefix, false);
        snprintf(id, sizeof(id), "%s", requested.toString().c_str());
    }
    const uint16_t first = b[0] | (b[1] << 8);
    if (prefix == 2) {
        Serial.printf("[ATT<-] conn=%u %s handle=%04X\n", conn, op, first);
    } else {
        const uint16_t last = b[2] | (b[3] << 8);
        const uint16_t type = prefix == 6 ? (b[4] | (b[5] << 8)) : 0;
        Serial.printf("[ATT<-] conn=%u %s range=%04X-%04X type=%04X uuid=%s\n",
                      conn, op, first, last, type, id);
    }
}
}  // namespace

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
TRACE_ATT(write, 2, false)
TRACE_ATT(write_no_rsp, 2, false)
