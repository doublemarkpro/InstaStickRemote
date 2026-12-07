#include "remote_ui.h"

namespace {
constexpr uint16_t kBg       = 0x0841;  // Deep charcoal (#090B0F)
constexpr uint16_t kDivider  = 0x1926;  // Subtle slate border
constexpr uint16_t kText     = 0xF7BE;  // Crisp white
constexpr uint16_t kMuted    = 0x94B2;  // Muted slate
constexpr uint16_t kRed      = 0xE9A7;  // Record red (#EF4444)
constexpr uint16_t kYellow   = 0xFE62;  // Photo yellow (#FACC15)
constexpr uint16_t kCyan     = 0x3DFD;  // BLE / Timer cyan (#38BDF8)
constexpr uint16_t kGreen    = 0x4EE8;  // Battery green (#4ADE80)
constexpr uint16_t kOrange   = 0xFD20;  // Warning / scanning orange
}  // namespace

void RemoteUI::begin() {
    M5.Display.setRotation(0);  // Portrait 135x240
    canvas_.setColorDepth(16);
    canvas_.createSprite(135, 240);
}

void RemoteUI::draw(const RemoteUIState& s) {
    if (s.flashActive) {
        canvas_.fillSprite(TFT_WHITE);
        canvas_.pushSprite(0, 0);
        return;
    }

    canvas_.fillSprite(kBg);

    // ===== 1. Top Status Bar (y: 0..28) =====
    uint16_t dotColor = s.bleConnected ? kCyan : (s.bleScanning ? kOrange : kMuted);
    canvas_.fillCircle(12, 14, 4, dotColor);

    canvas_.setTextDatum(middle_left);
    canvas_.setTextFont(2);
    canvas_.setTextSize(1);
    canvas_.setTextColor(s.bleConnected ? kText : kMuted, kBg);
    canvas_.drawString(s.deviceName, 21, 14);

    // Battery indicator on top right
    int pct = constrain(s.batteryPercent, 0, 100);
    canvas_.setTextDatum(middle_right);
    canvas_.setTextFont(1);
    canvas_.setTextColor(kMuted, kBg);
    canvas_.drawString(String(pct) + "%", 107, 14);

    canvas_.drawRoundRect(111, 9, 18, 10, 2, kMuted);
    canvas_.fillRect(129, 12, 2, 4, kMuted);
    int fillW = map(pct, 0, 100, 0, 14);
    if (fillW > 0) {
        canvas_.fillRect(113, 11, fillW, 6, pct > 20 ? kGreen : kRed);
    }

    canvas_.drawFastHLine(8, 28, 119, kDivider);

    // ===== 2. Mode Pill Indicators (y: 38) =====
    const uint16_t modeColors[3] = {kRed, kYellow, kCyan};
    int curX = 48;
    for (int i = 0; i < 3; ++i) {
        bool active = (static_cast<int>(s.mode) == i);
        int w = active ? 18 : 6;
        canvas_.fillRoundRect(curX, 36, w, 5, 2, active ? modeColors[i] : kDivider);
        curX += w + 5;
    }

    // ===== 3. Center Hero Zone (y: 52..196) =====
    canvas_.setTextDatum(middle_center);

    if (s.countdownSeconds > 0) {
        canvas_.setTextFont(2);
        canvas_.setTextSize(1);
        canvas_.setTextColor(kCyan, kBg);
        canvas_.drawString("TIMER SHOT", 67, 74);

        canvas_.setTextFont(7);
        canvas_.setTextSize(1);
        canvas_.setTextColor(kYellow, kBg);
        canvas_.drawString(String(s.countdownSeconds), 67, 128);

        canvas_.setTextFont(2);
        canvas_.setTextColor(kMuted, kBg);
        canvas_.drawString("POSE NOW!", 67, 174);
    } else if (s.mode == RemoteMode::Video) {
        if (s.isRecording) {
            bool blink = ((millis() / 500) % 2) == 0;
            canvas_.fillRoundRect(34, 72, 67, 24, 12, 0x3082);
            canvas_.drawRoundRect(34, 72, 67, 24, 12, kRed);
            if (blink) {
                canvas_.fillCircle(48, 84, 4, kRed);
            }
            canvas_.setTextFont(2);
            canvas_.setTextSize(1);
            canvas_.setTextColor(kRed, 0x3082);
            canvas_.drawString("REC", 74, 84);

            char buf[16];
            snprintf(buf, sizeof(buf), "%02lu:%02lu",
                     static_cast<unsigned long>(s.recSeconds / 60),
                     static_cast<unsigned long>(s.recSeconds % 60));
            canvas_.setTextFont(4);
            canvas_.setTextSize(1);
            canvas_.setTextColor(kText, kBg);
            canvas_.drawString(buf, 67, 130);

            canvas_.setTextFont(2);
            canvas_.setTextColor(kMuted, kBg);
            canvas_.drawString("RECORDING", 67, 166);
        } else {
            canvas_.drawCircle(67, 108, 30, kRed);
            canvas_.drawCircle(67, 108, 29, kRed);
            canvas_.fillCircle(67, 108, 17, kRed);

            canvas_.setTextFont(4);
            canvas_.setTextSize(1);
            canvas_.setTextColor(kText, kBg);
            canvas_.drawString("VIDEO", 67, 158);

            canvas_.setTextFont(2);
            canvas_.setTextColor(kMuted, kBg);
            canvas_.drawString(s.bleConnected ? "READY" : "WAIT BLE", 67, 180);
        }
    } else if (s.mode == RemoteMode::Photo) {
        canvas_.drawCircle(67, 108, 30, kYellow);
        canvas_.drawCircle(67, 108, 29, kYellow);
        // Simple camera glyph
        canvas_.drawRoundRect(49, 98, 36, 22, 4, kYellow);
        canvas_.fillRect(59, 94, 16, 4, kYellow);
        canvas_.drawCircle(67, 109, 6, kYellow);

        canvas_.setTextFont(4);
        canvas_.setTextSize(1);
        canvas_.setTextColor(kText, kBg);
        canvas_.drawString("PHOTO", 67, 158);

        char buf[16];
        snprintf(buf, sizeof(buf), "SHOT #%03lu", static_cast<unsigned long>(s.photoCount));
        canvas_.setTextFont(2);
        canvas_.setTextColor(kYellow, kBg);
        canvas_.drawString(buf, 67, 180);
    } else {
        canvas_.drawCircle(67, 108, 30, kCyan);
        canvas_.drawCircle(67, 108, 29, kCyan);
        canvas_.setTextFont(4);
        canvas_.setTextSize(1);
        canvas_.setTextColor(kCyan, kBg);
        canvas_.drawString("3s", 67, 109);

        canvas_.setTextFont(4);
        canvas_.setTextColor(kText, kBg);
        canvas_.drawString("TIMER", 67, 158);

        canvas_.setTextFont(2);
        canvas_.setTextColor(kMuted, kBg);
        canvas_.drawString("SELFIE 3 SEC", 67, 180);
    }

    // ===== 4. Bottom Guide / Toast Bar (y: 206..239) =====
    canvas_.drawFastHLine(8, 206, 119, kDivider);
    canvas_.setTextFont(2);
    canvas_.setTextSize(1);

    if (!s.toastText.isEmpty()) {
        canvas_.setTextDatum(middle_center);
        canvas_.setTextColor(kCyan, kBg);
        canvas_.drawString(s.toastText, 67, 223);
    } else {
        canvas_.setTextDatum(middle_left);
        canvas_.setTextColor(kMuted, kBg);
        const char* leftHint = s.isRecording ? "1x:STOP" : "1x:SHOOT";
        canvas_.drawString(leftHint, 8, 223);

        canvas_.setTextDatum(middle_right);
        canvas_.setTextColor(kCyan, kBg);
        canvas_.drawString("2x:MODE", 127, 223);
    }

    canvas_.pushSprite(0, 0);
}
