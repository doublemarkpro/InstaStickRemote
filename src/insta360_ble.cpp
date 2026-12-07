#include "insta360_ble.h"
#include "config.h"
#include <vector>

namespace {
Insta360BLE* gBleInstance = nullptr;

class ScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* advertisedDevice) override {
        if (gBleInstance) {
            gBleInstance->onDeviceFound(advertisedDevice);
        }
    }
};

class ClientCallbacks : public NimBLEClientCallbacks {
    void onDisconnect(NimBLEClient* pClient) override {
        (void)pClient;
        if (gBleInstance) {
            gBleInstance->onDisconnected();
        }
    }
};

void notifyCallback(NimBLERemoteCharacteristic* pChar, uint8_t* pData, size_t length, bool isNotify) {
    (void)pChar;
    (void)isNotify;
    if (gBleInstance && pData && length > 0) {
        gBleInstance->onNotify(pData, length);
    }
}

ScanCallbacks gScanCallbacks;
ClientCallbacks gClientCallbacks;
}  // namespace

void Insta360BLE::begin() {
    gBleInstance = this;
    NimBLEDevice::init("StickS3-Remote");
    NimBLEDevice::setPower(ESP_PWR_LVL_P6);
    NimBLEDevice::setMTU(185);
    startScan();
}

void Insta360BLE::startScan() {
    if (isConnected()) {
        disconnect();
    }
    if (pendingDevice_) {
        delete pendingDevice_;
        pendingDevice_ = nullptr;
    }
    pendingConnect_ = false;

    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->setAdvertisedDeviceCallbacks(&gScanCallbacks, false);
    scan->setActiveScan(true);
    scan->setInterval(45);
    scan->setWindow(30);
    scan->start(5, false);

    scanning_ = true;
    lastScanMs_ = millis();
    connectedName_ = "SCANNING";
    lastFeedback_ = "Scanning BLE...";
    Serial.println("[BLE] Scan started");
}

void Insta360BLE::disconnect() {
    if (client_ && client_->isConnected()) {
        client_->disconnect();
    }
    writeChar_ = nullptr;
    notifyChar_ = nullptr;
}

bool Insta360BLE::isConnected() const {
    return client_ != nullptr && client_->isConnected() && writeChar_ != nullptr;
}

bool Insta360BLE::isLikelyInsta360(NimBLEAdvertisedDevice* dev) {
    if (!dev) return false;
    if (dev->isAdvertisingService(NimBLEUUID(INSTA_SERVICE_UUID_PRIMARY)) ||
        dev->isAdvertisingService(NimBLEUUID(INSTA_SERVICE_UUID_ALT))) {
        return true;
    }
    if (dev->haveName()) {
        String name = dev->getName().c_str();
        name.toLowerCase();
        if (name.indexOf("insta360") >= 0 ||
            name.indexOf("ace pro") >= 0 ||
            name.indexOf("acepro") >= 0 ||
            name.indexOf("x3") >= 0 ||
            name.indexOf("x4") >= 0 ||
            name.indexOf("x5") >= 0) {
            return true;
        }
    }
    return false;
}

void Insta360BLE::onDeviceFound(NimBLEAdvertisedDevice* dev) {
    if (!isLikelyInsta360(dev)) return;

    Serial.printf("[BLE] Found candidate: %s (%s)\n",
                  dev->getName().c_str(),
                  dev->getAddress().toString().c_str());

    NimBLEDevice::getScan()->stop();
    scanning_ = false;

    if (pendingDevice_) {
        delete pendingDevice_;
    }
    pendingDevice_ = new NimBLEAdvertisedDevice(*dev);
    pendingConnect_ = true;
}

void Insta360BLE::onDisconnected() {
    Serial.println("[BLE] Disconnected");
    writeChar_ = nullptr;
    notifyChar_ = nullptr;
    connectedName_ = "OFFLINE";
    lastFeedback_ = "Disconnected";
}

void Insta360BLE::onNotify(const uint8_t* data, size_t len) {
    Serial.printf("[BLE] RX (%u bytes): ", static_cast<unsigned>(len));
    for (size_t i = 0; i < len; ++i) {
        Serial.printf("%02X ", data[i]);
    }
    Serial.println();

    if (len >= 8 && data[7] == 0xC8) {
        lastFeedback_ = "CAM OK (0xC8)";
    }
}

bool Insta360BLE::connectPendingDevice() {
    if (!pendingDevice_) return false;

    if (!client_) {
        client_ = NimBLEDevice::createClient();
        client_->setClientCallbacks(&gClientCallbacks, false);
        client_->setConnectionParams(12, 24, 0, 100);
        client_->setConnectTimeout(5);
    }

    lastFeedback_ = "Connecting...";
    if (!client_->connect(pendingDevice_)) {
        Serial.println("[BLE] Connect failed");
        lastFeedback_ = "Connect Failed";
        delete pendingDevice_;
        pendingDevice_ = nullptr;
        pendingConnect_ = false;
        return false;
    }

    NimBLERemoteService* svc = client_->getService(INSTA_SERVICE_UUID_PRIMARY);
    const char* writeUuid = INSTA_WRITE_UUID_PRIMARY;
    const char* notifyUuid = INSTA_NOTIFY_UUID_PRIMARY;

    if (!svc) {
        svc = client_->getService(INSTA_SERVICE_UUID_ALT);
        writeUuid = INSTA_WRITE_UUID_ALT;
        notifyUuid = INSTA_NOTIFY_UUID_ALT;
    }

    if (!svc) {
        Serial.println("[BLE] BE80/CE80 service not found");
        lastFeedback_ = "No BE80 Service";
        client_->disconnect();
        delete pendingDevice_;
        pendingDevice_ = nullptr;
        pendingConnect_ = false;
        return false;
    }

    writeChar_ = svc->getCharacteristic(writeUuid);
    notifyChar_ = svc->getCharacteristic(notifyUuid);

    if (notifyChar_ && notifyChar_->canNotify()) {
        notifyChar_->subscribe(true, notifyCallback);
    }

    if (!writeChar_) {
        Serial.println("[BLE] Write characteristic missing");
        lastFeedback_ = "No Write Char";
        client_->disconnect();
        delete pendingDevice_;
        pendingDevice_ = nullptr;
        pendingConnect_ = false;
        return false;
    }

    String rawName = pendingDevice_->haveName() ? String(pendingDevice_->getName().c_str()) : String("ACE3");
    if (rawName.length() > 8) {
        rawName = rawName.substring(0, 8);
    }
    connectedName_ = rawName;
    lastFeedback_ = "BLE Ready";
    Serial.printf("[BLE] Connected to %s\n", connectedName_.c_str());

    delete pendingDevice_;
    pendingDevice_ = nullptr;
    pendingConnect_ = false;
    return true;
}

void Insta360BLE::update() {
    if (pendingConnect_) {
        connectPendingDevice();
        return;
    }

    if (scanning_ && !NimBLEDevice::getScan()->isScanning()) {
        scanning_ = false;
    }

    // Periodically re-scan when disconnected
    if (!isConnected() && !scanning_ && (millis() - lastScanMs_ > 6000)) {
        startScan();
    }
}

bool Insta360BLE::sendRaw(const uint8_t* data, size_t len, const char* label) {
    if (!isConnected()) {
        lastFeedback_ = "Not Connected";
        return false;
    }

    bool ok = writeChar_->writeValue(data, len, INSTA_WRITE_WITH_RESPONSE);
    Serial.printf("[BLE] TX %s (%uB) -> %s\n", label, static_cast<unsigned>(len), ok ? "OK" : "FAIL");
    lastFeedback_ = ok ? String(label) : String("TX Failed");
    return ok;
}

bool Insta360BLE::sendOpcode(uint16_t opcode, const uint8_t* payload, size_t payloadLen) {
    uint32_t totalLen = static_cast<uint32_t>(16 + payloadLen);
    std::vector<uint8_t> pkt;
    pkt.reserve(totalLen);

    pkt.push_back(totalLen & 0xFF);
    pkt.push_back((totalLen >> 8) & 0xFF);
    pkt.push_back((totalLen >> 16) & 0xFF);
    pkt.push_back((totalLen >> 24) & 0xFF);

    pkt.push_back(0x04);
    pkt.push_back(0x00);
    pkt.push_back(0x00);

    pkt.push_back(opcode & 0xFF);
    pkt.push_back((opcode >> 8) & 0xFF);

    pkt.push_back(0x02);

    uint16_t s = seq_++;
    if (seq_ == 0) seq_ = 1;
    pkt.push_back(s & 0xFF);
    pkt.push_back((s >> 8) & 0xFF);

    pkt.push_back(0x00);
    pkt.push_back(0x80);
    pkt.push_back(0x00);
    pkt.push_back(0x00);

    if (payload && payloadLen > 0) {
        pkt.insert(pkt.end(), payload, payload + payloadLen);
    }

    return sendRaw(pkt.data(), pkt.size(), "CMD SENT");
}

bool Insta360BLE::takePhoto() {
    static const uint8_t kTakePhoto[16] = {
        0x10, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x03,
        0x00, 0x02, 0x0C, 0x00, 0x00, 0x80, 0x00, 0x00
    };
    return sendRaw(kTakePhoto, sizeof(kTakePhoto), "PHOTO!");
}

bool Insta360BLE::startVideo() {
    static const uint8_t kStartVideo[16] = {
        0x10, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x04,
        0x00, 0x02, 0x01, 0x00, 0x00, 0x80, 0x00, 0x00
    };
    return sendRaw(kStartVideo, sizeof(kStartVideo), "REC START");
}

bool Insta360BLE::stopVideo() {
    static const uint8_t kStopVideo[16] = {
        0x10, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x05,
        0x00, 0x02, 0x01, 0x00, 0x00, 0x80, 0x00, 0x00
    };
    return sendRaw(kStopVideo, sizeof(kStopVideo), "REC STOP");
}
