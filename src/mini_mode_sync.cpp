#include "mini_mode_sync.h"
#include "mini_mode_read.h"
#include "mini_hid_probe.h"
#include "config.h"
#include "ble_controller.h"
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <atomic>

// This camera accepts GET_OPTIONS as a peripheral, not over an incoming
// Mini link. Use the sole link slot briefly before starting the advertiser.
namespace mini_mode {
namespace {
NimBLEClient* client = nullptr;
NimBLEAddress target;
std::atomic<bool> busy{false}, finished{false};
bool afterWake = false;
bool timedOut = false;
uint32_t started, measured;
Snapshot initial;
struct Packet {
    uint16_t size;
    uint8_t data[514];
};
QueueHandle_t queue = nullptr;

void receive(NimBLERemoteCharacteristic*, uint8_t* data, size_t size, bool) {
    Packet part;
    if (!size || size > sizeof(part.data)) return;
    part.size = size;
    memcpy(part.data, data, size);
    xQueueSend(queue, &part, 0);
}

Snapshot readCamera() {
    if (!client->connect(target)) {
        Serial.printf("[MODE] Camera unavailable rc=%d\n", client->getLastError());
        return {};
    }
    auto* service = client->getService(INSTA_SERVICE_UUID_PRIMARY);
    auto* tx = service ? service->getCharacteristic(INSTA_WRITE_UUID_PRIMARY) : nullptr;
    auto* rx = service ? service->getCharacteristic(INSTA_NOTIFY_UUID_PRIMARY) : nullptr;
    auto* cccd = rx ? rx->getDescriptor(NimBLEUUID(uint16_t{0x2902})) : nullptr;
    if (!tx || !tx->canWrite() || !rx || !rx->canNotify() || !cccd ||
        !rx->subscribe(true, receive, true)) {
        Serial.println("[MODE] BE82 unavailable");
        return {};
    }
    // A fresh UCD2 session begins at message 1, sequence 1.
    uint32_t id = 1;
    const auto frame = request(id);
    vTaskDelay(pdMS_TO_TICKS(afterWake ? 800 : 120));
    Serial.println("[MODE] GET_OPTIONS 40/41/11/20");
    if (client->getMTU() < frame.size() + 3 || !tx->writeValue(frame.data(), frame.size(), true))
        return {};

    ucd2::Receiver buffer;
    ucd2::Bytes reply;
    Packet part;
    const uint32_t sent = millis();
    while (client->isConnected() && millis() - sent < 2800) {
        // Retry this read only, within the original pre-read window. Either
        // transaction may return first. Never release a live Mini to resync.
        if (id == 1 && millis() - sent >= 1350) {
            const auto retry = request(++id);
            const bool queued = tx->writeValue(retry.data(), retry.size(), false);
            Serial.printf("[MODE] GET_OPTIONS retry 1/1 queued=%u\n", queued);
        }
        if (xQueueReceive(queue, &part, pdMS_TO_TICKS(30)) != pdTRUE) continue;
        buffer.append({part.data, part.size});
        while (buffer.next(reply)) {
            if (reply[5] != ucd2::PlainHeaderSize || reply[6] != 4) continue;
            ucd2::Message message{};
            if (!ucd2::decodeMessage({reply.data() + reply[5], ucd2::readLE32(reply.data() + 8)}, message)) continue;
            if (message.id && message.id <= id && message.code < 8192)
                return response(message, message.id);
        }
    }
    return {};
}

void worker(void*) {
    initial = readCamera();
    measured = millis();
    const auto* spec = cameraModeSpec(initial.mode);
    Serial.printf("[MODE] read=%s battery=%d location=%u free=%llu total=%llu elapsed=%lu ms\n",
                  spec ? spec->label : "unavailable", initial.stats.battery, initial.stats.location,
                  (unsigned long long)initial.stats.freeBytes, (unsigned long long)initial.stats.totalBytes,
                  (unsigned long)(measured - started));
    if (client->isConnected()) client->disconnect();
    finished = true;
    vTaskDelete(nullptr);
}

bool savedCamera() {
    Preferences prefs;
    if (!prefs.begin("camera", true)) return false;
    const auto address = prefs.getString("address");
    prefs.end();
    return ble_controller::findBond(address, target);
}
} // namespace

bool active() { return busy.load(); }

bool prepare(bool start) {
    if (busy) {
        if (finished && !client->isConnected()) {
            busy = false;
        } else if (!finished && !timedOut && millis() - started > 5500 && client->isConnected()) {
            timedOut = true;
            client->disconnect();
        }
        return busy;
    }
    if (!start) return false;
    initial = {};
    if (!savedCamera()) return false;
    afterWake = client != nullptr;
    if (!queue) queue = xQueueCreate(6, sizeof(Packet));
    if (!client) client = NimBLEDevice::createClient();
    if (!queue || !client) return false;
    // A dedicated, temporary local BLE address for the controller role.
    // Keep the original public address and bond for Mini advertising.
    if (!mini_hid::useControllerAddress()) return false;
    xQueueReset(queue);
    NimBLEDevice::setMTU(517);
    client->setConnectionParams(12, 24, 0, 200);
    client->setConnectTimeout(2);
    started = millis();
    timedOut = false;
    finished = false;
    busy = true;
    Serial.println("[MODE] Checking saved camera");
    if (xTaskCreate(worker, "mode-read", 6144, nullptr, 2, nullptr) != pdPASS) {
        measured = millis();
        finished = true;
    }
    return busy;
}

Snapshot take(uint16_t connection) {
    if (busy) return {};
    const auto result = initial;
    initial = {};
    ble_gap_conn_desc info{};
    if (millis() - measured > 10000 || ble_gap_conn_find(connection, &info) ||
        info.role != BLE_GAP_ROLE_SLAVE || NimBLEAddress(info.peer_id_addr) != target)
        return {};
    return result;
}
} // namespace mini_mode
