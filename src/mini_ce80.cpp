#include "mini_ce80.h"
#include "mini_hid_probe.h"
#include "mini_recording.h"
#include <NimBLEDevice.h>
#include <atomic>

namespace {
NimBLECharacteristic *commands, *events, *info;
std::atomic<uint16_t> activeHandle{BLE_HS_CONN_HANDLE_NONE};
std::atomic<unsigned> writes{0}, frames{0}, hello{0}, reads{0}, enables{0}, restores{0};
std::atomic<bool> notifying{false};
std::atomic<bool> explicitSubscription{false};
std::atomic<bool> awaitingOff{false}, asleep{false};
std::atomic<uint32_t> offRequestedAt{0};
bool acceptReconnect = false;
std::atomic<uint32_t> revision{0};
std::atomic<CameraMode> reported{CameraMode::Unknown};
portMUX_TYPE statsLock = portMUX_INITIALIZER_UNLOCKED;
mini_mode::Stats linkStats;
mini_keys::RecordingClock timer;
std::atomic<unsigned> markEvents{0};

// The storage counters and timer cross from the BLE host to the display task.
void setStats(const mini_mode::Stats& value) {
    portENTER_CRITICAL(&statsLock);
    linkStats = value;
    portEXIT_CRITICAL(&statsLock);
}

void resetCameraState() {
    reported = CameraMode::Unknown;
    portENTER_CRITICAL(&statsLock);
    timer = {};
    linkStats = {};
    portEXIT_CRITICAL(&statsLock);
}

// Only classify complete frames. Never copy the camera's serial to the log.
class Access : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic* c, ble_gap_conn_desc* peer) override {
        if (c != commands || peer->conn_handle != activeHandle) return;
        const auto data = c->getValue();
        const auto* p = data.data();
        const bool match = data.size() >= 6 && p[0] == 0xFE && p[1] == 0xEF &&
                           p[2] == 0xFE && data.size() == 6u + p[5];
        if (match) {
            ++frames;
            if (p[3] == 7 && p[5] == 6) ++hello;
            // Seen just before remote disconnect. Stop held keys immediately.
            if (p[3] == 0x61 && p[5] == 0) {
                explicitSubscription = false;
                hello = 0;
                resetCameraState();
                ++revision;
            }
            if (p[3] == 0x56 && p[5] == 1) {
                // On this camera a power hold produces 56 before the display
                // turns off, and the BLE link can remain fully subscribed.
                if (awaitingOff.exchange(false) && millis() - offRequestedAt.load() < 4500) {
                    asleep = true;
                    resetCameraState();
                }
                Serial.printf("[CE80] status56=%02X standby=%u\n", p[6], unsigned(asleep.load()));
            } else if (p[3] == 0x55 && p[5] == 7) {
                if (p[7] != 0) asleep = false;
                const auto next = mini_keys::captureStatus(p[6], p[7]);
                const uint32_t now = millis();
                portENTER_CRITICAL(&statsLock);
                timer.setState(next, now);
                portEXIT_CRITICAL(&statsLock);
                Serial.printf("[CE80] status55=%02X %02X %02X %02X %02X %02X %02X\n",
                              p[6], p[7], p[8], p[9], p[10], p[11], p[12]);
            } else if (p[3] == 0x63 && p[5] == 12) {
                portENTER_CRITICAL(&statsLock);
                timer.report({p + 6, p[5]});
                portEXIT_CRITICAL(&statsLock);
                Serial.printf("[CE80] status63 phase=%lu camera=%lu timer=%lu\n",
                              (unsigned long)ucd2::readLE32(p + 6), (unsigned long)ucd2::readLE32(p + 10),
                              (unsigned long)ce80::recordingSeconds());
            } else if (p[3] == 0xA7 && !p[5]) {
                ++markEvents;
                Serial.println("[CE80] CE81 event A7");
            } else if (p[3] == 0x52 && p[5] == 1) {
                reported = mini_keys::reportedMode(p[6]);
                Serial.printf("[CE80] status52=%02X\n", p[6]);
            } else if (p[3] == 0x72 && p[5] == 4) {
                Serial.printf("[CE80] status72=%02X %02X %02X %02X\n", p[6], p[7], p[8], p[9]);
            } else {
                Serial.printf("[CE80] CE81 write bytes=%u frameType=%02X\n", unsigned(data.size()), p[3]);
            }
        } else {
            Serial.printf("[CE80] CE81 write bytes=%u unclassified\n", unsigned(data.size()));
        }
        ++writes; // Publish the counter after the corresponding state.
    }

    void onRead(NimBLECharacteristic* c, ble_gap_conn_desc* peer) override {
        if (c != info || peer->conn_handle != activeHandle) return;
        ++reads;
        Serial.println("[CE80] CE83 read");
    }
} accessLog;
}  // namespace

namespace ce80 {
void begin() {
    // The daily remote also supports cached GATT discovery on reconnect.
    // Mini Lab registers install() directly and keeps its strict 07 test.
    acceptReconnect = true;
    NimBLEDevice::init("Insta360 Mini Remote");
    NimBLEDevice::setCustomGapHandler([](ble_gap_event* event, void*) -> int {
        if (!mini_mode::active()) observe(*event);
        return 0;
    });
    mini_hid::begin(mini_hid::configureM21, install, mini_mode::prepare);
}

bool install() {
    // Accessory-side layout observed on the X4 GPS Remote. The Mini's
    // implementation is unknown. Preserve the existing HID report layout.
    auto* service = NimBLEDevice::getServer()->createService(NimBLEUUID(uint16_t{0xCE80}));
    if (!service) return false;
    commands = service->createCharacteristic(uint16_t{0xCE81}, NIMBLE_PROPERTY::WRITE |
        NIMBLE_PROPERTY::WRITE_NR | NIMBLE_PROPERTY::WRITE_ENC);
    events = service->createCharacteristic(uint16_t{0xCE82}, NIMBLE_PROPERTY::NOTIFY);
    info = service->createCharacteristic(uint16_t{0xCE83}, NIMBLE_PROPERTY::READ);
    if (!commands || !events || !info) return false;
    commands->setCallbacks(&accessLog);
    info->setCallbacks(&accessLog);
    const uint8_t version[] = {0x01, 0x02}; // GPS example's 0x0201, little endian
    info->setValue(version, sizeof(version));
    return service->start();
}

void observe(const ble_gap_event& event) {
    if (event.type == BLE_GAP_EVENT_CONNECT && event.connect.status == 0) {
        ++revision;
        writes = frames = hello = reads = enables = restores = 0;
        resetCameraState();
        awaitingOff = asleep = false;
        explicitSubscription = false;
        notifying = false;
        activeHandle = event.connect.conn_handle;
        if (acceptReconnect) {
            const auto initial = mini_mode::take(event.connect.conn_handle);
            reported = initial.mode;
            setStats(initial.stats);
        }
    } else if (event.type == BLE_GAP_EVENT_DISCONNECT) {
        activeHandle = BLE_HS_CONN_HANDLE_NONE;
        resetCameraState();
        awaitingOff = asleep = false;
        explicitSubscription = false;
        notifying = false;
        ++revision;
    } else if (event.type == BLE_GAP_EVENT_SUBSCRIBE && events) {
        const auto& sub = event.subscribe;
        if (sub.conn_handle != activeHandle || sub.attr_handle != events->getHandle()) return;
        if (!sub.cur_notify) {
            explicitSubscription = false;
            resetCameraState();
        }
        else if (sub.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE) explicitSubscription = true;
        notifying = sub.cur_notify;
        if (sub.cur_notify != sub.prev_notify) ++revision;
        if (sub.cur_notify && !sub.prev_notify) {
            if (sub.reason == BLE_GAP_SUBSCRIBE_REASON_WRITE) ++enables;
            if (sub.reason == BLE_GAP_SUBSCRIBE_REASON_RESTORE) ++restores;
        }
        Serial.printf("[CE80] CE82 notify=%u reason=%u\n", sub.cur_notify, sub.reason);
    } else if (event.type == BLE_GAP_EVENT_NOTIFY_TX && event.notify_tx.status && events &&
               event.notify_tx.attr_handle == events->getHandle() &&
               event.notify_tx.conn_handle == activeHandle) {
        Serial.printf("[CE80] CE82 local TX status=%d\n", event.notify_tx.status);
    }
}

bool subscribed() { return notifying && activeHandle != BLE_HS_CONN_HANDLE_NONE; }
bool standby() { return asleep.load(); }
mini_keys::Capture capture() {
    portENTER_CRITICAL(&statsLock);
    const auto value = timer.state();
    portEXIT_CRITICAL(&statsLock);
    return value;
}
CameraMode mode() { return reported.load(); }
mini_mode::Stats stats() {
    portENTER_CRITICAL(&statsLock);
    const auto copy = linkStats;
    portEXIT_CRITICAL(&statsLock);
    return copy;
}
uint32_t recordingSeconds() {
    portENTER_CRITICAL(&statsLock);
    const auto copy = timer;
    portEXIT_CRITICAL(&statsLock);
    return copy.seconds(millis());
}
unsigned replies() { return writes.load(); }
unsigned marks() { return markEvents.load(); }
bool ready() {
    // An active CCCD write can precede encryption on a paired reconnect.
    // A restored CCCD alone is insufficient. send() always checks link security.
    return subscribed() && (hello.load() != 0 || (acceptReconnect && explicitSubscription));
}
uint32_t epoch() { return revision.load(); }

bool send(const mini_keys::Frame& packet, uint32_t expectedEpoch) {
    const uint16_t conn = activeHandle;
    ble_gap_conn_desc desc{};
    if (!ready() || epoch() != expectedEpoch ||
        ble_gap_conn_find(conn, &desc) || !desc.sec_state.bonded || !desc.sec_state.encrypted)
        return false;
    os_mbuf* om = ble_hs_mbuf_from_flat(packet.data(), packet.size());
    if (!om) return false;
    if (!ready() || activeHandle != conn || epoch() != expectedEpoch) {
        os_mbuf_free_chain(om);
        return false;
    }
    if (packet[8] == 3 && !asleep) {
        offRequestedAt = millis();
        awaitingOff = true;
    }
    const int rc = ble_gatts_notify_custom(conn, events->getHandle(), om);
    if (packet[8] != 3 || rc)
        Serial.printf("[CE80] CE82 seq=%u button=%02X state=%02X rc=%d\n", packet[4], packet[7], packet[8], rc);
    return rc == 0;
}

void print() {
    Serial.printf("[CE80] CE81 writes=%u frames=%u type07=%u CE82 notify=%u enable/restore=%u/%u CE83 reads=%u\n",
                  writes.load(), frames.load(), hello.load(), unsigned(notifying.load()),
                  enables.load(), restores.load(), reads.load());
    const auto* spec = cameraModeSpec(mode());
    const auto values = stats();
    Serial.printf("[CE80] mode=%s battery=%d location=%u free=%llu total=%llu recording=%u seconds=%lu\n",
                  spec ? spec->label : "unknown", values.battery, values.location,
                  (unsigned long long)values.freeBytes, (unsigned long long)values.totalBytes,
                  unsigned(capture() == mini_keys::Capture::Recording), (unsigned long)recordingSeconds());
}

const char* status() {
    if (ready()) return "CE82 + CE81 07";
    if (notifying) return "CE82 wait for 07";
    if (writes) return "CE81 written";
    if (reads) return "CE83 read";
    return "CE80 waiting";
}
}  // namespace ce80
