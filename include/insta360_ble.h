#pragma once

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <string>

class Insta360BLE {
public:
    void begin();
    void update();
    void startScan();
    void disconnect();

    bool isConnected() const;
    bool isScanning() const { return scanning_; }
    String deviceName() const { return connectedName_; }
    String lastFeedback() const { return lastFeedback_; }

    // Core Insta360 BLE commands
    bool takePhoto();
    bool startVideo();
    bool stopVideo();
    bool sendOpcode(uint16_t opcode, const uint8_t* payload = nullptr, size_t payloadLen = 0);
    bool sendRaw(const uint8_t* data, size_t len, const char* label);

    // Internal callbacks invoked by NimBLE delegates
    void onDeviceFound(NimBLEAdvertisedDevice* dev);
    void onDisconnected();
    void onNotify(const uint8_t* data, size_t len);

private:
    bool connectPendingDevice();
    static bool isLikelyInsta360(NimBLEAdvertisedDevice* dev);

    NimBLEClient* client_ = nullptr;
    NimBLERemoteCharacteristic* writeChar_ = nullptr;
    NimBLERemoteCharacteristic* notifyChar_ = nullptr;
    NimBLEAdvertisedDevice* pendingDevice_ = nullptr;

    bool scanning_ = false;
    bool pendingConnect_ = false;
    uint32_t lastScanMs_ = 0;
    uint16_t seq_ = 1;

    String connectedName_ = "SCANNING";
    String lastFeedback_ = "Searching...";
};
