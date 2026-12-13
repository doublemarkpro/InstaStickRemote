#include "mini_hid_probe.h"
#include "camera_wake.h"
#include "ble_controller.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <atomic>
#include <cstring>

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
std::atomic<bool> enabled{false};
bool miniPacketInstalled = false;
bool wakeFailed = false;
mini_hid::ConfigurePairing configurePairing = nullptr;
mini_hid::PrepareLink prepareLink = nullptr;
bool syncing = false;
bool controllerAddress = false;
std::atomic<bool> centralFirst{false};
std::atomic<uint16_t> pendingSecurity{kDisconnected};
std::atomic<uint32_t> securityAt{0};

bool reached(uint32_t now, uint32_t deadline) {
    return static_cast<int32_t>(now - deadline) >= 0;
}

bool installScanResponse(const std::string& response) {
    // With a custom primary packet, NimBLE 1.x leaves scan data to the caller.
    const int rc = ble_gap_adv_rsp_set_data(reinterpret_cast<const uint8_t*>(response.data()), response.size());
    if (rc != 0) Serial.printf("[MINI-HID] Scan response rejected rc=%d\n", rc);
    return rc == 0;
}

bool startOrbit() {
    miniPacketInstalled = false;
    // Keep ORBIT connectable, but do not advertise the bonded Mini address
    // until the read is finished. Never tear down a live Mini to sync a mode.
    if (prepareLink) mini_hid::useControllerAddress();
    if ((configurePairing && !installScanResponse({})) || !camera_wake::startOrbit(cameraSuffix)) {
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

void requestSecurity(uint16_t handle) {
    const int status = NimBLEDevice::startSecurity(handle);
    Serial.printf("[MINI-HID] Security request handle=%u rc=%d\n", handle, status);
}

class ConnectionLog : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* server, ble_gap_conn_desc* connection) override {
        const uint16_t handle = connection->conn_handle;
        wakeSubscriber = kDisconnected;
        ++linkGeneration;
        peer = handle;
        // The last advertisement can still complete as we switch profiles.
        if (!enabled) {
            server->disconnect(handle);
            return;
        }
        Serial.printf("[MINI-HID] Connected handle=%u bonded=%u encrypted=%u\n",
                      handle, connection->sec_state.bonded, connection->sec_state.encrypted);
        if (centralFirst) {
            securityAt = millis() + 3000;
            pendingSecurity = handle;
            Serial.println("[MINI-HID] Waiting up to 3s for camera security");
        } else {
            requestSecurity(handle);
        }
    }

    void onAuthenticationComplete(ble_gap_conn_desc* connection) override {
        pendingSecurity = kDisconnected;
        const auto& security = connection->sec_state;
        Serial.printf("[MINI-HID] Security state encrypted=%u bonded=%u authenticated=%u\n",
                      security.encrypted, security.bonded, security.authenticated);
    }

    void onMTUChange(uint16_t mtu, ble_gap_conn_desc*) override {
        Serial.printf("[MINI-HID] ATT MTU=%u\n", mtu);
    }

    void onDisconnect(NimBLEServer*, ble_gap_conn_desc*) override {
        pendingSecurity = kDisconnected;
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

void configureM21(const char* savedSuffix, PairingOptions& options) {
    // loadSavedSuffix validates the six-character camera identifier. With no
    // target, keep the connectable HID name and omit the manufacturer field.
    options = {};
    if (!savedSuffix || std::strlen(savedSuffix) != 6) return;
    uint8_t data[] = {
        0x4C, 0x00, 0x21, 0x15, 0x09, 'O', 'R', 'B', 'I', 'T', 0x09, 0xFF, 0x0F, 0x00,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE4
    };
    static_assert(sizeof(data) == 4 + 0x15, "M21 manufacturer field length");
    std::memcpy(data + 14, savedSuffix, 6);
    options.manufacturerData.assign(reinterpret_cast<const char*>(data), sizeof(data));
}

bool useControllerAddress() {
    if (controllerAddress) return true;
    if (peer != kDisconnected || NimBLEDevice::getAdvertising()->isAdvertising()) return false;
    if (!ble_controller::selectAddress()) return false;
    controllerAddress = true;
    return true;
}

bool advertise(bool refresh) {
    if (!enabled || syncing || phase != WakePhase::Idle || peer != kDisconnected) return false;
    auto* advertising = NimBLEDevice::getAdvertising();
    if (!refresh && miniPacketInstalled && advertising->isAdvertising()) return true;
    // Both profiles use the one legacy advertiser. Restore the connectable HID payload after ORBIT.
    retryAdvertisingAt = millis() + 2000;
    if (advertising->isAdvertising() && !advertising->stop()) return false;
    if (peer != kDisconnected) return false;
    if (controllerAddress) {
        NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC);
        NimBLEDevice::setDeviceName(kRemoteName);
        controllerAddress = false;
    }
    PairingOptions options;
    if (configurePairing) configurePairing(cameraSuffix.c_str(), options);
    NimBLEAdvertisementData packet, response;
    packet.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    auto& identity = options.manufacturerInPrimary ? response : packet;
    identity.setCompleteServices(NimBLEUUID(uint16_t{0x1812}));
    identity.setName(kRemoteName);
    if (!options.manufacturerData.empty()) {
        auto& target = options.manufacturerInPrimary ? packet : response;
        if (options.manufacturerData.size() + 2 > 31 - target.getPayload().size()) return false;
        target.setManufacturerData(options.manufacturerData);
    }
    const auto scan = response.getPayload();
    if (configurePairing) {
        if (!installScanResponse(scan)) return false;
        Serial.printf("[PAIR] ADV=%u SCAN_RSP=%u security=%s\n", unsigned(packet.getPayload().size()),
                      unsigned(scan.size()), options.centralFirst ? "camera-first" : "stick-first");
    }
    centralFirst = options.centralFirst;
    advertising->setAdvertisementType(BLE_GAP_CONN_MODE_UND);
    advertising->setMinInterval(0);
    advertising->setMaxInterval(0);
    advertising->setScanResponse(!scan.empty());
    // Let update() reload our custom payload after expiry or a NimBLE host reset.
    const bool started = camera_wake::setAdvertisementData(packet) && advertising->start(120);
    miniPacketInstalled = started;
    if (started) retryAdvertisingAt = 0;
    Serial.printf("[MINI-HID] Advertising %s: %s / 1812\n", started ? "active" : "failed", kRemoteName);
    return started;
}

WakeResult sendWake(bool offlineOnly) {
    if (!enabled) return WakeResult::Failed;
    if (syncing || phase != WakePhase::Idle || pressedPeer != kDisconnected) return WakeResult::Busy;
    wakeFailed = false;
    const uint32_t generation = linkGeneration;
    const uint16_t handle = peer;
    if (offlineOnly && handle != kDisconnected) return WakeResult::Busy;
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

    if (offlineOnly) return WakeResult::Busy;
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
    if (syncing) {
        syncing = prepareLink(false);
        if (syncing) return;
    }
    const uint32_t now = millis();
    if (pendingSecurity != kDisconnected && reached(now, securityAt)) {
        const uint16_t handle = pendingSecurity.exchange(kDisconnected);
        ble_gap_conn_desc link{};
        if (handle != kDisconnected && handle == peer && ble_gap_conn_find(handle, &link) == 0 &&
            !link.sec_state.encrypted) requestSecurity(handle);
    }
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
        auto* advertising = NimBLEDevice::getAdvertising();
        if (prepareLink && peer == kDisconnected && (!advertising->isAdvertising() || advertising->stop())) {
            Serial.println("[MINI-HID] ORBIT complete, checking mode");
            syncing = prepareLink(true);
            if (syncing) return;
        }
        Serial.println("[MINI-HID] ORBIT window ended; resuming Mini connection mode");
    }
    if (phase == WakePhase::Idle && peer == kDisconnected &&
        (!retryAdvertisingAt || reached(now, retryAdvertisingAt))) {
        advertise();
    }
}

void begin(ConfigurePairing configure, ExtendGatt extendGatt, PrepareLink prepare) {
    configurePairing = configure;
    prepareLink = prepare;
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
    // Append lab services only after DIS, HID and BAS have been registered.
    // Never advertise a partially configured test as a successful trial.
    if (extendGatt && !extendGatt()) {
        Serial.println("[MINI-HID] GATT extension failed");
        return;
    }

    cameraSuffix = camera_wake::loadSavedSuffix();
    Serial.printf("[MINI-HID] Saved ORBIT target: %s\n", cameraSuffix.isEmpty() ? "missing" : "available");
    enabled = true;
    if (prepareLink) {
        hidServer->start();
        syncing = prepareLink(true);
    }
    if (!syncing) advertise();
}

void stop() {
    enabled = false;
    pendingSecurity = kDisconnected;
    phase = WakePhase::Idle;
    if (!hidServer) return;
    NimBLEDevice::getAdvertising()->stop();
    const uint16_t handle = peer;
    if (handle != kDisconnected) hidServer->disconnect(handle);
    pressedPeer = kDisconnected;
}

bool released() {
    return peer.load() == kDisconnected && !ble_gap_adv_active();
}

Status status() {
    Status state;
    state.available = enabled;
    state.syncing = syncing;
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
