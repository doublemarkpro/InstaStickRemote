#include <M5Unified.h>
#include <cmath>
#include "config.h"
#include "insta360_ble.h"
#include "remote_ui.h"

namespace {
Insta360BLE gBle;
RemoteUI gUi;
RemoteUIState gState;

uint32_t gLastActivityMs = 0;
uint32_t gRecStartMs = 0;
uint32_t gFlashEndMs = 0;
uint32_t gToastEndMs = 0;
uint32_t gCountdownTickMs = 0;
uint32_t gLastUiDrawMs = 0;
uint32_t gLastShakeMs = 0;

bool gScreenAwake = true;

// Button A single / double / long-press state machine
uint8_t gClickCount = 0;
uint32_t gLastReleaseMs = 0;
bool gLongPressHandled = false;

void wakeScreen() {
    gLastActivityMs = millis();
    if (!gScreenAwake) {
        gScreenAwake = true;
        M5.Display.setBrightness(LCD_ACTIVE_BRIGHTNESS);
    }
}

void showToast(const String& text, uint32_t durationMs = 1600) {
    gState.toastText = text;
    gToastEndMs = millis() + durationMs;
}

void triggerFlash() {
    gState.flashActive = true;
    gFlashEndMs = millis() + 200;
}

void enterSleep() {
    showToast("SLEEPING...", 600);
    gUi.draw(gState);
    delay(350);

    if (gState.isRecording) {
        gBle.stopVideo();
        gState.isRecording = false;
        delay(120);
    }

    gBle.disconnect();
    M5.Display.setBrightness(0);
    M5.Power.powerOff();  // Press StickS3 power/main button to wake
}

void fireShutter() {
    wakeScreen();
    if (gState.countdownSeconds > 0) return;

    if (!gBle.isConnected()) {
        showToast("NO CAMERA!");
        gBle.startScan();
        return;
    }

    if (gState.mode == RemoteMode::Video) {
        if (!gState.isRecording) {
            if (gBle.startVideo()) {
                gState.isRecording = true;
                gState.recSeconds = 0;
                gRecStartMs = millis();
                showToast("REC STARTED");
            } else {
                showToast("TX FAILED");
            }
        } else {
            if (gBle.stopVideo()) {
                gState.isRecording = false;
                showToast("REC STOPPED");
            } else {
                showToast("TX FAILED");
            }
        }
    } else if (gState.mode == RemoteMode::Photo) {
        if (gBle.takePhoto()) {
            gState.photoCount++;
            triggerFlash();
            showToast("CAPTURED!");
        } else {
            showToast("TX FAILED");
        }
    } else {
        gState.countdownSeconds = TIMER_SHOT_SECONDS;
        gCountdownTickMs = millis();
        showToast("TIMER 3s");
    }
}

void cycleMode() {
    wakeScreen();
    if (gState.isRecording || gState.countdownSeconds > 0) {
        showToast("STOP FIRST");
        return;
    }
    uint8_t next = (static_cast<uint8_t>(gState.mode) + 1) % 3;
    gState.mode = static_cast<RemoteMode>(next);
    const char* names[3] = {"MODE: VIDEO", "MODE: PHOTO", "MODE: 3s"};
    showToast(names[next], 1000);
}

void checkImuShake() {
    if (!ENABLE_SHAKE_TRIGGER) return;
    if (gState.isRecording || gState.countdownSeconds > 0) return;
    if (millis() - gLastShakeMs < SHAKE_COOLDOWN_MS) return;

    float ax = 0, ay = 0, az = 0;
    if (M5.Imu.getAccel(&ax, &ay, &az)) {
        float mag = sqrtf(ax * ax + ay * ay + az * az);
        if (mag >= SHAKE_G_THRESHOLD) {
            gLastShakeMs = millis();
            wakeScreen();
            gState.mode = RemoteMode::Timer3s;
            gState.countdownSeconds = TIMER_SHOT_SECONDS;
            gCountdownTickMs = millis();
            showToast("SHAKE -> 3s");
        }
    }
}

void handleButtons() {
    // Front Blue Button (BtnA): single=shoot, double=mode, long=sleep
    if (M5.BtnA.pressedFor(LONG_PRESS_SLEEP_MS) && !gLongPressHandled) {
        gLongPressHandled = true;
        gClickCount = 0;
        enterSleep();
        return;
    }

    if (M5.BtnA.wasReleased()) {
        if (gLongPressHandled) {
            gLongPressHandled = false;
        } else {
            wakeScreen();
            gClickCount++;
            gLastReleaseMs = millis();
            if (gClickCount >= 2) {
                gClickCount = 0;
                cycleMode();
            }
        }
    }

    if (gClickCount == 1 && (millis() - gLastReleaseMs >= DOUBLE_CLICK_WINDOW_MS)) {
        gClickCount = 0;
        fireShutter();
    }

    // Side Button (BtnB): single=cycle mode, long=force re-scan
    if (M5.BtnB.wasReleased()) {
        wakeScreen();
        cycleMode();
    }
    if (M5.BtnB.pressedFor(1200)) {
        wakeScreen();
        showToast("RESCAN BLE");
        gBle.startScan();
    }
}

void updateTimersAndPower() {
    const uint32_t now = millis();

    if (gState.flashActive && now >= gFlashEndMs) {
        gState.flashActive = false;
    }

    if (!gState.toastText.isEmpty() && now >= gToastEndMs) {
        gState.toastText = "";
    }

    if (gState.isRecording) {
        gState.recSeconds = (now - gRecStartMs) / 1000;
        gLastActivityMs = now;  // Keep awake while recording
    }

    if (gState.countdownSeconds > 0 && (now - gCountdownTickMs >= 1000)) {
        gCountdownTickMs = now;
        gState.countdownSeconds--;
        if (gState.countdownSeconds == 0) {
            if (gBle.takePhoto()) {
                gState.photoCount++;
                triggerFlash();
                showToast("CAPTURED!");
            } else {
                showToast("TX FAILED");
            }
        }
    }

    // Low-power screen auto-off (BLE remains active for instant response)
    if (gScreenAwake && !gState.isRecording && gState.countdownSeconds == 0 &&
        (now - gLastActivityMs >= SCREEN_OFF_TIMEOUT_MS)) {
        gScreenAwake = false;
        M5.Display.setBrightness(0);
    }

    // Auto deep power-off after long inactivity
    if (!gState.isRecording && gState.countdownSeconds == 0 &&
        (now - gLastActivityMs >= AUTO_SLEEP_TIMEOUT_MS)) {
        enterSleep();
    }
}
}  // namespace

void setup() {
    auto cfg = M5.config();
    M5.begin(cfg);
    Serial.begin(115200);

    M5.Display.setBrightness(LCD_ACTIVE_BRIGHTNESS);
    gUi.begin();
    gBle.begin();

    gLastActivityMs = millis();
    gState.batteryPercent = M5.Power.getBatteryLevel();
    gUi.draw(gState);
}

void loop() {
    M5.update();
    gBle.update();
    handleButtons();
    checkImuShake();
    updateTimersAndPower();

    // Sync BLE & battery status to UI state
    gState.bleConnected = gBle.isConnected();
    gState.bleScanning = gBle.isScanning();
    gState.deviceName = gBle.deviceName();
    gState.batteryPercent = M5.Power.getBatteryLevel();

    if (gScreenAwake && (millis() - gLastUiDrawMs >= 100)) {
        gLastUiDrawMs = millis();
        gUi.draw(gState);
    }

    delay(15);
}
