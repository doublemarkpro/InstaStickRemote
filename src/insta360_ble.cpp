#include "insta360_ble.h"
#include "camera_wake.h"
#include "ble_controller.h"
#include "config.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <esp_system.h>

namespace {
using namespace ucd2;
namespace pb = ucd2::proto;

constexpr uint16_t GetOptions = 8;
constexpr uint16_t SetOptions = 7;
constexpr uint16_t GetImage = 10;
constexpr uint16_t SetImage = 9;
constexpr uint16_t GetStatus = 15;
constexpr uint16_t Success = 200;
constexpr uint32_t ScanDurationMs = 5000;
constexpr uint32_t WakeProbeMs = 1500;
constexpr uint32_t WakeScanMs = 15000;
constexpr uint16_t ImageFields[] = {59, 53, 33, 63, 43, 35, 7, 31, 39, 26};
static_assert(sizeof(ImageFields) / sizeof(*ImageFields) == static_cast<uint8_t>(ImageOption::Count), "Image option map is incomplete");

Insta360BLE* instance = nullptr;

class ScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* device) override { instance->onAdvertisement(*device); }
};

ScanCallbacks scanCallbacks;

void scanComplete(NimBLEScanResults) {}

void notify(NimBLERemoteCharacteristic* characteristic, uint8_t* data, size_t size, bool) {
    instance->onNotification(characteristic->getRemoteService()->getClient()->getConnId(), data, size);
}

bool reached(uint32_t now, uint32_t deadline) {
    return static_cast<int32_t>(now - deadline) >= 0;
}

String stringField(View body, uint32_t field) {
    View bytes;
    if (!pb::getBytes(body, field, bytes) || bytes.size == 0 || bytes.size > 160) return {};
    return String(reinterpret_cast<const char*>(bytes.data), bytes.size);
}

CameraMedia mediaType(String path) {
    if (!path.startsWith("/")) return CameraMedia::None;
    path.toLowerCase();
    if (path.endsWith(".mp4") || path.endsWith(".insv")) return CameraMedia::Video;
    if (path.endsWith(".jpg") || path.endsWith(".jpeg") || path.endsWith(".dng")) return CameraMedia::Photo;
    return CameraMedia::None;
}

uint64_t numberField(View body, uint32_t field) {
    uint64_t value = 0;
    pb::getVarint(body, field, value);
    return value;
}

// Proto3 omits defaults. A missing value is known only if the response lists that option.
bool optionNumber(View reply, View options, uint16_t field, uint64_t& value) {
    value = 0;
    return pb::getVarint(options, field, value) || pb::containsVarint(reply, 1, field);
}

void printPayload(const char* name, View payload) {
    Serial.printf("[UCD2] %s:", name);
    for (size_t i = 0; i < payload.size; ++i) Serial.printf(" %02X", payload.data[i]);
    Serial.println();
}

String makeUuid() {
    uint8_t random[16];
    esp_fill_random(random, sizeof(random));
    random[6] = (random[6] & 0x0F) | 0x40;
    random[8] = (random[8] & 0x3F) | 0x80;
    char uuid[37];
    snprintf(uuid, sizeof(uuid), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             random[0], random[1], random[2], random[3], random[4], random[5], random[6], random[7],
             random[8], random[9], random[10], random[11], random[12], random[13], random[14], random[15]);
    return String(uuid);
}
}  // namespace

void Insta360BLE::begin() {
    if (prefs_.begin("camera", false)) {
        savedAddress_ = prefs_.getString("address");
        savedSuffix_ = prefs_.getString("suffix");
        if (!camera_wake::validSuffix(savedSuffix_)) savedSuffix_ = "";
        savedSuffix_.toCharArray(cameraLabel_, sizeof(cameraLabel_));
    }

    candidates_ = xQueueCreate(8, sizeof(Candidate));
    notifications_ = xQueueCreate(16, sizeof(Notification));
    connectionResults_ = xQueueCreate(1, sizeof(ConnectionResult));
    if (!candidates_ || !notifications_ || !connectionResults_) {
        show("BLE memory error");
        return;
    }
    instance = this;
    NimBLEDevice::init("StickS3-Remote");
    NimBLEAddress bonded;
    if (ble_controller::findBond(savedAddress_, bonded)) {
        const bool separate = ble_controller::selectAddress();
        Serial.printf("[BLE] saved Mini bond, separate UCD2 address=%u\n", separate);
    }
    NimBLEDevice::setPower(ESP_PWR_LVL_P6);
    NimBLEDevice::setMTU(517);
    auto* scan = NimBLEDevice::getScan();
    scan->setAdvertisedDeviceCallbacks(&scanCallbacks, true);
    scan->setMaxResults(0);
    scan->setActiveScan(true);
    scan->setInterval(45);
    scan->setWindow(30);
    beginScan(ScanDurationMs);
}

void Insta360BLE::beginScan(uint32_t duration) {
    if (!candidates_ || !notifications_ || !connectionResults_) return;
    auto* scan = NimBLEDevice::getScan();
    scan->stop();
    scan->clearResults();
    xQueueReset(candidates_);
    // NimBLE 1.x takes whole seconds. The loop enforces the precise wake probe deadline.
    if (scan->start((duration + 999) / 1000, scanComplete, false)) {
        link_ = CameraLink::Scanning;
        linkDeadline_ = millis() + duration;
    } else {
        link_ = CameraLink::Offline;
        tryWake_ = false;
        wakeRetryScan_ = false;
        show("Scan failed");
    }
}

void Insta360BLE::onAdvertisement(NimBLEAdvertisedDevice& device) {
    const bool service = device.isAdvertisingService(NimBLEUUID(INSTA_SERVICE_UUID_PRIMARY));
    const std::string name = device.haveName() ? device.getName() : std::string();
    if (!service && name.size() != 6) return;
    const auto address = device.getAddress();
    Candidate candidate{};
    candidate.address.type = address.getType();
    std::memcpy(candidate.address.val, address.getNative(), sizeof(candidate.address.val));
    candidate.hasService = service;
    snprintf(candidate.name, sizeof(candidate.name), "%s", name.c_str());
    xQueueSend(candidates_, &candidate, 0);
}

bool Insta360BLE::isCandidate(const Candidate& candidate) const {
    const String address(NimBLEAddress(candidate.address).toString().c_str());
    if (address == rejectedAddress_ && !reached(millis(), rejectedUntil_)) return false;
    if (savedAddress_.length() || savedSuffix_.length()) {
        return address == savedAddress_ || (savedSuffix_.length() && savedSuffix_ == candidate.name);
    }
    return candidate.hasService;
}

void Insta360BLE::connect(const Candidate& candidate) {
    NimBLEDevice::getScan()->stop();
    NimBLEDevice::getScan()->clearResults();
    link_ = CameraLink::Connecting;
    afterWake_ = wakeRetryScan_;
    tryWake_ = false;
    wakeRetryScan_ = false;
    connectionCandidate_ = candidate;
    xQueueReset(notifications_);
    if (!client_) {
        client_ = NimBLEDevice::createClient();
        if (client_) {
            client_->setConnectionParams(12, 24, 0, 200);
            client_->setConnectTimeout(3);
        }
    }
    show("Connecting");
    if (!client_ || xTaskCreate(connectTask, "camera-connect", 6144, this, 1, nullptr) != pdPASS) {
        acceptConnection({});
    }
}

void Insta360BLE::connectTask(void* context) {
    auto& camera = *static_cast<Insta360BLE*>(context);
    const ConnectionResult result = camera.subscribeCamera();
    xQueueSend(camera.connectionResults_, &result, 0);
    vTaskDelete(nullptr);
}

Insta360BLE::ConnectionResult Insta360BLE::subscribeCamera() {
    // NimBLE 1.x connects and discovers synchronously. The loop adopts the result
    // so drawing and button polling can continue during those calls.
    ConnectionResult result;
    if (!client_->connect(NimBLEAddress(connectionCandidate_.address))) return result;
    auto* service = client_->getService(INSTA_SERVICE_UUID_PRIMARY);
    if (!service) return result;
    auto* tx = service->getCharacteristic(INSTA_WRITE_UUID_PRIMARY);
    auto* rx = service->getCharacteristic(INSTA_NOTIFY_UUID_PRIMARY);
    if (tx && tx->canWrite() && rx && rx->canNotify() && rx->getDescriptor(NimBLEUUID(uint16_t(0x2902))) &&
        rx->subscribe(true, notify, true)) {
        result.tx = tx;
        result.connection = client_->getConnId();
    }
    return result;
}

void Insta360BLE::acceptConnection(const ConnectionResult& result) {
    const Candidate& candidate = connectionCandidate_;
    if (result.tx && client_->isConnected()) {
        writeChar_ = result.tx;
        connection_ = result.connection;
        link_ = CameraLink::Syncing;
        syncStep_ = 1;
        syncNotBefore_ = millis() + (afterWake_ ? 800u : 150u);
        if (candidate.name[0]) snprintf(cameraLabel_, sizeof(cameraLabel_), "%.9s", candidate.name);
        Serial.printf("[BLE] Subscribed, MTU %u\n", client_->getMTU());
        return;
    }
    if (!hasSavedCamera()) {
        rejectedAddress_ = NimBLEAddress(candidate.address).toString().c_str();
        rejectedUntil_ = millis() + 4500;
    }
    retryConnection("Connect failed");
}

void Insta360BLE::onNotification(uint16_t connection, const uint8_t* data, size_t size) {
    Notification item{};
    if (!size || size > sizeof(item.data)) return;
    item.connection = connection;
    item.size = size;
    std::memcpy(item.data, data, size);
    xQueueSend(notifications_, &item, 0);
}

void Insta360BLE::processNotifications() {
    if (!notifications_) return;
    Notification item;
    Bytes frame;
    while (xQueueReceive(notifications_, &item, 0) == pdTRUE) {
        if (item.connection != connection_) continue;
        receiver_.append({item.data, item.size});
        while (receiver_.next(frame)) {
            if (frame[6] != 4) continue;  // Camera heartbeat needs no BLE reply.
            const bool encrypted = frame[5] == EncryptedHeaderSize;
            Bytes plaintext;
            View payload(frame.data() + frame[5], readLE32(frame.data() + 8));
            if (encrypted) {
                if (!crypto_.open(View(frame), plaintext)) continue;
                payload = View(plaintext);
            }
            Message message;
            if (decodeMessage(payload, message)) onMessage(message, encrypted);
        }
    }
}

void Insta360BLE::resetLink() {
    if (client_ && client_->isConnected()) client_->disconnect();
    link_ = CameraLink::Offline;
    writeChar_ = nullptr;
    connection_ = BLE_HS_CONN_HANDLE_NONE;
    receiver_.clear();
    crypto_.clear();
    pending_ = {};
    work_ = CameraWork::None;
    powerAccepted_ = false;
    mode_ = CameraMode::Unknown;
    imageMode_ = CameraMode::Unknown;
    info_ = {};
    captureState_ = -1;
    captureSeconds_ = 0;
    lastSave_ = {};
    syncStep_ = 0;
    sequence_ = 0;
    msgId_ = 0;
    queryMode_ = false;
    refreshInfo_ = false;
    refreshImage_ = false;
}

bool Insta360BLE::released() const {
    return (!client_ || !client_->isConnected()) && !ble_gap_disc_active() && !ble_gap_adv_active();
}

void Insta360BLE::retryConnection(const char* reason) {
    resetLink();
    tryWake_ = wakeRetryScan_ = false;
    show(reason);
    if (retry_.schedule(millis(), hasSavedCamera())) {
        Serial.printf("[UCD2] retry %u/2 in %lu ms\n", retry_.count(), (unsigned long)retry_.delayMs());
    }
}

void Insta360BLE::disconnect() {
    if (link_ == CameraLink::Connecting) return;
    retry_.reset();
    tryWake_ = false;
    wakeRetryScan_ = false;
    if (candidates_ && notifications_ && connectionResults_) {
        NimBLEDevice::getScan()->stop();
        if (link_ == CameraLink::Waking) NimBLEDevice::getAdvertising()->stop();
    }
    resetLink();
}

void Insta360BLE::reconnect() {
    if (linkBusy()) return;
    if (ready() && !guardIdle()) return;
    disconnect();
    beginScan(ScanDurationMs);
}

void Insta360BLE::forgetCamera() {
    if (link_ == CameraLink::Connecting) {
        show("Please wait");
        return;
    }
    if (ready() && !guardIdle()) return;
    disconnect();
    prefs_.remove("address");
    prefs_.remove("suffix");
    savedAddress_ = "";
    savedSuffix_ = "";
    cameraLabel_[0] = '\0';
    rejectedAddress_ = "";
    rejectedUntil_ = 0;
    show("Target cleared");
    beginScan(ScanDurationMs);
}

void Insta360BLE::wakeCamera() {
    if (tryWake_ || wakeRetryScan_ || link_ == CameraLink::Waking || link_ == CameraLink::Connecting ||
        link_ == CameraLink::Syncing || ready()) return;
    if (savedSuffix_.length() != 6) {
        show("Connect once first");
        return;
    }
    retry_.reset();
    tryWake_ = true;
    wakeRetryScan_ = false;
    beginScan(WakeProbeMs);
}

void Insta360BLE::startWakeBroadcast() {
    if (!camera_wake::startOrbit(savedSuffix_)) {
        show("Wake broadcast failed");
        return;
    }
    link_ = CameraLink::Waking;
    linkDeadline_ = millis() + camera_wake::OrbitDurationMs;
    show("ORBIT broadcast");
}

void Insta360BLE::updateLink() {
    const uint32_t now = millis();
    if (link_ == CameraLink::Connecting) {
        ConnectionResult result;
        if (xQueueReceive(connectionResults_, &result, 0) == pdTRUE) acceptConnection(result);
        return;
    }
    if (link_ == CameraLink::Syncing || ready()) {
        if (client_->isConnected()) return;
        if (powerAccepted_ || work_ == CameraWork::PowerOff) {
            const bool accepted = powerAccepted_;
            resetLink();
            show(accepted ? "Camera off" : "Power off unconfirmed");
        } else {
            retryConnection("Link lost");
        }
        return;
    }
    if (link_ == CameraLink::Scanning) {
        Candidate candidate;
        while (xQueueReceive(candidates_, &candidate, 0) == pdTRUE) {
            if (isCandidate(candidate)) {
                connect(candidate);
                return;
            }
        }
        if (!reached(now, linkDeadline_) && NimBLEDevice::getScan()->isScanning()) return;
        NimBLEDevice::getScan()->stop();
        link_ = CameraLink::Offline;
        if (tryWake_) {
            tryWake_ = false;
            startWakeBroadcast();
        } else if (wakeRetryScan_) {
            wakeRetryScan_ = false;
            show("Wake not confirmed");
        } else if (retry_.count() > 0) {
            retryConnection("Camera not found");
        } else {
            show("Camera not found");
        }
        return;
    }
    if (link_ == CameraLink::Waking && reached(now, linkDeadline_)) {
        NimBLEDevice::getAdvertising()->stop();
        wakeRetryScan_ = true;
        beginScan(WakeScanMs);
        if (scanningAfterWake()) show("Scanning after ORBIT");
    } else if (link_ == CameraLink::Offline && retry_.pending()) {
        const auto action = retry_.poll(now, released());
        if (action == ConnectionRetry::Action::Scan) beginScan(ScanDurationMs);
        if (action == ConnectionRetry::Action::Stop) show("Disconnect timeout");
    }
}

void Insta360BLE::saveCameraTarget() {
    if (info_.serial.length() < 6) return;
    const String suffix = info_.serial.substring(info_.serial.length() - 6);
    if (!camera_wake::validSuffix(suffix)) return;
    const String address(client_->getPeerAddress().toString().c_str());
    if (savedSuffix_ != suffix) prefs_.putString("suffix", suffix);
    if (savedAddress_ != address) prefs_.putString("address", address);
    savedSuffix_ = suffix;
    savedAddress_ = address;
    savedSuffix_.toCharArray(cameraLabel_, sizeof(cameraLabel_));
}

void Insta360BLE::update() {
    if (link_ != CameraLink::Connecting) processNotifications();
    updateLink();
    updateRequests();
}

void Insta360BLE::show(const char* message) {
    feedback_ = message;
    feedbackAt_ = millis();
    Serial.printf("[UCD2] %s\n", message);
}

const char* Insta360BLE::feedback() const {
    return millis() - feedbackAt_ < 2200 ? feedback_ : "";
}

bool Insta360BLE::canSend() const {
    return writeChar_ && client_->isConnected() && pending_.kind == Reply::None;
}

bool Insta360BLE::guardIdle() {
    if (!ready()) show("Connect camera first");
    else if (!captureKnown()) show("Checking capture");
    else if (capturing()) show("Stop capture first");
    else if (work_ != CameraWork::None || !canSend()) show("Please wait");
    else return true;
    return false;
}

void Insta360BLE::request(Reply kind, uint16_t code, const Bytes& body, uint32_t timeout, bool encrypted) {
    if (!canSend()) {
        requestFailed(kind, "BLE unavailable", true);
        return;
    }
    if (++msgId_ >= MessageIdMask) msgId_ = 1;
    const Bytes message = makeMessage(code, msgId_, View(body));
    Bytes frame = makeHeader(++sequence_, message.size(), encrypted);
    if (encrypted) {
        if (!crypto_.seal(View(message), frame)) {
            requestFailed(kind, "Encrypt failed");
            return;
        }
    } else {
        frame.insert(frame.end(), message.begin(), message.end());
    }
    appendChecksum(frame);

    const uint16_t mtu = client_->getMTU();
    const size_t maxChunk = std::min<size_t>(mtu >= 23 ? mtu - 3 : 20, 206);
    pending_.kind = kind;
    pending_.id = msgId_;
    pending_.deadline = millis() + timeout;
    Serial.printf("[UCD2] TX %u id=%lu len=%u\n", code, static_cast<unsigned long>(msgId_), unsigned(frame.size()));
    for (size_t offset = 0; offset < frame.size(); offset += maxChunk) {
        const size_t size = std::min(maxChunk, frame.size() - offset);
        if (!writeChar_->writeValue(frame.data() + offset, size, true)) {
            pending_ = {};
            requestFailed(kind, "BLE write failed", true);
            return;
        }
    }
}

void Insta360BLE::getOptions(Reply kind, std::initializer_list<uint16_t> options, bool encrypted) {
    Bytes body;
    for (auto option : options) pb::putVarint(body, 1, option);
    request(kind, GetOptions, body, 2500, encrypted);
}

void Insta360BLE::setOptions(Reply kind, std::initializer_list<uint16_t> options, const Bytes& fields, uint32_t timeout) {
    Bytes body;
    for (auto option : options) pb::putVarint(body, 1, option);
    pb::putBytes(body, 2, View(fields));
    request(kind, SetOptions, body, timeout);
}

void Insta360BLE::updateRequests() {
    if (!writeChar_) return;
    const uint32_t now = millis();
    if (pending_.kind != Reply::None) {
        if (reached(now, pending_.deadline)) {
            const Reply expected = pending_.kind;
            pending_ = {};
            requestFailed(expected, "Camera reply timeout", true);
        }
        return;
    }

    switch (syncStep_) {
        case 1:
            if (!reached(now, syncNotBefore_)) return;
            ++syncStep_;
            getOptions(Reply::Modes, {40, 41});
            return;
        case 2:
            ++syncStep_;
            request(Reply::Status, GetStatus);
            return;
        case 3:
            syncStep_ = 0;
            getOptions(Reply::Info, {48, 30, 15, 11, 20, 176, 97, 14, 128});
            return;
    }

    if (work_ == CameraWork::Switching) {
        if (!reached(now, workDeadline_)) return;
        if (mode_ == requestedMode_ && modeRevision_ != startModeRevision_) finishWork("Mode ready");
        else getOptions(Reply::ConfirmMode, {40, 41});
        return;
    }
    if (work_ == CameraWork::PowerOff) {
        if (reached(now, workDeadline_)) finishWork("Power off unconfirmed");
        return;
    }
    if (work_ != CameraWork::None) {
        completeCaptureIfConfirmed();
        if (work_ == CameraWork::None) return;
        if (reached(now, workDeadline_)) {
            // Recheck before re-enabling the shutter. Never retransmit a mutating command.
            captureState_ = -1;
            pollAt_ = now;
            finishWork("Capture unconfirmed");
        } else if (reached(now, pollAt_)) {
            pollAt_ = now + 1800;
            request(Reply::Status, GetStatus);
        }
        return;
    }

    if ((!captureKnown() || (capturing() && now - captureUpdateAt_ > 3000)) && reached(now, pollAt_)) {
        pollAt_ = now + 1800;
        request(Reply::Status, GetStatus);
    } else if (queryMode_) {
        queryMode_ = false;
        getOptions(Reply::Modes, {40, 41});
    } else if (refreshInfo_ && ready()) {
        refreshInfo_ = false;
        getOptions(Reply::Info, {48, 30, 15, 11, 20, 176, 97, 14, 128});
    } else if (refreshImage_ && ready()) {
        refreshImage_ = false;
        getImageOptions();
    }
}

void Insta360BLE::selectMode(CameraMode mode) {
    const auto* spec = cameraModeSpec(mode);
    if (!spec || !guardIdle() || mode == mode_) return;
    Bytes fields;
    pb::putVarint(fields, spec->option, spec->subMode);
    requestedMode_ = mode;
    startModeRevision_ = modeRevision_;
    work_ = CameraWork::Switching;
    setOptions(Reply::SelectMode, {spec->option}, fields, 5000);
}

void Insta360BLE::shutter() {
    if (!ready() || !captureKnown() || work_ != CameraWork::None || !canSend()) {
        show("Camera not ready");
        return;
    }
    const auto* spec = cameraModeSpec(mode_);
    if (!spec) {
        show("Select a mode first");
        return;
    }
    if (capturing() && (!continuousCapture() || !spec->stop)) return;

    work_ = capturing() ? CameraWork::Stopping : (spec->start == 3 ? CameraWork::Photo : CameraWork::Starting);
    captureCommand_ = work_ == CameraWork::Stopping ? spec->stop : spec->start;
    captureAck_ = false;
    captureSaved_ = CameraMedia::None;
    lastSave_ = {};
    captureRejected_ = false;
    startCaptureRevision_ = captureRevision_;
    Bytes fields;
    if (spec->timelapseType) pb::putVarint(fields, 1, spec->timelapseType);
    request(Reply::Capture, captureCommand_, fields, work_ == CameraWork::Stopping ? 30000 : 5000);
}

void Insta360BLE::powerOffCamera() {
    if (!guardIdle()) return;
    powerAccepted_ = false;
    work_ = CameraWork::PowerOff;
    workDeadline_ = millis() + 6000;
    request(Reply::PowerOff, 219);
}

void Insta360BLE::refreshInfo() {
    if (ready()) refreshInfo_ = true;
}

int Insta360BLE::toggle(CameraToggle option) const {
    switch (option) {
        case CameraToggle::Mute: return info_.mute;
        case CameraToggle::Wake: return info_.wake;
        case CameraToggle::Grid: return info_.grid;
    }
    return -1;
}

void Insta360BLE::setToggle(CameraToggle option, bool value) {
    if (!guardIdle()) return;
    if (toggle(option) < 0) {
        show("Option unavailable");
        return;
    }
    toggleRequest_ = option;
    toggleRequestedValue_ = value;
    const auto field = static_cast<uint16_t>(option);
    Bytes fields;
    pb::putVarint(fields, field, value);
    setOptions(Reply::ToggleSet, {field}, fields);
}

void Insta360BLE::syncTime(uint64_t utcSeconds, int32_t offsetSeconds) {
    if (!guardIdle()) return;
    // Device options 12 and 13 are local Unix seconds and signed GMT offset in seconds.
    Bytes fields;
    pb::putVarint(fields, 12, static_cast<uint64_t>(static_cast<int64_t>(utcSeconds) + offsetSeconds));
    pb::putVarint(fields, 13, static_cast<int64_t>(offsetSeconds));
    setOptions(Reply::Clock, {12, 13}, fields);
}

int32_t Insta360BLE::imageValue(ImageOption option) const {
    const auto index = static_cast<uint8_t>(option);
    return imageOptionsCurrent() && index < static_cast<uint8_t>(ImageOption::Count) ? imageValues_[index] : UnknownValue;
}

void Insta360BLE::getImageOptions() {
    if (!ready() || !cameraModeSpec(mode_)) return;
    if (!canSend() || work_ != CameraWork::None) {
        refreshImage_ = true;
        return;
    }
    requestImageOptions(Reply::ImageGet);
}

void Insta360BLE::requestImageOptions(Reply reply) {
    const auto* spec = cameraModeSpec(mode_);
    if (!spec) return;
    imageRequestMode_ = mode_;
    Bytes body;
    for (uint16_t field : ImageFields) pb::putVarint(body, 1, field);
    pb::putVarint(body, 2, spec->functionMode);
    request(reply, GetImage, body);
}

void Insta360BLE::setImageOption(ImageOption option, int32_t value) {
    if (!guardIdle()) return;
    if (mode_ != CameraMode::Video || option >= ImageOption::Resolution || value == UnknownValue) {
        show("Image write unavailable");
        return;
    }
    const uint16_t field = ImageFields[static_cast<uint8_t>(option)];
    Bytes fields;
    if (option == ImageOption::Zoom) {
        const double factor = value / 100.0;
        uint64_t bits;
        std::memcpy(&bits, &factor, sizeof(bits));
        pb::putFixed64(fields, field, bits);
    } else if (option == ImageOption::Ev) {
        const uint32_t zigzag = (static_cast<uint32_t>(value) << 1) ^ (value < 0 ? UINT32_MAX : 0);
        pb::putVarint(fields, field, zigzag);
    } else {
        pb::putVarint(fields, field, value);
    }
    Bytes body;
    pb::putVarint(body, 1, field);
    pb::putBytes(body, 2, View(fields));
    pb::putVarint(body, 3, CameraModes[0].functionMode);
    imageRequestMode_ = mode_;
    imageRequest_ = option;
    imageRequestedValue_ = value;
    request(Reply::ImageSet, SetImage, body);
}

void Insta360BLE::checkAuthorization() {
    if (!guardIdle()) return;
    String uuid = prefs_.getString("uuid");
    if (uuid.length() != 36) {
        uuid = makeUuid();
        prefs_.putString("uuid", uuid);
    }
    const View id(reinterpret_cast<const uint8_t*>(uuid.c_str()), uuid.length());
    Bytes body;
    pb::putBytes(body, 1, id);
    pb::putVarint(body, 2, 1);
    pb::putBytes(body, 3, id);
    request(Reply::Authorization, 39, body);
}

void Insta360BLE::checkEncryption() {
    if (!guardIdle()) return;
    crypto_.clear();
    request(Reply::CryptoCapabilities, 240);
}

void Insta360BLE::onMessage(const Message& message, bool encrypted) {
    if (message.code >= 8192) {
        onEvent(message.code, message.body);
        return;
    }
    if (pending_.kind == Reply::None || message.id != pending_.id) return;
    const Reply expected = pending_.kind;
    pending_ = {};
    if (expected == Reply::CryptoProbe && !encrypted) {
        crypto_.clear();
        show("Scheme-3 reply was plain");
        return;
    }
    if (message.code != Success) {
        Serial.printf("[UCD2] RX error %u id=%lu\n", message.code, static_cast<unsigned long>(message.id));
        requestFailed(expected, "Camera rejected");
        return;
    }
    onReply(expected, message.body);
}

void Insta360BLE::onReply(Reply reply, View body) {
    const uint32_t now = millis();
    switch (reply) {
        case Reply::Modes:
            readMode(body);
            break;
        case Reply::Status: {
            View status;
            if (pb::getBytes(body, 1, status)) {
                const auto state = numberField(status, 1);
                if (state <= INT32_MAX) setCaptureState(state, std::min<uint64_t>(numberField(status, 2), UINT32_MAX));
                completeCaptureIfConfirmed();
            }
            break;
        }
        case Reply::Info: {
            readInfo(body);
            if (link_ == CameraLink::Syncing) {
                String model = info_.name;
                model.toLowerCase();
                if (model.indexOf("ace pro 3") < 0) {
                    rejectedAddress_ = client_->getPeerAddress().toString().c_str();
                    rejectedUntil_ = now + 15000;
                    resetLink();
                    show("Ace Pro 3 not confirmed");
                    break;
                }
                saveCameraTarget();
                link_ = CameraLink::Ready;
                retry_.reset();
                queryMode_ = mode_ == CameraMode::Unknown;
                pollAt_ = now;
                show("Connected");
            }
            break;
        }
        case Reply::SelectMode:
            // Give the camera 250 ms to settle after its mode-change response.
            workDeadline_ = now + 250;
            break;
        case Reply::ConfirmMode:
            finishWork(readMode(body) && mode_ == requestedMode_ ? "Mode ready" : "Mode not confirmed");
            break;
        case Reply::Capture: {
            captureAck_ = true;
            pollAt_ = now + 800;
            workDeadline_ = now + (work_ == CameraWork::Stopping ? 15000 : 5000);
            View video;
            if (captureCommand_ == 5 && pb::getBytes(body, 1, video)) {
                const String path = stringField(video, 1);
                if (path.startsWith("/")) {
                    Serial.printf("[UCD2] Saved video %s (%llu bytes)\n", path.c_str(),
                                  static_cast<unsigned long long>(numberField(video, 2)));
                    captureSaved_ = mediaType(path);
                    setCaptureState(0, 0);
                }
            }
            completeCaptureIfConfirmed();
            break;
        }
        case Reply::PowerOff:
            powerAccepted_ = true;
            workDeadline_ = now + 5000;
            break;
        case Reply::ToggleSet:
            getOptions(Reply::ToggleRead, {static_cast<uint16_t>(toggleRequest_)});
            break;
        case Reply::ToggleRead: {
            View options;
            uint64_t value;
            if (pb::getBytes(body, 2, options) && optionNumber(body, options, static_cast<uint16_t>(toggleRequest_), value)) {
                readInfo(body);
                show(value == toggleRequestedValue_ ? "Setting applied" : "Setting unchanged");
            } else {
                show("Setting unconfirmed");
            }
            break;
        }
        case Reply::Clock:
            show("Clock command accepted");
            break;
        case Reply::ImageGet:
            if (!readImageOptions(body) && mode_ == imageRequestMode_) show("Image read unavailable");
            break;
        case Reply::ImageSet:
            if (pb::containsVarint(body, 1, ImageFields[static_cast<uint8_t>(imageRequest_)])) {
                Serial.printf("[UCD2] Image opt %u accepted, value %ld\n", ImageFields[static_cast<uint8_t>(imageRequest_)],
                              static_cast<long>(imageRequestedValue_));
                if (mode_ == imageRequestMode_) requestImageOptions(Reply::ImageVerify);
                else show("Accepted, mode changed");
            } else {
                show("Option rejected");
            }
            break;
        case Reply::ImageVerify: {
            const int32_t actual = readImageOptions(body) ? imageValue(imageRequest_) : UnknownValue;
            if (actual == UnknownValue) show("Accepted, no readback");
            else show(actual == imageRequestedValue_ ? "Setting applied" : "Readback differs");
            break;
        }
        case Reply::Authorization:
            Serial.printf("[UCD2] Authorization status %llu\n", static_cast<unsigned long long>(numberField(body, 1)));
            break;
        case Reply::CryptoCapabilities: {
            if (!pb::containsVarint(body, 1, 3)) {
                show("Scheme-3 unavailable");
                break;
            }
            uint8_t key[65];
            if (!crypto_.makePublicKey(key)) {
                show("ECDH key error");
                break;
            }
            Bytes fields;
            pb::putVarint(fields, 1, 3);
            pb::putBytes(fields, 2, {key, sizeof(key)});
            request(Reply::CryptoExchange, 241, fields, 5000);
            break;
        }
        case Reply::CryptoExchange: {
            View key;
            if (numberField(body, 1) != 1 || !pb::getBytes(body, 2, key) || !crypto_.acceptPeer(key)) {
                crypto_.clear();
                show("ECDH exchange failed");
                break;
            }
            show("Scheme-3 key agreed");
            getOptions(Reply::CryptoProbe, {48}, true);
            break;
        }
        case Reply::CryptoProbe: {
            View options;
            const bool confirmed = pb::getBytes(body, 2, options) && stringField(options, 48) == info_.name;
            show(confirmed ? "Encrypted read OK" : "Encrypted read unconfirmed");
            crypto_.clear();
            break;
        }
        case Reply::None:
            break;
    }
}

void Insta360BLE::requestFailed(Reply reply, const char* reason, bool transient) {
    // On the first silent connection, avoid waiting through three timeouts.
    // Later attempts can finish through Info even if Modes is unavailable.
    if (transient && link_ == CameraLink::Syncing && hasSavedCamera() &&
        (reply == Reply::Info || (reply == Reply::Modes && retry_.count() == 0))) {
        retryConnection(reason);
        return;
    }
    switch (reply) {
        case Reply::Status:
            if (syncStep_ == 0 && work_ == CameraWork::None) captureState_ = -1;
            pollAt_ = millis() + 1800;
            break;
        case Reply::Info:
            if (link_ == CameraLink::Syncing) {
                rejectedAddress_ = client_->getPeerAddress().toString().c_str();
                rejectedUntil_ = millis() + 15000;
                resetLink();
            }
            show(reason);
            break;
        case Reply::SelectMode:
        case Reply::ConfirmMode:
            mode_ = CameraMode::Unknown;
            imageMode_ = CameraMode::Unknown;
            queryMode_ = true;
            finishWork(reason);
            break;
        case Reply::Capture:
            captureState_ = -1;
            pollAt_ = millis();
            finishWork(reason);
            break;
        case Reply::PowerOff:
            if (!powerAccepted_) finishWork(reason);
            break;
        case Reply::CryptoCapabilities:
        case Reply::CryptoExchange:
        case Reply::CryptoProbe:
            crypto_.clear();
            show(reason);
            break;
        case Reply::Modes:
            show(reason);
            break;
        case Reply::ImageVerify:
            show("Accepted, no readback");
            break;
        default:
            show(reason);
            break;
    }
}

void Insta360BLE::onEvent(uint16_t code, View body) {
    switch (code) {
        case 8195: {
            View battery;
            if (pb::getBytes(body, 1, battery)) readBattery(battery);
            break;
        }
        case 8197:
            powerAccepted_ = true;
            work_ = CameraWork::PowerOff;
            workDeadline_ = millis() + 5000;
            break;
        case 8201: {
            if (work_ == CameraWork::Starting && numberField(body, 1) == 2) captureRejected_ = true;
            View video;
            if (work_ == CameraWork::Stopping && pb::getBytes(body, 2, video)) {
                const String path = stringField(video, 1);
                if (path.startsWith("/")) {
                    captureSaved_ = mediaType(path);
                    setCaptureState(0, 0);
                }
            }
            if (work_ == CameraWork::None && capturing()) {
                pollAt_ = millis();
                captureUpdateAt_ = pollAt_ - 3001;
            }
            completeCaptureIfConfirmed();
            break;
        }
        case 8208: {
            const auto state = numberField(body, 1);
            if (state <= INT32_MAX) setCaptureState(state, std::min<uint64_t>(numberField(body, 2), UINT32_MAX));
            completeCaptureIfConfirmed();
            break;
        }
        case 8275:
            if (body.size) setMode(numberField(body, 1), numberField(body, 2));
            break;
        case 8351: {
            View media;
            if (!pb::getBytes(body, 1, media) || numberField(media, 2) != 2) break;
            String path = stringField(media, 1);
            if (!path.length()) break;
            Serial.printf("[UCD2] Media saved %s\n", path.c_str());
            if (work_ == CameraWork::Photo && mediaType(path) == CameraMedia::Photo) {
                captureSaved_ = CameraMedia::Photo;
                completeCaptureIfConfirmed();
            }
            break;
        }
    }
}

bool Insta360BLE::readMode(View body) {
    View fields;
    uint64_t photo = 0, video = 0;
    if (!pb::getBytes(body, 2, fields) || !optionNumber(body, fields, 40, photo) ||
        !optionNumber(body, fields, 41, video)) return false;
    setMode(photo, video);
    return mode_ != CameraMode::Unknown;
}

void Insta360BLE::setMode(uint64_t photo, uint64_t video) {
    CameraMode newMode = CameraMode::Unknown;
    for (uint8_t i = 0; i < CameraModeCount; ++i) {
        const auto& spec = CameraModes[i];
        if ((spec.option == 40 && video == 100 && photo == spec.subMode) ||
            (spec.option == 41 && photo == 100 && video == spec.subMode)) {
            newMode = static_cast<CameraMode>(i);
            break;
        }
    }
    ++modeRevision_;
    if (mode_ != newMode) {
        mode_ = newMode;
        imageMode_ = CameraMode::Unknown;
        Serial.printf("[UCD2] Mode photo=%llu video=%llu\n", static_cast<unsigned long long>(photo), static_cast<unsigned long long>(video));
    }
}

void Insta360BLE::setCaptureState(int state, uint32_t seconds) {
    captureState_ = state;
    captureSeconds_ = seconds;
    captureUpdateAt_ = millis();
    ++captureRevision_;
}

void Insta360BLE::completeCaptureIfConfirmed() {
    if (!captureAck_) return;
    const bool freshStatus = captureRevision_ != startCaptureRevision_;
    if (work_ == CameraWork::Starting) {
        if (captureRejected_) finishWork("Capture rejected");
        else if (freshStatus && continuousCapture()) finishWork("Capture started");
    } else if (work_ == CameraWork::Stopping && (captureSaved_ != CameraMedia::None || (freshStatus && captureState_ == 0))) {
        if (captureSaved_ != CameraMedia::None) lastSave_ = {captureSaved_, millis()};
        finishWork(captureSaved_ == CameraMedia::Video ? "Video saved" :
                   captureSaved_ == CameraMedia::Photo ? "Photo saved" : "Capture stopped");
    } else if (work_ == CameraWork::Photo && captureSaved_ == CameraMedia::Photo) {
        // The camera can still report state 4 until its final idle notification.
        lastSave_ = {CameraMedia::Photo, millis()};
        finishWork("Photo saved");
    }
}

void Insta360BLE::finishWork(const char* message) {
    work_ = CameraWork::None;
    captureAck_ = false;
    show(message);
}

void Insta360BLE::readBattery(View body) {
    const uint64_t level = numberField(body, 2);
    if (level <= 100) info_.battery = level;
}

void Insta360BLE::readInfo(View body) {
    View fields;
    if (!pb::getBytes(body, 2, fields)) return;
    String text = stringField(fields, 48);
    if (text.length()) info_.name = text;
    text = stringField(fields, 30);
    if (text.length()) info_.firmware = text;
    text = stringField(fields, 15);
    if (text.length()) info_.serial = text;
    if (info_.name.length() && pb::containsVarint(body, 1, 48)) {
        Serial.printf("[UCD2] %s %s S/N %s\n", info_.name.c_str(), info_.firmware.c_str(), info_.serial.c_str());
    }

    View battery;
    if (pb::getBytes(fields, 11, battery)) readBattery(battery);
    View storage;
    if (pb::getBytes(fields, 20, storage)) {
        info_.cardState = numberField(storage, 1);
        info_.cardLocation = numberField(storage, 4);
        info_.freeBytes = numberField(storage, 2);
        info_.totalBytes = numberField(storage, 3);
        Serial.printf("[UCD2] Storage state=%d free=%llu total=%llu\n", info_.cardState,
                      static_cast<unsigned long long>(info_.freeBytes), static_cast<unsigned long long>(info_.totalBytes));
    }
    pb::Reader reader(fields);
    pb::Field field;
    while (reader.next(field)) {
        if (field.number == 176 && field.wire == pb::Delimited) {
            storage = field.bytes;
            Serial.printf("[UCD2] Storage location=%llu state=%llu free=%llu total=%llu\n",
                          static_cast<unsigned long long>(numberField(storage, 4)),
                          static_cast<unsigned long long>(numberField(storage, 1)),
                          static_cast<unsigned long long>(numberField(storage, 2)),
                          static_cast<unsigned long long>(numberField(storage, 3)));
            printPayload("Storage option 176 entry", storage);
        }
    }

    uint64_t value;
    if (optionNumber(body, fields, 97, value)) info_.wake = value != 0;
    if (optionNumber(body, fields, 14, value)) info_.mute = value != 0;
    if (optionNumber(body, fields, 128, value)) info_.grid = value != 0;
}

bool Insta360BLE::readImageOptions(View body) {
    if (imageRequestMode_ != mode_) return false;
    View fields;
    if (!pb::getBytes(body, 2, fields)) return false;
    int32_t values[static_cast<uint8_t>(ImageOption::Count)];
    for (uint8_t index = 0; index < static_cast<uint8_t>(ImageOption::Count); ++index) {
        const uint16_t field = ImageFields[index];
        const auto option = static_cast<ImageOption>(index);
        int32_t value = UnknownValue;
        uint64_t raw = 0;
        if (option == ImageOption::Zoom) {
            if (pb::getFixed64(fields, field, raw)) {
                double factor;
                std::memcpy(&factor, &raw, sizeof(factor));
                if (std::isfinite(factor) && factor >= 0.0 && factor <= 100.0) value = std::lround(factor * 100.0);
            }
        } else if (optionNumber(body, fields, field, raw)) {
            if (option == ImageOption::Ev && raw <= UINT32_MAX) {
                value = static_cast<int32_t>(raw >> 1) ^ -static_cast<int32_t>(raw & 1);
            } else if (raw <= INT32_MAX) {
                value = static_cast<int32_t>(raw);
            }
        }
        values[index] = value;
        if (value != UnknownValue) Serial.printf("[UCD2] Image opt %u = %ld\n", field, static_cast<long>(value));
    }
    std::copy(std::begin(values), std::end(values), std::begin(imageValues_));
    imageMode_ = mode_;
    return true;
}
