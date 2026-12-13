#pragma once

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <Preferences.h>
#include <freertos/queue.h>

#include "camera_modes.h"
#include "connection_retry.h"
#include "ucd2.h"
#include "ucd2_crypto.h"

enum class CameraLink : uint8_t { Offline, Scanning, Waking, Connecting, Syncing, Ready };
enum class CameraWork : uint8_t { None, Switching, Starting, Stopping, Photo, PowerOff };
enum class CameraMedia : uint8_t { None, Photo, Video };
enum class CameraToggle : uint16_t { Mute = 14, Wake = 97, Grid = 128 };
enum class ImageOption : uint8_t { Clarity, Zoom, Fov, Hdr, Stabilization, Color, Ev, Resolution, WhiteBalance, Field26, Count };

struct CameraInfo {
    String name;
    String firmware;
    String serial;
    int battery = -1;
    int cardState = -1;
    int cardLocation = 0;
    uint64_t freeBytes = 0;
    uint64_t totalBytes = 0;
    int8_t wake = -1;
    int8_t mute = -1;
    int8_t grid = -1;
};

struct CameraSave {
    CameraMedia media;
    uint32_t at;

    constexpr CameraSave(CameraMedia media = CameraMedia::None, uint32_t at = 0) : media(media), at(at) {}
};

class Insta360BLE {
public:
    void begin();
    void update();
    void reconnect();
    void wakeCamera();
    void disconnect();
    bool released() const;
    void forgetCamera();
    bool hasSavedCamera() const { return savedAddress_.length() > 0 || savedSuffix_.length() > 0; }

    CameraLink link() const { return link_; }
    CameraWork work() const { return work_; }
    CameraMode mode() const { return mode_; }
    bool ready() const { return link_ == CameraLink::Ready; }
    bool reconnectPending() const { return retry_.pending(); }
    uint8_t retryCount() const { return retry_.count(); }
    bool scanningAfterWake() const { return link_ == CameraLink::Scanning && wakeRetryScan_; }
    bool linkBusy() const {
        return tryWake_ || scanningAfterWake() || link_ == CameraLink::Waking ||
               link_ == CameraLink::Connecting || link_ == CameraLink::Syncing;
    }
    bool captureKnown() const { return captureState_ >= 0; }
    bool capturing() const { return captureState_ > 0; }
    bool continuousCapture() const { return capturing() && captureState_ != 4 && mode_ != CameraMode::Photo; }
    uint32_t captureSeconds() const { return captureSeconds_; }
    const char* deviceLabel() const { return cameraLabel_[0] ? cameraLabel_ : "ACE PRO 3"; }
    const CameraInfo& info() const { return info_; }
    const char* feedback() const;
    const CameraSave& lastSave() const { return lastSave_; }

    void selectMode(CameraMode mode);
    void shutter();
    void powerOffCamera();
    void refreshInfo();
    int toggle(CameraToggle option) const;
    void setToggle(CameraToggle option, bool value);
    void syncTime(uint64_t utcSeconds, int32_t offsetSeconds);

    void getImageOptions();
    bool imageOptionsCurrent() const { return imageMode_ == mode_ && imageMode_ != CameraMode::Unknown; }
    int32_t imageValue(ImageOption option) const;
    void setImageOption(ImageOption option, int32_t value);
    static constexpr int32_t UnknownValue = INT32_MIN;

    void checkAuthorization();
    void checkEncryption();

    // Called by NimBLE's host task. Parsing and all connection state changes run in loop().
    void onAdvertisement(NimBLEAdvertisedDevice& device);
    void onNotification(uint16_t connection, const uint8_t* data, size_t size);

private:
    enum class Reply : uint8_t {
        None, Modes, Status, Info, SelectMode, ConfirmMode, Capture, PowerOff,
        ToggleSet, ToggleRead, Clock, ImageGet, ImageSet, ImageVerify, Authorization, CryptoCapabilities, CryptoExchange, CryptoProbe
    };
    struct Candidate {
        ble_addr_t address;
        bool hasService;
        char name[24];
    };
    struct ConnectionResult {
        NimBLERemoteCharacteristic* tx = nullptr;
        uint16_t connection = BLE_HS_CONN_HANDLE_NONE;
    };
    struct Notification {
        uint16_t connection;
        uint16_t size;
        uint8_t data[514];
    };
    struct Pending {
        Reply kind = Reply::None;
        uint32_t id = 0;
        uint32_t deadline = 0;
    };

    void beginScan(uint32_t duration);
    bool isCandidate(const Candidate& candidate) const;
    void connect(const Candidate& candidate);
    static void connectTask(void* context);
    ConnectionResult subscribeCamera();
    void acceptConnection(const ConnectionResult& result);
    void startWakeBroadcast();
    void resetLink();
    void retryConnection(const char* reason);
    void saveCameraTarget();
    void updateLink();
    void updateRequests();
    void processNotifications();
    void onMessage(const ucd2::Message& message, bool encrypted);
    void onReply(Reply reply, ucd2::View body);
    void onEvent(uint16_t code, ucd2::View body);
    void requestFailed(Reply reply, const char* reason, bool transient = false);

    void request(Reply kind, uint16_t code, const ucd2::Bytes& body = {}, uint32_t timeout = 2500, bool encrypted = false);
    void getOptions(Reply kind, std::initializer_list<uint16_t> options, bool encrypted = false);
    void setOptions(Reply kind, std::initializer_list<uint16_t> options, const ucd2::Bytes& fields, uint32_t timeout = 2500);
    bool guardIdle();
    bool canSend() const;
    void show(const char* message);

    bool readMode(ucd2::View body);
    void setMode(uint64_t photo, uint64_t video);
    void readInfo(ucd2::View body);
    void readBattery(ucd2::View body);
    bool readImageOptions(ucd2::View body);
    void requestImageOptions(Reply reply);
    void setCaptureState(int state, uint32_t seconds);
    void completeCaptureIfConfirmed();
    void finishWork(const char* message);

    NimBLEClient* client_ = nullptr;
    NimBLERemoteCharacteristic* writeChar_ = nullptr;
    uint16_t connection_ = BLE_HS_CONN_HANDLE_NONE;
    QueueHandle_t candidates_ = nullptr;
    QueueHandle_t notifications_ = nullptr;
    QueueHandle_t connectionResults_ = nullptr;
    Candidate connectionCandidate_{};
    ucd2::Receiver receiver_;
    Ucd2Crypto crypto_;
    Preferences prefs_;

    CameraLink link_ = CameraLink::Offline;
    CameraWork work_ = CameraWork::None;
    CameraMode mode_ = CameraMode::Unknown;
    CameraMode requestedMode_ = CameraMode::Unknown;
    CameraMode imageMode_ = CameraMode::Unknown;
    CameraMode imageRequestMode_ = CameraMode::Unknown;
    CameraInfo info_;
    int32_t imageValues_[static_cast<uint8_t>(ImageOption::Count)]{};
    ImageOption imageRequest_ = ImageOption::Count;
    int32_t imageRequestedValue_ = 0;
    CameraToggle toggleRequest_ = CameraToggle::Wake;
    bool toggleRequestedValue_ = false;

    Pending pending_;
    uint32_t msgId_ = 0;
    uint8_t sequence_ = 0;
    uint8_t syncStep_ = 0;
    int captureState_ = -1;
    uint32_t captureSeconds_ = 0;
    uint32_t captureUpdateAt_ = 0;
    uint32_t captureRevision_ = 0;
    uint32_t startCaptureRevision_ = 0;
    uint32_t modeRevision_ = 0;
    uint32_t startModeRevision_ = 0;
    uint16_t captureCommand_ = 0;
    bool captureAck_ = false;
    CameraMedia captureSaved_ = CameraMedia::None;
    CameraSave lastSave_{};
    bool captureRejected_ = false;
    bool powerAccepted_ = false;
    bool queryMode_ = false;
    bool refreshInfo_ = false;
    bool refreshImage_ = false;
    uint32_t workDeadline_ = 0;
    uint32_t pollAt_ = 0;

    ConnectionRetry retry_;
    bool tryWake_ = false;
    bool wakeRetryScan_ = false;
    uint32_t linkDeadline_ = 0;
    uint32_t syncNotBefore_ = 0;
    bool afterWake_ = false;
    String savedAddress_;
    String savedSuffix_;
    String rejectedAddress_;
    uint32_t rejectedUntil_ = 0;
    char cameraLabel_[10]{};
    const char* feedback_ = "";
    uint32_t feedbackAt_ = 0;
};
