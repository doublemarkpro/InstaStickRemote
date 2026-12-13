#include <M5Unified.h>
#include <limits>
#include <sys/time.h>
#include "config.h"
#include "insta360_ble.h"
#include "mini_ce80.h"
#include "remote_ui.h"

namespace {
Insta360BLE camera;
RemoteUI screen;
RemoteUIState ui;
mini_keys::Button miniButton;
mini_keys::ModeAdvance modeAdvance;
uint32_t miniSession = 0, miniLinkAt = 0;
uint8_t miniSequence = 0;
unsigned powerFrames = 0;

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
    ui.screenIndex = display_power::checked(settings.getUChar("screen", display_power::Linked));
    const uint8_t brightness = settings.getUChar("bright", LCD_DEFAULT_BRIGHTNESS_INDEX);
    if (brightness < LCD_BRIGHTNESS_COUNT) ui.brightnessIndex = brightness;
    savedAccentColor = settings.getUShort("accent", LCD_DEFAULT_ACCENT);
    ui.accentColor = savedAccentColor;
    settings.end();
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
    miniButton.cancel();
    modeAdvance.cancel();
    ui.miniSwitching = false;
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

void printDisplay() {
    Serial.printf("[DISPLAY] screen=%s backlight=%s brightness=%u settings=%u uptime=%lu\n",
                  display_power::Presets[ui.screenIndex].label, screenAwake ? "on" : "off",
                  activeBrightness(), unsigned(ui.page == RemotePage::Settings),
                  (unsigned long)(millis() / 1000));
}

void cycleDisplaySetting(bool screenTimeout) {
    uint8_t& current = screenTimeout ? ui.screenIndex : ui.brightnessIndex;
    const uint8_t count = screenTimeout ? display_power::Count : LCD_BRIGHTNESS_COUNT;
    const uint8_t next = (current + 1) % count;
    Preferences settings;
    if (!settings.begin("stick-ui", false) ||
        settings.putUChar(screenTimeout ? "screen" : "bright", next) != 1) {
        notice("Save failed");
        return;
    }
    settings.end();
    current = next;
    ui.notice = "";
    if (!screenTimeout) M5.Display.setBrightness(activeBrightness());
    forceRedraw = true;
    printDisplay();
}

bool cameraIdle() {
    return camera.ready() && camera.captureKnown() && !camera.capturing() && camera.work() == CameraWork::None;
}

void openProfiles() {
    openPage(RemotePage::Profiles, static_cast<uint8_t>(ui.profile));
}

void closeProfiles() {
    openPage(RemotePage::Settings, ProfileSettingIndex);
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
    if (ui.profile == RemoteProfile::MiniHid) {
        const auto state = ce80::capture();
        const auto hid = mini_hid::status();
        if (hid.syncing || hid.waking || (state != mini_keys::Capture::Idle && state != mini_keys::Capture::Unknown)) {
            notice("Camera busy");
            return;
        }
    }
    Preferences settings;
    if (!settings.begin("stick-ui", false) || settings.putUChar("profile", ui.cursor) != 1) {
        notice("Save failed");
        return;
    }
    settings.end();
    notice("Switching BLE");
    screen.draw(ui, camera, millis());
    const bool fromMini = ui.profile == RemoteProfile::MiniHid;
    const uint32_t started = millis();
    if (fromMini) mini_hid::stop();
    else camera.disconnect();
    // Let the BLE host finish the disconnect without restarting advertising
    // or reconnecting in the old profile. Keep a bound if the peer is gone.
    bool released = false;
    do {
        delay(10);
        released = fromMini ? mini_hid::released() : camera.released();
        if (released && millis() - started >= 300) break;
    } while (millis() - started < 2000);
    Serial.printf("[STICK] %s -> %s release=%s elapsed=%lu ms\n",
                  fromMini ? "Mini" : "UCD2", fromMini ? "UCD2" : "Mini",
                  released ? "done" : "timeout", (unsigned long)(millis() - started));
    delay(40);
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
        case ScreenSettingIndex:
        case BrightnessSettingIndex:
            cycleDisplaySetting(ui.cursor == ScreenSettingIndex);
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
            if (ui.profile == RemoteProfile::MiniHid) break; // handled by updateMiniButton
            if (ui.countdown) {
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
    if (ui.page == RemotePage::Color) {
        adjustAccent(8);
    } else if (ui.profile == RemoteProfile::Ucd2 && ui.page == RemotePage::Home && cameraIdle() && !ui.countdown) {
        openConfirmOff(RemotePage::Home);
    }
}

void buttonB() {
    uint8_t count = 0;
    switch (ui.page) {
        case RemotePage::Home:
            if (ui.profile == RemoteProfile::MiniHid) {
                if (!ui.hid.linked && !ui.hid.waking && !ui.hid.syncing)
                    notice(mini_hid::advertise() ? "Advertising" : "Adv failed");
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
        case RemotePage::Settings: count = settingsCount(ui.profile); break;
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
            if (ui.profile == RemoteProfile::MiniHid) openPage(RemotePage::Settings);
            else if (!ui.countdown && !camera.capturing() && camera.work() == CameraWork::None) openPage(RemotePage::Menu);
            break;
        case RemotePage::Modes: openPage(RemotePage::Menu, ModesMenuIndex); break;
        case RemotePage::Menu: openPage(RemotePage::Home); break;
        case RemotePage::Settings:
            if (ui.profile == RemoteProfile::MiniHid) openPage(RemotePage::Home);
            else openPage(RemotePage::Menu, SettingsMenuIndex);
            break;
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

void updateMiniButton() {
    using mini_keys::Action;
    using mini_keys::Context;
    const uint32_t now = millis();
    const uint32_t session = ce80::epoch();
    if (session != miniSession) {
        miniSession = session;
        miniSequence = 0;
    }
    const auto hid = mini_hid::status();
    const bool press = M5.BtnA.wasPressed();
    const bool release = M5.BtnA.wasReleased();
    if (press || release) wakeScreen();
    // An A already down when B opens Settings must not select an item.
    aIgnoreRelease = M5.BtnA.isPressed();
    const bool blocked = !hid.available || hid.waking || hid.syncing || M5.BtnB.isPressed() ||
                         M5.BtnB.wasPressed() || M5.BtnB.wasReleased();
    Context context = Context::Disabled;
    if (!blocked && !hid.linked) context = Context::Offline;
    if (!blocked && hid.linked && hid.secure && ce80::ready() &&
        (ui.miniReady || miniButton.poweringOff())) context = Context::Ready;
    if (!blocked && hid.linked && hid.secure && ce80::standby() && !miniButton.poweringOff())
        context = Context::Standby;
    // Consume a new tap during a switch so it cannot shoot in the old mode.
    const auto action = miniButton.poll(now, modeAdvance.pending() ? Context::Disabled : context,
                                        session, press, release);
    const unsigned replies = ce80::replies();
    const auto capture = ce80::capture();
    const bool available = context == Context::Ready && !press && !release &&
                           !miniButton.pending() && action == Action::None;
    const auto picker = modeAdvance.poll(now, session, replies, capture, available);
    if (picker == mini_keys::ModeAdvance::Event::Timeout) {
        notice("No mode reply");
        Serial.println("[MINI] No mode confirmation");
    } else if (picker == mini_keys::ModeAdvance::Event::Next) {
        if (ce80::replies() == replies &&
            ce80::send(mini_keys::encode(Action::ModeMark, miniSequence), session)) {
            miniSequence += 2;
            Serial.println("[MINI] Mode picker next");
        } else {
            modeAdvance.cancel();
            notice("Check mode");
        }
    }
    if (action == Action::Wake) {
        if (session == ce80::epoch()) {
            const bool fromStandby = context == Context::Standby && ce80::standby();
            const auto result = mini_hid::sendWake(!fromStandby);
            Serial.printf("[MINI] Wake standby=%u result=%u\n", fromStandby, unsigned(result));
            if (result == mini_hid::WakeResult::Orbit) notice("Starting wake");
            if (result == mini_hid::WakeResult::NoTarget) notice("Pair on camera");
            if (result == mini_hid::WakeResult::Failed) notice("Wake failed");
        }
    } else if (action != Action::None) {
        const auto packet = mini_keys::encode(action, miniSequence);
        if (!ce80::send(packet, session)) {
            miniButton.cancel();
            notice("Send failed");
        } else {
            miniSequence += 2;
            if (action == Action::PowerHold) {
                if (!powerFrames++) {
                    Serial.println("[MINI] Hold A: power off request");
                    ui.notice = "";
                    wakeScreen();
                }
            } else if (action == Action::ModeMark) {
                modeAdvance.arm(now, session, replies, capture);
                if (modeAdvance.pending()) ui.notice = "";
                else notice(capture == mini_keys::Capture::Recording ? "Mark sent" : "Camera busy");
            } else {
                notice("Shutter sent");
            }
        }
    }
    if (powerFrames && !miniButton.poweringOff()) {
        Serial.printf("[MINI] End power hold frames=%u\n", powerFrames);
        powerFrames = 0;
    }
    if (ui.miniPoweringOff != miniButton.poweringOff()) forceRedraw = true;
    ui.miniPoweringOff = miniButton.poweringOff();
    if (ui.miniSwitching != modeAdvance.pending()) {
        ui.miniSwitching = modeAdvance.pending();
        ui.miniMode = ce80::mode();
        forceRedraw = true;
    }
}

void updateNormalA();

void updateButtons() {
    if (ui.profile == RemoteProfile::MiniHid && ui.page == RemotePage::Home) {
        updateMiniButton();
    } else {
        updateNormalA();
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

void updateNormalA() {
    if (M5.BtnA.wasPressed()) {
        aHoldHandled = false;
        aIgnoreRelease = !screenAwake;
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
}

void updatePower() {
    const uint32_t now = millis();
    if (followConnection && (camera.ready() || camera.link() == CameraLink::Offline)) followConnection = false;
    const bool mini = ui.profile == RemoteProfile::MiniHid;
    const bool ready = mini ? ui.miniReady : camera.ready();
    const bool busy = mini ? (ui.hid.waking || ui.hid.syncing || ui.miniRecording ||
                              ui.miniPoweringOff || ui.miniSwitching)
                           : (camera.capturing() || camera.work() != CameraWork::None ||
                              followConnection || camera.reconnectPending() || camera.linkBusy() || ui.countdown);
    // Retain a Mini link even in Standby so a long press can still wake the camera.
    const bool allowPowerOff = mini ? !mini_hid::status().linked : camera.link() != CameraLink::Connecting;
    using display_power::Action;
    const auto action = display_power::decide(ui.screenIndex, now - lastActivity, ready, busy, allowPowerOff);
    if (action == Action::KeepAwake) {
        wakeScreen();
        return;
    }
    if (screenAwake && action == Action::BacklightOff) {
        screenAwake = false;
        M5.Display.setBrightness(0);
        printDisplay();
    }
    if (action == Action::PowerOff) {
        lastActivity = now;
        if (ui.profile == RemoteProfile::MiniHid) mini_hid::stop();
        else camera.disconnect();
        M5.Power.powerOff();
    }
}

void handleSerial(const char* command) {
    if (!*command) return;
    if (!strcmp(command, "?")) {
        if (ui.profile == RemoteProfile::MiniHid) {
            const auto hid = mini_hid::status();
            Serial.printf("[STICK] profile=Mini linked=%u secure=%u ready=%u advertising=%u standby=%u\n",
                          hid.linked, hid.secure, hid.secure && ce80::ready() && !ce80::standby(),
                          hid.advertising, ce80::standby());
            ce80::print();
        } else {
            Serial.printf("[STICK] profile=UCD2 ready=%u busy=%u retry=%u pending=%u captureKnown=%u capturing=%u\n",
                          camera.ready(), camera.linkBusy(), camera.retryCount(), camera.reconnectPending(),
                          camera.captureKnown(), camera.capturing());
        }
        printDisplay();
        return;
    }
    wakeScreen();
    if (!strcmp(command, "profile mini") && ui.profile == RemoteProfile::Ucd2) {
        if (ui.page != RemotePage::Home || camera.linkBusy() || camera.work() != CameraWork::None ||
            camera.capturing() || ui.countdown) {
            Serial.println("[STICK] profile switch busy");
            return;
        }
        openProfiles();
        ui.cursor = static_cast<uint8_t>(RemoteProfile::MiniHid);
        applyProfile();
        return;
    }
    if (ui.profile == RemoteProfile::MiniHid) {
        Serial.println("[MINI] A shutter, double mode/mark, hold 2s camera off. Hold B for Settings.");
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
    if (status.linked && !ui.hid.linked) miniLinkAt = now;
    ui.miniStandby = status.linked && ce80::standby();
    ui.miniRecording = status.linked && ce80::capture() == mini_keys::Capture::Recording;
    static unsigned seenMarks = 0;
    const unsigned marks = ce80::marks();
    if (marks != seenMarks) {
        seenMarks = marks;
        if (ui.page == RemotePage::Home && ui.miniRecording) notice("Marked");
    }
    const bool ready = status.secure && !status.syncing && ce80::ready() && !ui.miniStandby;
    ui.miniStats = ready ? ce80::stats() : mini_mode::Stats{};
    ui.miniSeconds = ui.miniRecording ? ce80::recordingSeconds() : 0;
    const CameraMode mode = ready ? ce80::mode() : CameraMode::Unknown;
    if (ui.miniMode != mode) {
        ui.miniMode = mode;
        if (ready && ui.page == RemotePage::Home) wakeScreen();
        forceRedraw = true;
    }
    if (ready != ui.miniReady) {
        wakeScreen();
        forceRedraw = true;
        Serial.printf("[MINI] ready=%u\n", ready);
    }
    ui.miniReady = ready;
    ui.miniWaiting = status.linked && !ready && now - miniLinkAt >= 6000;
    if (status.wakeFailed && !ui.hid.wakeFailed) notice("Wake failed");
    if (status.advertising != ui.hid.advertising || status.linked != ui.hid.linked ||
        status.secure != ui.hid.secure || status.subscribed != ui.hid.subscribed ||
        status.waking != ui.hid.waking) wakeScreen();
    ui.hid = status;
}
}  // namespace

void setup() {
    Serial.setTxBufferSize(4096);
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
        Serial.println("[STICK] profile=Mini");
        ce80::begin();
        ui.hid = mini_hid::status();
    } else {
        Serial.println("[STICK] profile=UCD2");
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
    delay(ui.miniPoweringOff ? 1 : 10);
}
