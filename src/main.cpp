#include <M5Unified.h>
#include <limits>
#include <sys/time.h>
#include "config.h"
#include "insta360_ble.h"
#include "remote_ui.h"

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
bool aHoldHandled = false;
bool aIgnoreRelease = false;
bool bIgnoreRelease = false;
bool bHoldHandled = false;
bool screenAwake = true;
bool forceRedraw = false;
bool followConnection = false;
int32_t clockOffset = 0;
uint16_t savedAccentColor = LCD_DEFAULT_ACCENT;

uint8_t activeBrightness() {
    const uint8_t index = ui.brightnessIndex < LCD_BRIGHTNESS_COUNT ? ui.brightnessIndex : LCD_DEFAULT_BRIGHTNESS_INDEX;
    return LCD_BRIGHTNESS_LEVELS[index];
}

void loadUiSettings() {
    Preferences settings;
    if (!settings.begin("stick-ui", true)) return;
    const uint8_t brightness = settings.getUChar("bright", LCD_DEFAULT_BRIGHTNESS_INDEX);
    if (brightness < LCD_BRIGHTNESS_COUNT) ui.brightnessIndex = brightness;
    savedAccentColor = settings.getUShort("accent", LCD_DEFAULT_ACCENT);
    ui.accentColor = savedAccentColor;
    settings.end();
}

void cycleBrightness() {
    ui.brightnessIndex = (ui.brightnessIndex + 1) % LCD_BRIGHTNESS_COUNT;
    M5.Display.setBrightness(activeBrightness());
    Preferences settings;
    if (settings.begin("stick-ui", false)) {
        settings.putUChar("bright", ui.brightnessIndex);
        settings.end();
    }
    forceRedraw = true;
}

void adjustAccent(uint8_t step) {
    lgfx::rgb565_t color(ui.accentColor);
    switch (ui.cursor) {
        case RedColorIndex: color.r5 = (color.r5 + step) & 31; break;
        case GreenColorIndex: color.g6 = (color.g6 + step) & 63; break;
        case BlueColorIndex: color.b5 = (color.b5 + step) & 31; break;
        case ResetColorIndex: color = LCD_DEFAULT_ACCENT; break;
    }
    if (color.raw == ui.accentColor) return;
    ui.accentColor = color.raw;
    forceRedraw = true;
}

bool saveAccent() {
    if (ui.accentColor == savedAccentColor) return true;

    Preferences settings;
    if (!settings.begin("stick-ui", false)) return false;
    const auto written = settings.putUShort("accent", ui.accentColor);
    settings.end();
    if (written != sizeof(ui.accentColor)) return false;

    savedAccentColor = ui.accentColor;
    return true;
}

void openPage(RemotePage page, uint8_t cursor = 0) {
    ui.page = page;
    ui.cursor = cursor;
    ui.notice = "";
    forceRedraw = true;
}

void notice(const char* message) {
    ui.notice = message;
    ui.noticeAt = millis();
    forceRedraw = true;
}

void wakeScreen() {
    lastActivity = millis();
    if (!screenAwake) {
        screenAwake = true;
        M5.Display.setBrightness(activeBrightness());
        forceRedraw = true;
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
    else openPage(RemotePage::Settings, ProfileSettingIndex);
}

void openConfirmOff(RemotePage returnPage) {
    ui.confirmReturn = returnPage;
    openPage(RemotePage::ConfirmOff, 0);
}

RemoteProfile loadProfile() {
    Preferences settings;
    if (settings.begin("stick-ui", true)) {
        const uint8_t saved = settings.getUChar("profile", 0);
        settings.end();
        if (saved == static_cast<uint8_t>(RemoteProfile::MiniHid)) return RemoteProfile::MiniHid;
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
    Preferences settings;
    if (!settings.begin("stick-ui", false) || settings.putUChar("profile", ui.cursor) != 1) {
        notice("Save failed");
        return;
    }
    settings.end();
    notice("Restarting...");
    screen.draw(ui, camera, millis());
    delay(300);
    ESP.restart();
}

void startTimer() {
    ui.countdown = TIMER_SHOT_SECONDS;
    countdownStart = millis();
    forceRedraw = true;
}

void updateCountdown() {
    if (!ui.countdown) return;
    if (!cameraIdle() || camera.mode() != CameraMode::Photo) {
        ui.countdown = 0;
        forceRedraw = true;
        return;
    }
    const uint32_t elapsed = (millis() - countdownStart) / 1000;
    if (elapsed >= TIMER_SHOT_SECONDS) {
        ui.countdown = 0;
        camera.shutter();
        forceRedraw = true;
    } else if (ui.countdown != TIMER_SHOT_SECONDS - elapsed) {
        ui.countdown = TIMER_SHOT_SECONDS - elapsed;
        forceRedraw = true;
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
        case ModesMenuIndex:
            if (cameraIdle()) {
                const auto current = static_cast<uint8_t>(camera.mode());
                openPage(RemotePage::Modes, current < CameraModeCount ? current : 0);
            } else {
                notice(camera.ready() ? "Camera busy" : "Cam offline");
            }
            break;
        case ImageMenuIndex:
            if (camera.ready()) {
                openPage(RemotePage::Image);
                camera.getImageOptions();
            } else {
                notice("Cam offline");
            }
            break;
        case CameraMenuIndex:
            if (camera.ready()) {
                openPage(RemotePage::Camera);
                camera.refreshInfo();
            } else {
                notice("Cam offline");
            }
            break;
        case PowerMenuIndex:
            openPage(RemotePage::Power);
            break;
        case InfoMenuIndex:
            openPage(RemotePage::Info);
            camera.refreshInfo();
            break;
        case SettingsMenuIndex:
            openPage(RemotePage::Settings);
            break;
    }
}

void selectSetting() {
    switch (ui.cursor) {
        case TimerSettingIndex:
            ui.selfTimer = !ui.selfTimer;
            forceRedraw = true;
            break;
        case BrightnessSettingIndex:
            cycleBrightness();
            break;
        case ProfileSettingIndex:
            openProfiles();
            break;
        case ColorSettingIndex:
            openPage(RemotePage::Color);
            break;
    }
}

void startConnection(bool wake) {
    if (camera.linkBusy()) return;
    if (wake && camera.hasSavedCamera()) camera.wakeCamera();
    else camera.reconnect();
    followConnection = camera.link() == CameraLink::Scanning || camera.link() == CameraLink::Waking;
    forceRedraw = true;
}

uint8_t powerMenuCount() {
    return (camera.ready() ? 3 : 2) + (camera.hasSavedCamera() ? 1 : 0);
}

void selectPower() {
    if (camera.ready()) {
        if (ui.cursor == 0) {
            openConfirmOff(RemotePage::Power);
        } else if (ui.cursor == 1) {
            camera.setToggle(CameraToggle::Wake, camera.toggle(CameraToggle::Wake) == 0);
        } else if (ui.cursor == 2) {
            openPage(RemotePage::Home);
            startConnection(false);
        } else if (camera.hasSavedCamera() && ui.cursor == 3) {
            openPage(RemotePage::Home);
            camera.forgetCamera();
        }
    } else {
        if (ui.cursor == 0) {
            openPage(RemotePage::Home);
            startConnection(true);
        } else if (ui.cursor == 1) {
            openPage(RemotePage::Home);
            startConnection(false);
        } else if (camera.hasSavedCamera() && ui.cursor == 2) {
            openPage(RemotePage::Home);
            camera.forgetCamera();
        }
    }
}

void selectImage() {
    if (camera.mode() != CameraMode::Video) {
        notice("Video only");
        return;
    }
    const auto option = static_cast<ImageOption>(ui.cursor);
    const auto& control = imageControl(option);
    if (!control.count) {
        notice("Read only");
        return;
    }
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
                switch (mini_hid::sendWake()) {
                    case mini_hid::WakeResult::Hid:      notice("HID key sent"); break;
                    case mini_hid::WakeResult::Orbit:    notice("Starting wake"); break;
                    case mini_hid::WakeResult::Busy:     notice("Wake in progress"); break;
                    case mini_hid::WakeResult::NoTarget: notice("Connect in UCD2"); break;
                    case mini_hid::WakeResult::Failed:   notice("Wake failed"); break;
                }
            } else if (ui.countdown) {
                ui.countdown = 0;
                forceRedraw = true;
            } else if (camera.link() == CameraLink::Offline || camera.link() == CameraLink::Scanning) {
                // Quick ORBIT BLE wake when a camera is saved; otherwise direct scan
                startConnection(camera.hasSavedCamera());
            } else if (camera.work() == CameraWork::None && camera.ready()) {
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
        case RemotePage::Settings:
            selectSetting();
            break;
        case RemotePage::Color:
            adjustAccent(1);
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
                else notice("No USB clock");
            } else {
                const auto option = ui.cursor == 0 ? CameraToggle::Mute : CameraToggle::Grid;
                camera.setToggle(option, camera.toggle(option) == 0);
            }
            break;
        case RemotePage::Power:
            selectPower();
            break;
        case RemotePage::ConfirmOff:
            openPage(RemotePage::Home);
            camera.powerOffCamera();
            break;
        case RemotePage::Info:
            camera.refreshInfo();
            break;
        case RemotePage::Profiles:
            applyProfile();
            break;
    }
}

void holdA() {
    if (ui.profile != RemoteProfile::Ucd2) return;
    if (ui.page == RemotePage::Color) {
        adjustAccent(8);
    } else if (ui.page == RemotePage::Home && cameraIdle() && !ui.countdown) {
        openConfirmOff(RemotePage::Home);
    }
}

void buttonB() {
    uint8_t count = 0;
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) {
                if (!ui.hid.linked && !ui.hid.waking) notice(mini_hid::advertise() ? "Advertising" : "Adv failed");
            } else if (cameraIdle() && !ui.countdown) {
                // One-click fast toggle between Photo and Video
                const CameraMode next = camera.mode() == CameraMode::Photo ? CameraMode::Video : CameraMode::Photo;
                camera.selectMode(next);
            } else if (!camera.ready() && !camera.linkBusy()) {
                // Direct BLE scan/reconnect without ORBIT broadcast
                startConnection(false);
            }
            return;
        case RemotePage::Modes: count = CameraModeCount; break;
        case RemotePage::Menu: count = MainMenuCount; break;
        case RemotePage::Settings: count = SettingsCount; break;
        case RemotePage::Color: count = ColorCount; break;
        case RemotePage::Image: count = static_cast<uint8_t>(ImageOption::Count); break;
        case RemotePage::EditImage: count = imageControl(ui.edit).count; break;
        case RemotePage::Camera: count = 3; break;
        case RemotePage::Power: count = powerMenuCount(); break;
        case RemotePage::ConfirmOff:
            openPage(ui.confirmReturn);
            return;
        case RemotePage::Info: return;
        case RemotePage::Profiles: count = static_cast<uint8_t>(RemoteProfile::Count); break;
    }
    ui.cursor = (ui.cursor + 1) % count;
    forceRedraw = true;
}

void holdB() {
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) openProfiles();
            else if (!ui.countdown && !camera.capturing() && camera.work() == CameraWork::None) openPage(RemotePage::Menu);
            break;
        case RemotePage::Modes: openPage(RemotePage::Menu, ModesMenuIndex); break;
        case RemotePage::Menu: openPage(RemotePage::Home); break;
        case RemotePage::Settings: openPage(RemotePage::Menu, SettingsMenuIndex); break;
        case RemotePage::Color:
            if (saveAccent()) openPage(RemotePage::Settings, ColorSettingIndex);
            else notice("Color save failed");
            break;
        case RemotePage::Image: openPage(RemotePage::Menu, ImageMenuIndex); break;
        case RemotePage::EditImage: openPage(RemotePage::Image, static_cast<uint8_t>(ui.edit)); break;
        case RemotePage::Camera: openPage(RemotePage::Menu, CameraMenuIndex); break;
        case RemotePage::Power: openPage(RemotePage::Menu, PowerMenuIndex); break;
        case RemotePage::ConfirmOff: openPage(ui.confirmReturn); break;
        case RemotePage::Info: openPage(RemotePage::Menu, InfoMenuIndex); break;
        case RemotePage::Profiles: closeProfiles(); break;
    }
}

void updateButtons() {
    if (M5.BtnA.wasPressed()) {
        aHoldHandled = false;
        const bool miniWakeKey = ui.profile == RemoteProfile::MiniHid && ui.page == RemotePage::Home;
        aIgnoreRelease = !screenAwake && !miniWakeKey;
        wakeScreen();
    }
    if (M5.BtnA.pressedFor(BUTTON_HOLD_MS) && !aHoldHandled && !aIgnoreRelease) {
        aHoldHandled = true;
        wakeScreen();
        holdA();
    }
    if (M5.BtnA.wasReleased()) {
        const bool fire = !aHoldHandled && !aIgnoreRelease;
        aHoldHandled = false;
        aIgnoreRelease = false;
        if (fire) {
            wakeScreen();
            buttonA();
        }
    }
    if (M5.BtnB.wasPressed()) {
        bHoldHandled = false;
        bIgnoreRelease = !screenAwake;
        wakeScreen();
    }
    if (M5.BtnB.pressedFor(BUTTON_HOLD_MS) && !bHoldHandled) {
        bHoldHandled = true;
        bIgnoreRelease = false;
        wakeScreen();
        holdB();
    }
    if (M5.BtnB.wasReleased()) {
        const bool fire = !bHoldHandled && !bIgnoreRelease;
        bHoldHandled = false;
        bIgnoreRelease = false;
        if (fire) {
            wakeScreen();
            buttonB();
        }
    }
}

void updatePower() {
    const uint32_t now = millis();
    if (followConnection && (camera.ready() || camera.link() == CameraLink::Offline)) followConnection = false;
    if (camera.capturing() || camera.work() != CameraWork::None || followConnection || ui.countdown || ui.hid.waking) {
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
    else if (!strcmp(command, "forget")) camera.forgetCamera();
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
        Serial.println("Commands: info, image, auth, secure, forget, ev <raw>, clock <UTC seconds> <offset seconds>");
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
    if (status.wakeFailed && !ui.hid.wakeFailed) notice("Wake failed");
    if (status.advertising != ui.hid.advertising || status.linked != ui.hid.linked ||
        status.secure != ui.hid.secure || status.subscribed != ui.hid.subscribed ||
        status.waking != ui.hid.waking) wakeScreen();
    ui.hid = status;
}
}  // namespace

void setup() {
    auto cfg = M5.config();
    M5.begin(cfg);
    Serial.begin(115200);
    loadUiSettings();
    M5.Display.setBrightness(activeBrightness());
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
    const uint32_t now = millis();
    screen.syncLink(camera.link(), now);
    screen.draw(ui, camera, now);
}

void loop() {
    M5.update();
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
    screen.syncLink(camera.link(), now);
    const uint32_t batteryInterval = ui.page == RemotePage::Info ? 1000 : 10000;
    if (now - lastBatteryRead >= batteryInterval) {
        ui.stickBattery = M5.Power.getBatteryLevel();
        lastBatteryRead = now;
    }
    if (screenAwake && (forceRedraw || now - lastDraw >= (screen.animated(ui, camera, now) ? 50 : 100))) {
        forceRedraw = false;
        lastDraw = now;
        screen.draw(ui, camera, now);
    }
    delay(10);
}
