#include "stick_ota.h"

#include <M5Unified.h>
#include <NimBLEDevice.h>
#include <esp_attr.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <mbedtls/sha256.h>
#include <algorithm>
#include <cstring>
#include <mutex>

namespace {

constexpr char ServiceId[] = "CF814D10-576F-4AD7-97CE-15626F77A650";
constexpr char StatusId[] = "CF814D11-576F-4AD7-97CE-15626F77A650";
constexpr char ControlId[] = "CF814D12-576F-4AD7-97CE-15626F77A650";
constexpr char DataId[] = "CF814D13-576F-4AD7-97CE-15626F77A650";
constexpr char TargetMarker[] = "@InstaStickRemote/StickS3/OTA/1";
constexpr uint32_t UpdateRequest = 0x2b476efc;
constexpr uint32_t IdleTimeoutMs = 180000;
constexpr uint32_t TransferTimeoutMs = 30000;
constexpr size_t DataBlockSize = 180;
constexpr uint16_t NoPeer = BLE_HS_CONN_HANDLE_NONE;

enum class Stage : uint8_t { Ready, Receiving, Verified, Rebooting, Failed };
enum class Failure : uint8_t { None, Protocol, Size, Flash, Hash, Image, Timeout };

RTC_NOINIT_ATTR volatile uint32_t updateRequest;
std::mutex lock;
NimBLEServer* server = nullptr;
NimBLECharacteristic* controlAttribute = nullptr;
const esp_partition_t* target = nullptr;
esp_ota_handle_t writer = 0;
bool writerOpen = false;
uint16_t peer = NoPeer;
uint32_t passkey = 0;
uint32_t lastActivity = 0;
uint32_t lastDraw = 0;
uint32_t length = 0;
uint32_t received = 0;
uint8_t expectedHash[32];
mbedtls_sha256_context hash;
Stage stage = Stage::Ready;
Failure failure = Failure::None;
uint8_t buffer[4096];
size_t buffered = 0;
size_t markerMatched = 0;
bool hasMarker = false;
char name[24];

void stopWriting() {
    if (!writerOpen) return;
    esp_ota_abort(writer);
    mbedtls_sha256_free(&hash);
    writerOpen = false;
}

void fail(Failure code) {
    stopWriting();
    stage = Stage::Failed;
    failure = code;
    lastActivity = millis();
    Serial.printf("[OTA] Failed reason=%u bytes=%lu\n", static_cast<unsigned>(code), static_cast<unsigned long>(received));
}

uint32_t readLe(const uint8_t* bytes) {
    return uint32_t(bytes[0]) | uint32_t(bytes[1]) << 8 | uint32_t(bytes[2]) << 16 | uint32_t(bytes[3]) << 24;
}

void writeLe(uint8_t* bytes, uint32_t value) {
    for (int i = 0; i < 4; ++i) bytes[i] = value >> (i * 8);
}

void beginImage(const uint8_t* data) {
    if (stage != Stage::Ready && stage != Stage::Failed) return;
    lastActivity = millis();
    length = readLe(data + 1);
    received = 0;
    buffered = 0;
    markerMatched = 0;
    hasMarker = false;
    if (!target || length < 256 || length > target->size) return fail(Failure::Size);
    std::memcpy(expectedHash, data + 5, sizeof(expectedHash));
    if (esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &writer) != ESP_OK) return fail(Failure::Flash);
    writerOpen = true;
    mbedtls_sha256_init(&hash);
    if (mbedtls_sha256_starts_ret(&hash, 0) != 0) return fail(Failure::Hash);
    stage = Stage::Receiving;
    failure = Failure::None;
}

void receiveImage(const uint8_t* data, size_t size) {
    if (stage != Stage::Receiving) return;
    if (size == 0 || size > DataBlockSize || size > length - received) return fail(Failure::Size);
    if (received == 0 && data[0] != ESP_IMAGE_HEADER_MAGIC) return fail(Failure::Image);
    if (mbedtls_sha256_update_ret(&hash, data, size) != 0) return fail(Failure::Hash);
    for (size_t index = 0; index < size && !hasMarker; ++index) {
        if (data[index] == TargetMarker[markerMatched]) {
            hasMarker = ++markerMatched == sizeof(TargetMarker) - 1;
        } else {
            // '@' occurs only at the beginning of the target marker.
            markerMatched = data[index] == TargetMarker[0] ? 1 : 0;
        }
    }
    const size_t first = std::min(size, sizeof(buffer) - buffered);
    std::memcpy(buffer + buffered, data, first);
    buffered += first;
    if (buffered == sizeof(buffer)) {
        if (esp_ota_write(writer, buffer, buffered) != ESP_OK) return fail(Failure::Flash);
        buffered = size - first;
        std::memcpy(buffer, data + first, buffered);
    }
    received += size;
    lastActivity = millis();
}

void finishImage() {
    if (stage != Stage::Receiving) return;
    if (received != length) return fail(Failure::Size);
    uint8_t actual[32];
    if (mbedtls_sha256_finish_ret(&hash, actual) != 0 || std::memcmp(actual, expectedHash, sizeof(actual))) {
        return fail(Failure::Hash);
    }
    if (!hasMarker) return fail(Failure::Image);
    if (buffered && esp_ota_write(writer, buffer, buffered) != ESP_OK) return fail(Failure::Flash);
    mbedtls_sha256_free(&hash);
    writerOpen = false;
    if (esp_ota_end(writer) != ESP_OK) return fail(Failure::Image);
    stage = Stage::Verified;
    lastActivity = millis();
}

class LinkCallbacks : public NimBLEServerCallbacks {
    void onConnect(NimBLEServer* current, ble_gap_conn_desc* connection) override {
        std::lock_guard<std::mutex> guard(lock);
        if (peer != NoPeer || stage == Stage::Rebooting) {
            current->disconnect(connection->conn_handle);
            return;
        }
        peer = connection->conn_handle;
        lastActivity = millis();
    }

    void onDisconnect(NimBLEServer*, ble_gap_conn_desc* connection) override {
        std::lock_guard<std::mutex> guard(lock);
        if (peer != connection->conn_handle) return;
        peer = NoPeer;
        if (stage == Stage::Rebooting) return;
        stopWriting();
        stage = Stage::Ready;
        failure = Failure::None;
        received = 0;
        lastActivity = millis();
        NimBLEDevice::startAdvertising();
    }
};

class AttributeCallbacks : public NimBLECharacteristicCallbacks {
    void onRead(NimBLECharacteristic* attribute, ble_gap_conn_desc*) override {
        std::lock_guard<std::mutex> guard(lock);
        uint8_t value[11] = {1, static_cast<uint8_t>(stage), static_cast<uint8_t>(failure)};
        writeLe(value + 3, received);
        writeLe(value + 7, target ? target->size : 0);
        attribute->setValue(value, sizeof(value));
    }

    void onWrite(NimBLECharacteristic* attribute, ble_gap_conn_desc* connection) override {
        std::lock_guard<std::mutex> guard(lock);
        if (connection->conn_handle != peer || !connection->sec_state.encrypted ||
            !connection->sec_state.authenticated || stage == Stage::Rebooting) return;
        const auto value = attribute->getValue();
        const uint8_t* data = value.data();
        if (attribute != controlAttribute) receiveImage(data, value.size());
        else if (value.size() == 37 && data[0] == 1) beginImage(data);
        else if (value.size() == 1 && data[0] == 2) finishImage();
        else fail(Failure::Protocol);
    }
};

LinkCallbacks linkCallbacks;
AttributeCallbacks attributeCallbacks;

void draw() {
    constexpr uint16_t Background = 0x0882;
    constexpr uint16_t Accent = 0x34df;
    M5.Display.fillScreen(Background);
    M5.Display.setTextDatum(textdatum_t::top_center);
    M5.Display.setTextColor(Accent, Background);
    M5.Display.setFont(&lgfx::fonts::Font2);
    M5.Display.drawString("iPHONE UPDATE", 67, 16);
    M5.Display.setTextColor(TFT_WHITE, Background);
    M5.Display.setFont(&lgfx::fonts::Font0);
    M5.Display.drawString(name, 67, 47);
    M5.Display.setFont(&lgfx::fonts::Font2);
    const char* title = nullptr;
    const char* hint = nullptr;
    char number[24];
    switch (stage) {
        case Stage::Ready:
            title = peer == NoPeer ? "Connect in app" : "Enter on iPhone";
            snprintf(number, sizeof(number), "%06lu", static_cast<unsigned long>(passkey));
            hint = number;
            break;
        case Stage::Receiving:
            title = "Receiving";
            snprintf(number, sizeof(number), "%lu%%", static_cast<unsigned long>(received * 100 / length));
            hint = number;
            break;
        case Stage::Verified: title = "Image verified"; hint = "A: Install"; break;
        case Stage::Rebooting: title = "Restarting"; hint = "Keep power on"; break;
        case Stage::Failed: title = "Update failed"; hint = "Retry in app"; break;
    }
    M5.Display.drawString(title, 67, 90);
    M5.Display.setTextColor(Accent, Background);
    M5.Display.drawString(hint, 67, 119);
    if (stage == Stage::Receiving) {
        M5.Display.drawRect(15, 157, 105, 5, Accent);
        M5.Display.fillRect(16, 158, 103 * received / length, 3, Accent);
    }
    if (stage != Stage::Rebooting) M5.Display.drawString("Hold B: Cancel", 67, 212);
    M5.Display.setTextDatum(textdatum_t::top_left);
}

}  // namespace

namespace stick_ota {

void enterOnRestart() {
    updateRequest = UpdateRequest;
    ESP.restart();
}

bool startIfRequested() {
    const bool requested = esp_reset_reason() == ESP_RST_SW && updateRequest == UpdateRequest;
    updateRequest = 0;
    if (!requested) return false;
    M5.Display.setRotation(0);
    snprintf(name, sizeof(name), "StickS3-%04lX", static_cast<unsigned long>(ESP.getEfuseMac() >> 32) & 0xffffUL);
    target = esp_ota_get_next_update_partition(nullptr);
    lastActivity = millis();
    if (!target || target == esp_ota_get_running_partition()) {
        target = nullptr;
        fail(Failure::Size);
        return true;
    }
    NimBLEDevice::init(name);
    NimBLEDevice::setMTU(247);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
    NimBLEDevice::setSecurityAuth(false, true, true);
    passkey = 100000 + esp_random() % 900000;
    NimBLEDevice::setSecurityPasskey(passkey);
    server = NimBLEDevice::createServer();
    server->setCallbacks(&linkCallbacks, false);
    server->advertiseOnDisconnect(false);
    auto* service = server->createService(ServiceId);
    auto* status = service->createCharacteristic(StatusId, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_AUTHEN, 11);
    controlAttribute = service->createCharacteristic(ControlId, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN, 37);
    auto* data = service->createCharacteristic(DataId, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_AUTHEN, DataBlockSize);
    status->setCallbacks(&attributeCallbacks);
    controlAttribute->setCallbacks(&attributeCallbacks);
    data->setCallbacks(&attributeCallbacks);
    if (!service->start()) {
        fail(Failure::Protocol);
        return true;
    }
    auto* advertising = NimBLEDevice::getAdvertising();
    advertising->addServiceUUID(ServiceId);
    advertising->setScanResponse(true);
    if (!advertising->start()) fail(Failure::Protocol);
    return true;
}

void update() {
    bool restart = false;
    {
        std::lock_guard<std::mutex> guard(lock);
        const uint32_t now = millis();
        if (stage == Stage::Receiving && now - lastActivity >= TransferTimeoutMs) fail(Failure::Timeout);
        if (stage == Stage::Verified && M5.BtnA.wasPressed()) {
            if (esp_ota_set_boot_partition(target) == ESP_OK) {
                stage = Stage::Rebooting;
                lastActivity = now;
            } else fail(Failure::Flash);
        }
        if (stage == Stage::Rebooting) restart = now - lastActivity >= 2500;
        else restart = M5.BtnB.pressedFor(900) || now - lastActivity >= IdleTimeoutMs;
        if (restart) stopWriting();
        else if (now - lastDraw >= 250) {
            draw();
            lastDraw = now;
        }
    }
    if (restart) ESP.restart();
}

void acceptRunningImage() {
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        const auto result = esp_ota_mark_app_valid_cancel_rollback();
        Serial.printf("[OTA] First boot verification: %s\n", esp_err_to_name(result));
    }
}

}  // namespace stick_ota

// Arduino normally accepts a pending image before setup. Wait until display and BLE initialization.
extern "C" bool verifyRollbackLater() { return true; }
