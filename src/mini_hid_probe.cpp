#include "mini_hid_probe.h"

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
NimBLECharacteristic* wakeReport = nullptr;
NimBLEServer* hidServer = nullptr;
uint16_t pressedPeer = kDisconnected;
uint32_t releaseAt = 0;

bool paired(uint16_t handle) {
    ble_gap_conn_desc connection{};
    return handle != kDisconnected && ble_gap_conn_find(handle, &connection) == 0
        && connection.sec_state.bonded && connection.sec_state.encrypted;
}

class ConnectionLog : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer*, ble_gap_conn_desc* connection) override {
        const uint16_t handle = connection->conn_handle;
        wakeSubscriber = kDisconnected;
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
    if (!wakeReport || peer != kDisconnected) return false;
    auto* advertising = NimBLEDevice::getAdvertising();
    const bool started = advertising->isAdvertising() || advertising->start(120, [](NimBLEAdvertising*) {
        Serial.println("[MINI-HID] Advertising window ended");
    });
    Serial.printf("[MINI-HID] Advertising %s: %s / 1812\n", started ? "active" : "failed", kRemoteName);
    return started;
}

bool sendWake() {
    const uint16_t handle = peer;
    if (!wakeReport || pressedPeer != kDisconnected || wakeSubscriber != handle || !paired(handle)) {
        Serial.println("[MINI-HID] Wake not sent: encryption, bond and wake CCCD required");
        return false;
    }
    const uint8_t press = 1;
    wakeReport->notify(&press, 1);
    pressedPeer = handle;
    releaseAt = millis() + 80;
    Serial.println("[MINI-HID] Wake press submitted");
    return true;
}

void update() {
    if (pressedPeer == kDisconnected || static_cast<int32_t>(millis() - releaseAt) < 0) return;
    const uint16_t handle = pressedPeer;
    pressedPeer = kDisconnected;
    if (peer == handle && wakeSubscriber == handle && paired(handle)) {
        const uint8_t release = 0;
        wakeReport->notify(&release, 1);
        Serial.println("[MINI-HID] Wake release submitted");
    } else {
        Serial.println("[MINI-HID] Wake release skipped: link or subscription lost");
    }
}

void begin() {
    NimBLEDevice::init(kRemoteName);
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

    NimBLEAdvertisementData packet;
    packet.setFlags(BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP);
    packet.setCompleteServices(NimBLEUUID(uint16_t{0x1812}));
    packet.setName(kRemoteName);
    auto* advertising = NimBLEDevice::getAdvertising();
    advertising->setScanResponse(false);
    advertising->setAdvertisementData(packet);
    advertise();
}

void stop() {
    if (!wakeReport) return;
    NimBLEDevice::getAdvertising()->stop();
    const uint16_t handle = peer;
    if (handle != kDisconnected) hidServer->disconnect(handle);
    pressedPeer = kDisconnected;
}

Status status() {
    Status state;
    state.available = wakeReport != nullptr;
    if (!state.available) return state;
    const uint16_t handle = peer;
    state.linked = handle != kDisconnected;
    state.secure = state.linked && paired(handle);
    state.subscribed = state.linked && wakeSubscriber == handle;
    state.advertising = !state.linked && NimBLEDevice::getAdvertising()->isAdvertising();
    return state;
}

}  // namespace mini_hid
