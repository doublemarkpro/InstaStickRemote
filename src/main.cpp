#include <M5Unified.h>
#include <limits>
#include <sys/time.h>
#include "config.h"
#include "insta360_ble.h"
#include "remote_ui.h"
#include "stick_ota.h"

namespace {
Insta360BLE camera;
RemoteUI screen;
RemoteUIState ui;

uint32_t lastActivity = 0;
uint32_t lastDraw = 0;
uint32_t lastBatteryRead = 0;
uint32_t lastHidPoll = 0;
uint32_t lastShake = 0;
uint32_t countdownStart = 0;
uint32_t aPressStart = 0;
bool bHoldHandled = false;
bool screenAwake = true;
bool followConnection = false;
bool firmwareUpdateMode = false;
int32_t clockOffset = 0;

void openPage(RemotePage page, uint8_t cursor = 0) {
    ui.page = page;
    ui.cursor = cursor;
    ui.notice = "";
}

void notice(const char* message) {
    ui.notice = message;
    ui.noticeAt = millis();
}

void wakeScreen() {
    lastActivity = millis();
    if (!screenAwake) {
        screenAwake = true;
        M5.Display.setBrightness(LCD_ACTIVE_BRIGHTNESS);
    }
}

bool cameraIdle() {
    return camera.ready() && camera.captureKnown() && !camera.capturing() && camera.work() == CameraWork::None;
}

void openProfiles() {
    openPage(RemotePage::Profiles, static_cast<uint8_t>(ui.profile));
}

void closeProfiles() {
    if (ui.profile == RemoteProfile::MiniHid) openPage(RemotePage::Home);
    else openPage(RemotePage::Menu, ProfileMenuIndex);
}

RemoteProfile loadProfile() {
    Preferences settings;
    if (settings.begin("stick-ui", true) && settings.getUChar("profile", 0) == static_cast<uint8_t>(RemoteProfile::MiniHid)) {
        return RemoteProfile::MiniHid;
    }
    return RemoteProfile::Ucd2;
}

void applyProfile() {
    const auto profile = static_cast<RemoteProfile>(ui.cursor);
    if (profile == ui.profile) {
        closeProfiles();
        return;
    }
    if (ui.profile == RemoteProfile::Ucd2 &&
        (ui.countdown || camera.capturing() || camera.work() != CameraWork::None || camera.linkBusy())) {
        notice("Camera busy");
        return;
    }
    if (ui.cursor == UpdateMenuIndex) {
        stick_ota::enterOnRestart();
        return;
    }
    Preferences settings;
    if (!settings.begin("stick-ui", false) || settings.putUChar("profile", ui.cursor) != 1) {
        notice("Could not save mode");
        return;
    }
    settings.end();
    notice("Restarting Stick...");
    screen.draw(ui, camera, millis());
    delay(300);
    ESP.restart();
}

void startTimer() {
    ui.countdown = TIMER_SHOT_SECONDS;
    countdownStart = millis();
}

void updateCountdown() {
    if (!ui.countdown) return;
    if (!cameraIdle() || camera.mode() != CameraMode::Photo) {
        ui.countdown = 0;
        return;
    }
    const uint32_t elapsed = (millis() - countdownStart) / 1000;
    if (elapsed >= TIMER_SHOT_SECONDS) {
        ui.countdown = 0;
        camera.shutter();
    } else {
        ui.countdown = TIMER_SHOT_SECONDS - elapsed;
    }
}

void checkShake() {
    if (!ENABLE_SHAKE_TRIGGER || !ui.selfTimer || ui.countdown || ui.page != RemotePage::Home ||
        camera.mode() != CameraMode::Photo || !cameraIdle() || millis() - lastShake < SHAKE_COOLDOWN_MS) return;
    float x, y, z;
    if (M5.Imu.getAccel(&x, &y, &z) && x * x + y * y + z * z >= SHAKE_G_THRESHOLD * SHAKE_G_THRESHOLD) {
        lastShake = millis();
        wakeScreen();
        startTimer();
    }
}

void selectMenu() {
    switch (ui.cursor) {
        case 0:
            if (camera.ready()) {
                openPage(RemotePage::Image);
                camera.getImageOptions();
            }
            break;
        case 1:
            ui.selfTimer = !ui.selfTimer;
            break;
        case 2:
            if (camera.ready()) {
                openPage(RemotePage::Camera);
                camera.refreshInfo();
            }
            break;
        case 3:
            openPage(RemotePage::Power);
            break;
        case 4:
            openPage(RemotePage::Info);
            camera.refreshInfo();
            break;
        case ProfileMenuIndex:
            openProfiles();
            break;
    }
}

void startConnection(bool wake) {
    if (camera.linkBusy()) return;
    if (wake) camera.wakeCamera();
    else camera.reconnect();
    followConnection = camera.link() == CameraLink::Scanning;
}

void selectPower() {
    if (camera.ready() && ui.cursor == 0) {
        openPage(RemotePage::ConfirmOff);
    } else if (camera.ready() && ui.cursor == 1) {
        camera.setToggle(CameraToggle::Wake, camera.toggle(CameraToggle::Wake) == 0);
    } else {
        const bool wake = !camera.ready() && ui.cursor == 0;
        openPage(RemotePage::Home);
        startConnection(wake);
    }
}

void selectImage() {
    if (camera.mode() != CameraMode::Video) return;
    const auto option = static_cast<ImageOption>(ui.cursor);
    const auto& control = imageControl(option);
    if (!control.count) return;
    ui.edit = option;
    uint8_t selected = 0;
    for (uint8_t i = 0; i < control.count; ++i) {
        if (control.choices[i].value == camera.imageValue(option)) selected = i;
    }
    openPage(RemotePage::EditImage, selected);
}

void buttonA() {
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) {
                notice(mini_hid::sendWake() ? "Wake press sent" : "Wake not available");
            } else if (ui.countdown) ui.countdown = 0;
            else if (camera.link() == CameraLink::Offline || camera.link() == CameraLink::Scanning) startConnection(false);
            else if (camera.work() == CameraWork::None && camera.ready()) {
                if (ui.selfTimer && camera.mode() == CameraMode::Photo && cameraIdle()) startTimer();
                else camera.shutter();
            }
            break;
        case RemotePage::Modes:
            camera.selectMode(static_cast<CameraMode>(ui.cursor));
            openPage(RemotePage::Home);
            break;
        case RemotePage::Menu:
            selectMenu();
            break;
        case RemotePage::Image:
            selectImage();
            break;
        case RemotePage::EditImage:
            camera.setImageOption(ui.edit, imageControl(ui.edit).choices[ui.cursor].value);
            openPage(RemotePage::Image, static_cast<uint8_t>(ui.edit));
            break;
        case RemotePage::Camera:
            if (ui.cursor == 2) {
                if (ui.clockReady) camera.syncTime(time(nullptr), clockOffset);
            } else {
                const auto option = ui.cursor == 0 ? CameraToggle::Mute : CameraToggle::Grid;
                camera.setToggle(option, camera.toggle(option) == 0);
            }
            break;
        case RemotePage::Power:
            selectPower();
            break;
        case RemotePage::ConfirmOff:
            if (ui.cursor == 0) openPage(RemotePage::Power);
            else {
                openPage(RemotePage::Home);
                camera.powerOffCamera();
            }
            break;
        case RemotePage::Info:
            camera.refreshInfo();
            break;
        case RemotePage::Profiles:
            applyProfile();
            break;
    }
}

void buttonB() {
    uint8_t count = 0;
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) {
                if (!ui.hid.linked) notice(mini_hid::advertise() ? "Advertising" : "Broadcast failed");
            } else if (cameraIdle() && !ui.countdown) {
                const auto current = static_cast<uint8_t>(camera.mode());
                openPage(RemotePage::Modes, current < CameraModeCount ? (current + 1) % CameraModeCount : 0);
            }
            return;
        case RemotePage::Modes: count = CameraModeCount; break;
        case RemotePage::Menu: count = MainMenuCount; break;
        case RemotePage::Image: count = static_cast<uint8_t>(ImageOption::Count); break;
        case RemotePage::EditImage: count = imageControl(ui.edit).count; break;
        case RemotePage::Camera: count = 3; break;
        case RemotePage::Power: count = camera.ready() ? 3 : 2; break;
        case RemotePage::ConfirmOff: count = 2; break;
        case RemotePage::Info: return;
        case RemotePage::Profiles: count = UpdateMenuIndex + 1; break;
    }
    ui.cursor = (ui.cursor + 1) % count;
}

void holdB() {
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) openProfiles();
            else if (!ui.countdown && !camera.capturing() && camera.work() == CameraWork::None) openPage(RemotePage::Menu);
            break;
        case RemotePage::Modes:
        case RemotePage::Menu: openPage(RemotePage::Home); break;
        case RemotePage::Image: openPage(RemotePage::Menu, 0); break;
        case RemotePage::EditImage: openPage(RemotePage::Image, static_cast<uint8_t>(ui.edit)); break;
        case RemotePage::Camera: openPage(RemotePage::Menu, 2); break;
        case RemotePage::Power: openPage(RemotePage::Menu, 3); break;
        case RemotePage::ConfirmOff: openPage(RemotePage::Power); break;
        case RemotePage::Info: openPage(RemotePage::Menu, 4); break;
        case RemotePage::Profiles: closeProfiles(); break;
    }
}

void updateButtons() {
    if (M5.BtnA.wasPressed()) {
        aPressStart = millis();
        wakeScreen();
    }
    if (M5.BtnA.wasReleased() && millis() - aPressStart < BUTTON_HOLD_MS) {
        wakeScreen();
        buttonA();
    }
    if (M5.BtnB.wasPressed()) {
        bHoldHandled = false;
        wakeScreen();
    }
    if (M5.BtnB.pressedFor(BUTTON_HOLD_MS) && !bHoldHandled) {
        bHoldHandled = true;
        wakeScreen();
        holdB();
    }
    if (M5.BtnB.wasReleased() && !bHoldHandled) {
        wakeScreen();
        buttonB();
    }
}

void updatePower() {
    const uint32_t now = millis();
    if (followConnection && (camera.ready() || camera.link() == CameraLink::Offline)) followConnection = false;
    if (camera.capturing() || camera.work() != CameraWork::None || followConnection || ui.countdown) {
        if (!screenAwake) wakeScreen();
        lastActivity = now;
        return;
    }
    if (screenAwake && now - lastActivity >= SCREEN_OFF_TIMEOUT_MS) {
        screenAwake = false;
        M5.Display.setBrightness(0);
    }
    if (now - lastActivity >= AUTO_SLEEP_TIMEOUT_MS && camera.link() != CameraLink::Connecting) {
        lastActivity = now;
        if (ui.profile == RemoteProfile::MiniHid) mini_hid::stop();
        else camera.disconnect();
        M5.Power.powerOff();
    }
}

void handleSerial(const char* command) {
    if (!*command) return;
    wakeScreen();
    if (ui.profile == RemoteProfile::MiniHid) {
        Serial.println("[MINI-HID] Hold B to select the UCD2 profile for camera commands.");
        return;
    }
    if (!strcmp(command, "auth")) camera.checkAuthorization();
    else if (!strcmp(command, "secure")) camera.checkEncryption();
    else if (!strcmp(command, "info")) camera.refreshInfo();
    else if (!strcmp(command, "image")) camera.getImageOptions();
    else if (!strncmp(command, "ev ", 3)) {
        long value;
        char extra;
        if (sscanf(command + 3, "%ld %c", &value, &extra) == 1 && value > INT32_MIN && value < INT32_MAX) {
            camera.setImageOption(ImageOption::Ev, value);
        } else {
            Serial.println("Usage: ev <signed raw value>");
        }
    } else if (!strncmp(command, "clock ", 6)) {
        long long utc;
        long offset;
        char extra;
        if (sscanf(command + 6, "%lld %ld %c", &utc, &offset, &extra) == 2 &&
            utc >= 1577836800 && utc <= std::numeric_limits<time_t>::max() && offset >= -43200 && offset <= 50400) {
            const timeval clock = {static_cast<time_t>(utc), 0};
            if (!settimeofday(&clock, nullptr)) {
                clockOffset = offset;
                ui.clockReady = true;
                Serial.println("Stick clock set. Camera > Sync time sends it to the camera.");
            } else {
                Serial.println("Stick clock update failed");
            }
        } else {
            Serial.println("Usage: clock <UTC Unix seconds> <offset seconds>");
        }
    } else {
        Serial.println("Commands: info, image, auth, secure, ev <raw>, clock <UTC seconds> <offset seconds>");
    }
}

void updateSerial() {
    static char line[96];
    static size_t length = 0;
    static bool overflow = false;
    for (size_t read = 0; read < sizeof(line) && Serial.available(); ++read) {
        const char c = Serial.read();
        if (c == '\r' || c == '\n') {
            line[length] = '\0';
            if (!overflow) handleSerial(line);
            length = 0;
            overflow = false;
        } else if (!overflow && length < sizeof(line) - 1) {
            line[length++] = c;
        } else {
            overflow = true;
        }
    }
}

void syncPage(bool wasReady, CameraMode previousMode) {
    if (camera.capturing() && ui.page != RemotePage::Home) openPage(RemotePage::Home);
    if (wasReady != camera.ready()) {
        if (ui.page == RemotePage::Power) ui.cursor = 0;
        if (!camera.ready() && (ui.page == RemotePage::Modes || ui.page == RemotePage::Image ||
            ui.page == RemotePage::EditImage || ui.page == RemotePage::Camera || ui.page == RemotePage::ConfirmOff)) {
            openPage(RemotePage::Home);
        }
    }
    if (previousMode != camera.mode()) {
        if (ui.page == RemotePage::EditImage) openPage(RemotePage::Image, static_cast<uint8_t>(ui.edit));
        if (ui.page == RemotePage::Image) camera.getImageOptions();
    }
}

void updateMiniHid() {
    mini_hid::update();
    const uint32_t now = millis();
    if (now - lastHidPoll < 50) return;
    lastHidPoll = now;
    const auto status = mini_hid::status();
    if (status.advertising != ui.hid.advertising || status.linked != ui.hid.linked ||
        status.secure != ui.hid.secure || status.subscribed != ui.hid.subscribed) wakeScreen();
    ui.hid = status;
}
}  // namespace

void setup() {
    auto cfg = M5.config();
    M5.begin(cfg);
    Serial.begin(115200);
    M5.Display.setBrightness(LCD_ACTIVE_BRIGHTNESS);
    firmwareUpdateMode = stick_ota::startIfRequested();
    if (firmwareUpdateMode) return;
    screen.begin();
    ui.profile = loadProfile();
    lastActivity = millis();
    ui.stickBattery = M5.Power.getBatteryLevel();
    lastBatteryRead = millis();
    if (ui.profile == RemoteProfile::MiniHid) {
        mini_hid::begin();
        ui.hid = mini_hid::status();
    } else {
        camera.begin();
    }
    screen.draw(ui, camera, millis());
    stick_ota::acceptRunningImage();
}

void loop() {
    M5.update();
    if (firmwareUpdateMode) {
        stick_ota::update();
        delay(10);
        return;
    }
    if (ui.profile == RemoteProfile::MiniHid) {
        updateMiniHid();
    } else {
        const bool wasReady = camera.ready();
        const CameraMode previousMode = camera.mode();
        camera.update();
        syncPage(wasReady, previousMode);
    }
    updateButtons();
    if (ui.profile == RemoteProfile::Ucd2) {
        updateCountdown();
        checkShake();
    }
    updateSerial();
    updatePower();

    const uint32_t now = millis();
    if (screenAwake && now - lastDraw >= (screen.animated(ui, camera, now) ? 50 : 100)) {
        lastDraw = now;
        if (ui.page == RemotePage::Info && now - lastBatteryRead >= 1000) {
            ui.stickBattery = M5.Power.getBatteryLevel();
            lastBatteryRead = now;
        }
        screen.draw(ui, camera, now);
    }
    delay(10);
}
