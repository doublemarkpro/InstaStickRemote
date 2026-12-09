#include "mini_hid_probe.h"
#include "camera_wake.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <atomic>

namespace {
constexpr char kRemoteName[] = "Insta360 Mini Remote";
constexpr uint16_t kDisconnected = BLE_HS_CONN_HANDLE_NONE;
constexpr uint8_t kWakeReportId = 2;

// Same diagnostic descriptors as Android Lab. Only the wake report can be sent.
uint8_t reportMap[] = {
    0x05, 0x01, 0x09, 0x0D, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x90, 0x09, 0x21, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x75, 0x07,
    0x95, 0x01, 0x81, 0x03, 0xC0,
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, kWakeReportId,
    0x05, 0x01, 0x09, 0x83, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x01, 0x81, 0x02, 0x75, 0x07,
    0x95, 0x01, 0x81, 0x03, 0xC0,
};

std::atomic<uint16_t> peer{kDisconnected};
std::atomic<uint16_t> wakeSubscriber{kDisconnected};
std::atomic<uint32_t> linkGeneration{0};
NimBLECharacteristic* wakeReport = nullptr;
NimBLEServer* hidServer = nullptr;
uint16_t pressedPeer = kDisconnected;
uint32_t pressedGeneration = 0;
uint32_t releaseAt = 0;

// The Arduino loop owns advertising and wake transitions. GAP callbacks only publish link state.
enum class WakePhase { Idle, Disconnecting, Broadcasting };
WakePhase phase = WakePhase::Idle;
uint32_t phaseDeadline = 0;
uint32_t retryAdvertisingAt = 0;
String cameraSuffix;
bool enabled = false;
bool miniPacketInstalled = false;
bool wakeFailed = false;

bool reached(uint32_t now, uint32_t deadline) {
    return static_cast<int32_t>(now - deadline) >= 0;
}

bool startOrbit() {
    miniPacketInstalled = false;
    if (!camera_wake::startOrbit(cameraSuffix)) {
        phase = WakePhase::Idle;
        wakeFailed = true;
        Serial.println("[MINI-HID] ORBIT broadcast failed");
        return false;
    }
    phase = WakePhase::Broadcasting;
    phaseDeadline = millis() + camera_wake::OrbitDurationMs;
    Serial.println("[MINI-HID] ORBIT wake broadcast started");
    return true;
}

bool paired(uint16_t handle) {
    ble_gap_conn_desc connection{};
    return handle != kDisconnected && ble_gap_conn_find(handle, &connection) == 0
        && connection.sec_state.bonded && connection.sec_state.encrypted;
}

class ConnectionLog : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer*, ble_gap_conn_desc* connection) override {
        const uint16_t handle = connection->conn_handle;
        wakeSubscriber = kDisconnected;
        ++linkGeneration;
        peer = handle;
        Serial.printf("[MINI-HID] Connected handle=%u bonded=%u encrypted=%u\n",
                      handle, connection->sec_state.bonded, connection->sec_state.encrypted);
        const int status = NimBLEDevice::startSecurity(handle);
        Serial.printf("[MINI-HID] Security request handle=%u rc=%d\n", handle, status);
    }

    void onAuthenticationComplete(ble_gap_conn_desc* connection) override {
        const auto& security = connection->sec_state;
        Serial.printf("[MINI-HID] Security state encrypted=%u bonded=%u authenticated=%u\n",
                      security.encrypted, security.bonded, security.authenticated);
    }

    void onMTUChange(uint16_t mtu, ble_gap_conn_desc*) override {
        Serial.printf("[MINI-HID] ATT MTU=%u\n", mtu);
    }

    void onDisconnect(NimBLEServer*, ble_gap_conn_desc*) override {
        wakeSubscriber = kDisconnected;
        peer = kDisconnected;
        Serial.println("[MINI-HID] Peer disconnected");
    }
};

class AttributeLog : public NimBLECharacteristicCallbacks {
    void onRead(NimBLECharacteristic* characteristic, ble_gap_conn_desc*) override {
        Serial.printf("[MINI-HID] Read %s\n", characteristic->getUUID().toString().c_str());
    }

    void onWrite(NimBLECharacteristic* characteristic, ble_gap_conn_desc*) override {
        const auto value = characteristic->getValue();
        const int first = value.size() == 1 ? value[0] : -1;
        Serial.printf("[MINI-HID] Write %s length=%u value=%d\n",
                      characteristic->getUUID().toString().c_str(), static_cast<unsigned>(value.size()), first);
        if (characteristic->getUUID() == NimBLEUUID(uint16_t{0x2A4E}) && first != 1) {
            const uint8_t reportMode = 1;
            characteristic->setValue(&reportMode, 1);
            Serial.println("[MINI-HID] Report mode only");
        }
    }

    void onSubscribe(NimBLECharacteristic* characteristic, ble_gap_conn_desc* connection, uint16_t cccd) override {
        if (characteristic == wakeReport && connection->conn_handle == peer) {
            wakeSubscriber = (cccd & 1) ? connection->conn_handle : kDisconnected;
        }
        Serial.printf("[MINI-HID] CCCD %s target=%s value=0x%04x\n",
                      characteristic->getUUID().toString().c_str(),
                      characteristic == wakeReport ? "wake" : "other", cccd);
    }

    void onStatus(NimBLECharacteristic* characteristic, Status status, int code) override {
        if (characteristic == wakeReport) {
            Serial.printf("[MINI-HID] Wake notification TX status=%d rc=%d\n", status, code);
        }
    }
};

ConnectionLog connectionLog;
AttributeLog attributeLog;

}  // namespace

namespace mini_hid {

bool advertise() {
    if (!enabled || phase != WakePhase::Idle || peer != kDisconnected) return false;
    auto* advertising = NimBLEDevice::getAdvertising();
    if (miniPacketInstalled && advertising->isAdvertising()) return true;
    // Both profiles use the one legacy advertiser. Restore the connectable HID payload after ORBIT.
    retryAdvertisingAt = millis() + 2000;
    if (advertising->isAdvertising() && !advertising->stop()) return false;
    NimBLEAdvertisementData packet;
    packet.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    packet.setCompleteServices(NimBLEUUID(uint16_t{0x1812}));
    packet.setName(kRemoteName);
    advertising->setAdvertisementType(BLE_GAP_CONN_MODE_UND);
    advertising->setMinInterval(0);
    advertising->setMaxInterval(0);
    advertising->setScanResponse(false);
    // Let update() reload our custom payload after expiry or a NimBLE host reset.
    const bool started = camera_wake::setAdvertisementData(packet) && advertising->start(120);
    miniPacketInstalled = started;
    if (started) retryAdvertisingAt = 0;
    Serial.printf("[MINI-HID] Advertising %s: %s / 1812\n", started ? "active" : "failed", kRemoteName);
    return started;
}

WakeResult sendWake() {
    if (!enabled) return WakeResult::Failed;
    if (phase != WakePhase::Idle || pressedPeer != kDisconnected) return WakeResult::Busy;
    wakeFailed = false;
    const uint32_t generation = linkGeneration;
    const uint16_t handle = peer;
    if (wakeSubscriber == handle && paired(handle)) {
        const uint8_t press = 1;
        wakeReport->notify(&press, 1);
        pressedPeer = handle;
        pressedGeneration = generation;
        releaseAt = millis() + 80;
        Serial.println("[MINI-HID] Wake press submitted");
        return WakeResult::Hid;
    }
    if (cameraSuffix.isEmpty()) return WakeResult::NoTarget;
    auto* advertising = NimBLEDevice::getAdvertising();
    if (!advertising->stop()) {
        wakeFailed = true;
        return WakeResult::Failed;
    }
    uint16_t current = peer;
    if (current == kDisconnected) {
        if (startOrbit()) return WakeResult::Orbit;
        // A peer can finish connecting while we switch the advertiser to ORBIT.
        current = peer;
        if (current == kDisconnected) return WakeResult::Failed;
        wakeFailed = false;
    }

    // This board supports one connection. NimBLE refuses to advertise while that slot is occupied.
    phase = WakePhase::Disconnecting;
    phaseDeadline = millis() + 4000;
    const int rc = hidServer->disconnect(current);
    if (rc && rc != BLE_HS_ENOTCONN && rc != BLE_HS_EALREADY) {
        phase = WakePhase::Idle;
        wakeFailed = true;
        Serial.printf("[MINI-HID] Disconnect for ORBIT failed rc=%d\n", rc);
        return WakeResult::Failed;
    }
    Serial.println("[MINI-HID] Releasing link for ORBIT wake");
    return WakeResult::Orbit;
}

void update() {
    if (!enabled) return;
    const uint32_t now = millis();
    if (pressedPeer != kDisconnected && reached(now, releaseAt)) {
        const uint16_t handle = pressedPeer;
        pressedPeer = kDisconnected;
        if (pressedGeneration == linkGeneration && peer == handle && wakeSubscriber == handle && paired(handle)) {
            const uint8_t release = 0;
            wakeReport->notify(&release, 1);
            Serial.println("[MINI-HID] Wake release submitted");
        }
    }
    if (phase == WakePhase::Disconnecting) {
        if (peer == kDisconnected) startOrbit();
        else if (reached(now, phaseDeadline)) {
            phase = WakePhase::Idle;
            wakeFailed = true;
            Serial.println("[MINI-HID] ORBIT cancelled: disconnect timed out");
        }
    } else if (phase == WakePhase::Broadcasting && (peer != kDisconnected || reached(now, phaseDeadline))) {
        phase = WakePhase::Idle;
        retryAdvertisingAt = 0;
        Serial.println("[MINI-HID] ORBIT window ended; resuming Mini connection mode");
    }
    if (phase == WakePhase::Idle && peer == kDisconnected &&
        (!retryAdvertisingAt || reached(now, retryAdvertisingAt))) {
        advertise();
    }
}

void begin() {
    NimBLEDevice::init(kRemoteName);
    NimBLEDevice::setPower(ESP_PWR_LVL_P6);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
    NimBLEDevice::setSecurityAuth(true, false, true);
    Serial.println("[MINI-HID] NoInputNoOutput; bonding=1 MITM=0 SC=1");

    hidServer = NimBLEDevice::createServer();
    if (!hidServer) return;
    hidServer->setCallbacks(&connectionLog, false);
    hidServer->advertiseOnDisconnect(false);
    auto* hid = new NimBLEHIDDevice(hidServer);
    hid->hidInfo(0, 0x03);
    hid->pnp(1, 0xFFFF, 0, 0x0100);
    hid->reportMap(reportMap, sizeof(reportMap));
    hid->setBatteryLevel(100);
    auto* shutter = hid->inputReport(1);
    wakeReport = hid->inputReport(kWakeReportId);
    const uint8_t idle = 0;
    for (auto* input : {shutter, wakeReport}) {
        input->setValue(&idle, 1);
        input->setCallbacks(&attributeLog);
    }
    for (uint16_t id : {0x2A4A, 0x2A4B, 0x2A4C, 0x2A4E}) {
        hid->hidService()->getCharacteristic(NimBLEUUID(id))->setCallbacks(&attributeLog);
    }
    hid->deviceInfo()->getCharacteristic(NimBLEUUID(uint16_t{0x2A50}))->setCallbacks(&attributeLog);
    hid->batteryLevel()->setCallbacks(&attributeLog);
    hid->startServices();

    cameraSuffix = camera_wake::loadSavedSuffix();
    Serial.printf("[MINI-HID] Saved ORBIT target: %s\n", cameraSuffix.isEmpty() ? "missing" : "available");
    enabled = true;
    advertise();
}

void stop() {
    enabled = false;
    phase = WakePhase::Idle;
    if (!hidServer) return;
    NimBLEDevice::getAdvertising()->stop();
    const uint16_t handle = peer;
    if (handle != kDisconnected) hidServer->disconnect(handle);
    pressedPeer = kDisconnected;
}

Status status() {
    Status state;
    state.available = enabled;
    if (!state.available) return state;
    const uint16_t handle = peer;
    state.linked = handle != kDisconnected;
    state.secure = state.linked && paired(handle);
    state.subscribed = state.linked && wakeSubscriber == handle;
    state.orbitAvailable = !cameraSuffix.isEmpty();
    state.waking = phase != WakePhase::Idle;
    state.wakeFailed = wakeFailed;
    state.advertising = !state.linked && !state.waking && miniPacketInstalled && NimBLEDevice::getAdvertising()->isAdvertising();
    return state;
}

}  // namespace mini_hid
