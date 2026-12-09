#include "remote_ui.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int Width = 135;
constexpr int Height = 240;
constexpr int Center = Width / 2;
constexpr uint16_t Background = 0x0862;
constexpr uint16_t Surface = 0x10E5;
constexpr uint16_t Divider = 0x29A9;
constexpr uint16_t White = 0xF7DE;
constexpr uint16_t Muted = 0x9D57;
constexpr uint16_t Cyan = 0x06BC;
constexpr uint16_t Teal = 0x3719;
constexpr uint16_t Red = 0xFAE6;
constexpr uint16_t Amber = 0xFEB0;
constexpr uint32_t SaveMs = 1600;
constexpr uint32_t LinkedMs = 850;
constexpr uint32_t PulseMs = 1200;
constexpr uint32_t NoticeMs = 2400;
constexpr float Radians = 0.01745329252f;

enum Icon : uint8_t { Blank, Photo, Video, Timer, Settings, Power, Info, Grid, ZoomIcon, Audio, Storage, Stick, Bluetooth };

void drawIcon(M5Canvas& canvas, uint8_t icon, int x, int y, int size, uint16_t color) {
    auto dx = [=](int n) { return x + n * size / 16; };
    auto dy = [=](int n) { return y + n * size / 16; };
    auto line = [&](int x0, int y0, int x1, int y1) { canvas.drawLine(dx(x0), dy(y0), dx(x1), dy(y1), color); };
    switch (icon) {
        case Photo:
            canvas.drawRoundRect(dx(1), dy(5), size - 2, 8 * size / 16, 2, color);
            canvas.drawCircle(dx(8), dy(9), std::max(1, size * 2 / 16), color);
            line(5, 4, 11, 4);
            break;
        case Video:
            canvas.drawRoundRect(dx(1), dy(3), 10 * size / 16, 10 * size / 16, 2, color);
            canvas.drawTriangle(dx(11), dy(8), dx(15), dy(5), dx(15), dy(11), color);
            break;
        case Timer:
            canvas.drawCircle(dx(8), dy(9), size * 5 / 16, color);
            line(6, 1, 10, 1);
            line(8, 6, 8, 9);
            line(8, 9, 11, 10);
            break;
        case Settings:
            for (int i = 0; i < 3; ++i) {
                line(2, 4 + i * 4, 14, 4 + i * 4);
                canvas.fillCircle(dx(i == 1 ? 10 : 6), dy(4 + i * 4), 2, color);
            }
            break;
        case Power:
            canvas.fillArc(dx(8), dy(8), size * 6 / 16, size * 5 / 16, 305, 595, color);
            line(8, 1, 8, 8);
            break;
        case Info:
            canvas.drawCircle(dx(8), dy(8), size * 6 / 16, color);
            canvas.drawPixel(dx(8), dy(5), color);
            line(8, 7, 8, 11);
            break;
        case Grid:
            for (int i = 0; i < 2; ++i) {
                const int near = i ? 14 : 2, far = i ? 10 : 6;
                line(near, 2, far, 2);
                line(near, 14, far, 14);
                line(near, 2, near, 6);
                line(near, 14, near, 10);
            }
            break;
        case ZoomIcon:
            canvas.drawCircle(dx(7), dy(7), size * 5 / 16, color);
            line(10, 10, 15, 15);
            break;
        case Audio:
            line(2, 6, 5, 6); line(5, 6, 9, 3); line(9, 3, 9, 13);
            line(9, 13, 5, 10); line(5, 10, 2, 10); line(2, 10, 2, 6);
            line(11, 6, 14, 10); line(14, 6, 11, 10);
            break;
        case Storage:
            line(3, 5, 6, 2); line(6, 2, 13, 2); line(13, 2, 13, 14);
            line(13, 14, 3, 14); line(3, 14, 3, 5); line(8, 4, 8, 7); line(10, 4, 10, 7);
            break;
        case Stick:
            canvas.drawRoundRect(dx(4), dy(1), 8 * size / 16, 14 * size / 16, 2, color);
            line(6, 11, 10, 11);
            break;
        case Bluetooth:
            line(8, 1, 8, 15); line(8, 1, 12, 5); line(12, 5, 4, 11);
            line(4, 4, 12, 11); line(12, 11, 8, 15);
            break;
        default: break;
    }
}

void aperture(M5Canvas& canvas, int x, int y, uint16_t color) {
    constexpr int Radius = 25;
    for (int angle = 0; angle < 360; angle += 60) {
        canvas.fillArc(x, y, Radius, Radius - 3, angle + 3, angle + 57, color);
        const float a = (angle + 7) * Radians;
        const float b = (angle + 58) * Radians;
        const float c = (angle + 84) * Radians;
        canvas.fillTriangle(x + std::cos(a) * 21, y + std::sin(a) * 21,
                            x + std::cos(b) * 21, y + std::sin(b) * 21,
                            x + std::cos(c) * 9, y + std::sin(c) * 9, color);
    }
}

void segments(M5Canvas& canvas, int y, int lit, uint16_t color, bool orbit) {
    constexpr int Count = 12;
    for (int i = 0; i < Count; ++i) {
        const int behind = (lit + Count - i) % Count;
        const uint16_t lineColor = orbit ? (behind < 3 ? color : Divider) : (i < lit ? color : Divider);
        canvas.fillArc(Center, y, 27, 23, -90 + i * 30, -66 + i * 30, lineColor);
    }
}

void checkMark(M5Canvas& canvas, int y, float progress, uint16_t color) {
    const float first = std::min(1.0f, progress * 2.5f);
    const float second = std::max(0.0f, (progress - .4f) / .6f);
    canvas.drawWideLine(Center - 12, y, Center - 12 + 9 * first, y + 9 * first, 2.3f, color);
    if (second > 0) canvas.drawWideLine(Center - 3, y + 9, Center - 3 + 17 * second, y + 9 - 19 * second, 2.3f, color);
}

void smallBattery(M5Canvas& canvas, int x, int y, int level, uint16_t color) {
    canvas.drawRoundRect(x, y, 15, 8, 2, color);
    canvas.fillRect(x + 15, y + 2, 2, 4, color);
    if (level > 0) canvas.fillRect(x + 2, y + 2, std::max(1, std::min(level, 100) * 11 / 100), 4, color);
}

bool recentSave(const Insta360BLE& camera, uint32_t now) {
    return camera.lastSave().media != CameraMedia::None && now - camera.lastSave().at < SaveMs;
}

constexpr ImageChoice OffOn[] = {{0, "Off"}, {1, "On"}};
constexpr ImageChoice Zoom[] = {{100, "1.0x"}, {150, "1.5x"}, {200, "2.0x"}};
constexpr ImageChoice Fov[] = {{1, "Linear"}, {2, "Ultra"}, {13, "Dewarp"}, {14, "Mega"}};
constexpr ImageChoice Stabilization[] = {{1, "Low"}, {2, "Std"}, {3, "High"}};
constexpr ImageChoice Color[] = {{1, "Std"}, {2, "I-Log"}};
constexpr ImageControl ImageControls[] = {
    {"Clarity Zoom", OffOn, 2}, {"Zoom", Zoom, 3}, {"FOV", Fov, 4}, {"Active HDR", OffOn, 2},
    {"Stabilization", Stabilization, 3}, {"Color", Color, 2}, {"EV raw", nullptr, 0},
    {"Resolution", nullptr, 0}, {"WB (K)", nullptr, 0}, {"Option 26", nullptr, 0}
};
static_assert(sizeof(ImageControls) / sizeof(*ImageControls) == static_cast<uint8_t>(ImageOption::Count), "Image menu is incomplete");

String toggleValue(int value) {
    return value < 0 ? "--" : (value ? "On" : "Off");
}

String imageValue(const Insta360BLE& camera, ImageOption option) {
    const int32_t value = camera.imageValue(option);
    if (value == Insta360BLE::UnknownValue) return "--";
    const auto& control = imageControl(option);
    for (uint8_t i = 0; i < control.count; ++i) {
        if (control.choices[i].value == value) return control.choices[i].label;
    }
    if (option == ImageOption::Zoom) return String(value / 100.0, 2) + "x";
    return String(value);
}

const char* workText(CameraWork work) {
    switch (work) {
        case CameraWork::Switching: return "Switching";
        case CameraWork::Starting: return "Starting";
        case CameraWork::Stopping: return "Saving";
        case CameraWork::Photo: return "Capturing";
        case CameraWork::PowerOff: return "Powering off";
        case CameraWork::None: return "";
    }
    return "";
}
}  // namespace

const ImageControl& imageControl(ImageOption option) {
    return ImageControls[static_cast<uint8_t>(option)];
}

void RemoteUI::begin() {
    M5.Display.setRotation(0);
    canvas_.setColorDepth(16);
    canvas_.createSprite(Width, Height);
}

void RemoteUI::text(const String& value, int x, int y, uint16_t color, int font, bool centered) {
    const lgfx::IFont* type = &lgfx::fonts::Font2;
    if (font == 1) type = &lgfx::fonts::Font0;
    else if (font == 7) type = &lgfx::fonts::Font7;
    canvas_.setFont(type);
    canvas_.setTextSize(1);
    if (centered) {
        const int width = canvas_.textWidth(value);
        if (width > Width - 14) canvas_.setTextSize(float(Width - 14) / width);
    }
    canvas_.setTextDatum(centered ? middle_center : middle_left);
    canvas_.setTextColor(color);
    canvas_.drawString(value, x, y);
}

void RemoteUI::heading(const String& value, int y, uint16_t color) {
    canvas_.setFont(&lgfx::fonts::FreeSansBold12pt7b);
    canvas_.setTextSize(1);
    const int width = canvas_.textWidth(value);
    if (width > Width - 16) canvas_.setTextSize(float(Width - 16) / width);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(color);
    canvas_.drawString(value, Center, y);
}

void RemoteUI::footer(const char* a, const char* b, const char* note) {
    canvas_.drawFastHLine(8, 204, 119, Divider);
    const int y = *note ? 216 : 222;
    auto action = [&](const char* label, char key, int x, uint16_t color) {
        canvas_.fillRoundRect(x, y - 7, 14, 14, 3, color);
        text(String(key), x + 7, y, Background, 1, true);
        text(label, x + 18, y, White, 1);
    };
    if (*a && *b) {
        action(a, 'A', 8, Cyan);
        action(b, 'B', 77, Muted);
    } else if (*a || *b) {
        const char* label = *a ? a : b;
        canvas_.setFont(&lgfx::fonts::Font0);
        canvas_.setTextSize(1);
        action(label, *a ? 'A' : 'B', Center - (18 + canvas_.textWidth(label)) / 2, *a ? Cyan : Muted);
    }
    if (*note) text(note, Center, (*a || *b) ? 231 : 222, Muted, 1, true);
}

bool RemoteUI::animated(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) const {
    if (state.page != RemotePage::Home) return false;
    if (state.profile == RemoteProfile::MiniHid) return state.hid.advertising;
    return (camera.link() != CameraLink::Offline && !camera.ready()) ||
           camera.work() != CameraWork::None || camera.capturing() || recentSave(camera, now) ||
           (shownLink_ == CameraLink::Ready && now - linkAt_ < LinkedMs);
}

void RemoteUI::draw(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) {
    now_ = now;
    if (shownLink_ != camera.link()) {
        shownLink_ = camera.link();
        linkAt_ = now;
    }
    canvas_.fillSprite(Background);
    const bool mini = state.profile == RemoteProfile::MiniHid;
    const bool linked = mini ? state.hid.linked : camera.ready();
    text(mini ? "MINI HID" : "ACE PRO 3", 9, 14, White);
    drawIcon(canvas_, Bluetooth, 94, 7, 14, linked ? Cyan : Muted);
    smallBattery(canvas_, 111, 10, mini ? state.stickBattery : camera.info().battery, linked ? White : Divider);
    canvas_.drawFastHLine(8, 27, 119, Divider);

    if (state.page == RemotePage::Profiles) drawProfiles(state);
    else if (state.page == RemotePage::Home && mini) drawMiniHid(state);
    else if (state.page == RemotePage::Home) drawHome(state, camera);
    else if (state.page == RemotePage::Info) drawInfo(state, camera);
    else drawList(state, camera);
    canvas_.pushSprite(0, 0);
}

void RemoteUI::drawLink(const Insta360BLE& camera) {
    const char* title = "Offline";
    const char* detail = camera.deviceLabel();
    const char* stage = "";
    const auto link = camera.link();
    const bool ready = link == CameraLink::Ready;
    switch (link) {
        case CameraLink::Offline:
            if (*camera.feedback()) detail = camera.feedback();
            break;
        case CameraLink::Waking: title = "Waking"; detail = "ORBIT broadcast"; stage = "WAKE"; break;
        case CameraLink::Scanning:
            title = "Scanning";
            detail = camera.scanningAfterWake() ? "After ORBIT" : camera.linkBusy() ? "Before ORBIT" : "Finding camera";
            stage = "SCAN";
            break;
        case CameraLink::Connecting: title = "Connecting"; detail = "Bluetooth link"; stage = "LINK"; break;
        case CameraLink::Syncing: title = "Syncing"; detail = "Read camera state"; stage = "SYNC"; break;
        case CameraLink::Ready: title = "Connected"; stage = "UCD2"; break;
    }
    if (*stage) text(stage, Center, 50, ready ? Teal : Cyan, 1, true);
    if (ready) {
        const auto elapsed = now_ - linkAt_;
        segments(canvas_, 99, std::min<uint32_t>(12, 1 + elapsed / 27), Teal, false);
        checkMark(canvas_, 99, std::min(1.0f, elapsed / 330.0f), Teal);
    } else if (link == CameraLink::Offline) {
        segments(canvas_, 99, 0, Cyan, false);
        drawIcon(canvas_, Bluetooth, Center - 12, 87, 24, Muted);
    } else {
        segments(canvas_, 99, ((now_ - linkAt_) / 65) % 12, Cyan, true);
        drawIcon(canvas_, link == CameraLink::Waking ? Power : Bluetooth, Center - 13, 86, 26, Cyan);
    }
    heading(title, 151, White);
    text(detail, Center, 177, link == CameraLink::Offline ? Amber : Muted, 1, true);
    const bool reconnect = !camera.linkBusy() && (link == CameraLink::Offline || link == CameraLink::Scanning);
    footer(reconnect ? "Reconnect" : "", "", reconnect ? "Hold B: Menu" : ready ? "" : "Please wait");
}

void RemoteUI::drawCapture(const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    text(mode ? mode->label : "Capture", Center, 52, White, 2, true);
    const unsigned long seconds = camera.captureSeconds();
    char elapsed[20];
    if (seconds >= 3600) {
        snprintf(elapsed, sizeof(elapsed), "%lu:%02lu:%02lu", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    } else {
        snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu", seconds / 60, seconds % 60);
    }
    const bool photo = mode && mode->option == 40;
    const uint32_t phase = now_ % PulseMs;
    const uint32_t pulse = std::min(phase, PulseMs - phase);
    canvas_.drawCircle(photo ? 35 : 45, 77, 4 + pulse / 200, 0x8A64);
    canvas_.fillCircle(photo ? 35 : 45, 77, 3, Red);
    text(photo ? "CAPTURE" : "REC", photo ? 46 : 56, 77, Red);
    canvas_.setFont(&lgfx::fonts::FreeMonoBold18pt7b);
    canvas_.setTextSize(1);
    const int width = canvas_.textWidth(elapsed);
    if (width > Width - 14) canvas_.setTextSize(float(Width - 14) / width);
    canvas_.setTextDatum(middle_center);
    canvas_.setTextColor(White);
    canvas_.drawString(elapsed, Center, 118);
    for (int i = 0; i < 9; ++i) {
        canvas_.fillRoundRect(16 + i * 12, 160, 7, 3, 1,
                              (i + 9 - (now_ / 120) % 9) % 9 < 3 ? Red : Divider);
    }
    footer(mode && mode->stop ? "Stop" : "", "", mode && mode->stop ? "" : "Check camera");
}

void RemoteUI::drawSaved(const CameraSave& saved) {
    const uint32_t elapsed = now_ - saved.at;
    constexpr int Y = 99;
    segments(canvas_, Y, std::min<uint32_t>(12, 1 + elapsed / 32), Teal, false);
    checkMark(canvas_, Y, std::min(1.0f, elapsed / 420.0f), Teal);
    heading("SAVED", 151, White);
    text(saved.media == CameraMedia::Photo ? "PHOTO" : "VIDEO", Center, 176, Teal, 2, true);
}

void RemoteUI::drawHome(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    const auto work = camera.work();
    const char* feedback = camera.feedback();
    if (!camera.ready()) {
        drawLink(camera);
    } else if (work != CameraWork::None) {
        if (mode) text(mode->label, Center, 52, Muted, 2, true);
        segments(canvas_, 99, (now_ / 60) % 12, work == CameraWork::Stopping ? Teal : Cyan, true);
        const uint8_t icon = work == CameraWork::Stopping ? Storage :
                             work == CameraWork::PowerOff ? Power : work == CameraWork::Photo ? Photo : Video;
        drawIcon(canvas_, icon, Center - 12, 87, 24, White);
        heading(workText(work), 152, White);
        footer("", "", "Please wait");
    } else if (camera.continuousCapture()) {
        drawCapture(camera);
    } else if (state.countdown) {
        text("SELF-TIMER", Center, 55, Cyan, 2, true);
        text(String(state.countdown), Center, 111, White, 7, true);
        text("Single photo", Center, 167, Muted, 2, true);
        footer("Cancel");
    } else if (recentSave(camera, now_)) {
        drawSaved(camera.lastSave());
    } else if (camera.capturing()) {
        segments(canvas_, 99, (now_ / 60) % 12, Cyan, true);
        drawIcon(canvas_, Photo, Center - 12, 87, 24, White);
        heading("Capturing", 151, White);
        footer("", "", "Please wait");
    } else if (now_ - linkAt_ < LinkedMs) {
        drawLink(camera);
    } else if (!mode || !camera.captureKnown()) {
        drawIcon(canvas_, Info, Center - 16, 73, 32, Cyan);
        text(!mode ? "Unknown mode" : "Checking status", Center, 135, White, 2, true);
        if (*feedback) text(feedback, Center, 173, Amber, 1, true);
        footer("", camera.captureKnown() ? "Modes" : "", "Hold B: Menu");
    } else {
        const bool single = camera.mode() == CameraMode::Photo;
        if (mode->option == 40) aperture(canvas_, Center, 91, Cyan);
        else {
            canvas_.drawCircle(Center, 91, 25, Divider);
            drawIcon(canvas_, Video, Center - 15, 76, 30, Cyan);
        }
        String label(mode->label);
        label.toUpperCase();
        heading(label, 141, White);
        text(*feedback ? feedback : (single && state.selfTimer ? "Self-timer 3s" : "READY"),
             Center, 174, *feedback ? Muted : Cyan, 2, true);
        footer(single ? (state.selfTimer ? "Timer" : "Shoot") : "Start", "Modes", "Hold B: Menu");
    }
}

void RemoteUI::row(int y, const char* label, const String& value, bool selected, uint8_t icon) {
    const uint16_t fg = selected ? Background : White;
    canvas_.fillRoundRect(7, y, 121, 23, 4, selected ? Cyan : Surface);
    if (icon) drawIcon(canvas_, icon, 12, y + 5, 13, selected ? Background : Cyan);
    const int x = icon ? 31 : 13;
    canvas_.setTextSize(1);
    canvas_.setFont(&lgfx::fonts::Font0);
    const int right = 123 - canvas_.textWidth(value);
    canvas_.setFont(&lgfx::fonts::Font2);
    const int font = x + canvas_.textWidth(label) < right - 3 ? 2 : 1;
    text(label, x, y + 11, fg, font);
    text(value, right, y + 11, selected ? Background : Muted, 1);
}

void RemoteUI::drawProfiles(const RemoteUIState& state) {
    text("BLE PROFILE", 10, 42, White);
    row(66, "UCD2 remote", state.profile == RemoteProfile::Ucd2 ? "NOW" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::Ucd2), Video);
    text("Camera control", 31, 101, Muted, 1);
    row(113, "Mini HID", state.profile == RemoteProfile::MiniHid ? "NOW" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::MiniHid), Bluetooth);
    text("Pairing probe", 31, 148, Muted, 1);
    const bool showNotice = *state.notice && now_ - state.noticeAt < NoticeMs;
    text(showNotice ? state.notice : "Switch restarts Stick", Center, 178, showNotice ? Amber : Muted, 2, true);
    footer("Select", "Next", "Hold B: Back");
}

void RemoteUI::drawMiniHid(const RemoteUIState& state) {
    const auto& hid = state.hid;
    const bool wakeReady = hid.secure && hid.subscribed;
    text("PAIRING PROBE", 10, 42, Cyan, 2);
    if (hid.advertising) {
        segments(canvas_, 89, (now_ / 65) % 12, Cyan, true);
        drawIcon(canvas_, Bluetooth, Center - 12, 77, 24, Cyan);
        heading("Advertising", 137, White);
        text("Find Stick on camera", Center, 162, Muted, 1, true);
    } else if (hid.linked) {
        row(62, "Camera link", "OK", false, Bluetooth);
        row(96, "Bond + ENC", hid.secure ? "OK" : "WAIT", false, Info);
        row(130, "Wake CCCD", hid.subscribed ? "OK" : "WAIT", wakeReady, Power);
        text(wakeReady ? "Wake test ready" : "Waiting for camera", Center, 168, wakeReady ? Teal : Muted, 2, true);
    } else {
        drawIcon(canvas_, Bluetooth, Center - 14, 75, 28, Muted);
        heading(hid.available ? "Idle" : "Unavailable", 137, White);
        if (hid.available) text("Start a broadcast window", Center, 161, Muted, 1, true);
    }
    if (*state.notice && now_ - state.noticeAt < NoticeMs) text(state.notice, Center, 190, Amber, 1, true);
    footer(wakeReady ? "Wake" : "", hid.available && !hid.linked ? "Advertise" : "", "Hold B: Profile");
}

void RemoteUI::drawList(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "";
    const char* action = "Select";
    uint8_t count = 0;
    const bool offlinePower = state.page == RemotePage::Power && !camera.ready();
    switch (state.page) {
        case RemotePage::Modes: title = "MODES"; count = CameraModeCount; break;
        case RemotePage::Menu: title = "MENU"; count = MainMenuCount; break;
        case RemotePage::Image:
            title = "IMAGE";
            count = static_cast<uint8_t>(ImageOption::Count);
            action = camera.mode() == CameraMode::Video && ImageControls[state.cursor].count ? "Edit" : "";
            break;
        case RemotePage::EditImage: title = imageControl(state.edit).label; count = imageControl(state.edit).count; action = "Apply"; break;
        case RemotePage::Camera: title = "CAMERA"; count = 3; break;
        case RemotePage::Power: title = "POWER"; count = offlinePower ? 2 : 3; break;
        case RemotePage::ConfirmOff: title = "Power off?"; count = 2; break;
        default: break;
    }
    text(title, 10, 42, White, 2);
    if (offlinePower) {
        segments(canvas_, 92, 9, Cyan, false);
        drawIcon(canvas_, Power, Center - 14, 78, 28, Cyan);
    }
    const uint8_t first = state.cursor < 5 ? 0 : state.cursor - 4;
    for (uint8_t i = first; i < count && i - first < 5; ++i) {
        const char* label = "";
        String value;
        uint8_t icon = Blank;
        switch (state.page) {
            case RemotePage::Modes:
                label = CameraModes[i].label;
                icon = CameraModes[i].timelapseType ? Timer : (CameraModes[i].option == 40 ? Photo : Video);
                if (i == static_cast<uint8_t>(camera.mode())) value = "NOW";
                break;
            case RemotePage::Menu: {
                static const char* labels[MainMenuCount] = {"Image", "Self-timer", "Camera", "Power", "Info", "BLE Profile"};
                static const uint8_t icons[MainMenuCount] = {Settings, Timer, Photo, Power, Info, Bluetooth};
                label = labels[i];
                icon = icons[i];
                if (i == 1) value = state.selfTimer ? "3s" : "Off";
                break;
            }
            case RemotePage::Image:
                label = ImageControls[i].label;
                value = imageValue(camera, static_cast<ImageOption>(i));
                icon = i <= 1 ? ZoomIcon : i == 2 ? Grid : Settings;
                break;
            case RemotePage::EditImage:
                label = imageControl(state.edit).choices[i].label;
                break;
            case RemotePage::Camera: {
                static const char* labels[] = {"Mute", "Grid", "Sync time"};
                label = labels[i];
                icon = i == 0 ? Audio : i == 1 ? Grid : Timer;
                if (i == 0) value = toggleValue(camera.toggle(CameraToggle::Mute));
                else if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Grid));
                else value = state.clockReady ? "Ready" : "No clock";
                break;
            }
            case RemotePage::Power:
                if (offlinePower) {
                    label = i == 0 ? "Wake camera" : "Reconnect";
                    icon = i == 0 ? Power : Bluetooth;
                } else {
                    static const char* labels[] = {"Power off", "BT wake-up", "Reconnect"};
                    label = labels[i];
                    icon = i == 0 ? Power : Bluetooth;
                    if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Wake));
                }
                break;
            case RemotePage::ConfirmOff:
                label = i == 0 ? "Cancel" : "Power off";
                icon = i == 0 ? Blank : Power;
                break;
            default: break;
        }
        row((offlinePower ? 126 : 56) + (i - first) * 25, label, value, i == state.cursor, icon);
    }
    const char* feedback = camera.feedback();
    if (*feedback) text(feedback, 10, 192, Cyan, 1);
    else if (count > 5) text(String(state.cursor + 1) + '/' + count, 10, 192, Muted, 1);
    footer(action, "Next", "Hold B: Back");
}

void RemoteUI::drawInfo(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto& info = camera.info();
    text("INFO", 10, 42, White);
    if (!camera.ready()) text("Camera offline", 10, 58, Muted, 1);
    auto battery = [&](int y, uint8_t icon, const char* label, int level) {
        drawIcon(canvas_, icon, 9, y - 7, 15, Cyan);
        text(label, 31, y, White, 2);
        text(level < 0 ? "--" : String(level) + '%', 99, y, White, 1);
        canvas_.fillRoundRect(31, y + 11, 95, 5, 2, Surface);
        if (level > 0) canvas_.fillRect(31, y + 11, std::max(1, std::min(level, 100) * 95 / 100), 5, Cyan);
    };
    battery(73, Photo, "Camera", info.battery);
    battery(109, Stick, "Stick", state.stickBattery);
    canvas_.drawFastHLine(8, 139, 119, Divider);
    drawIcon(canvas_, Storage, 9, 148, 16, Cyan);
    if (info.totalBytes) {
        constexpr double BytesPerGB = 1000000000.0;
        const char* storage = info.cardLocation == 2 ? "INT" : (info.cardLocation == 3 ? "SD" : "Store");
        text(String(info.freeBytes / BytesPerGB, 1) + " GB Free", 31, 153, White);
        text(String(storage) + " / " + String(info.totalBytes / BytesPerGB, 1) + " GB", 31, 170, Muted, 1);
    } else {
        text(info.cardState < 0 ? "Storage --" : "Storage unavailable", 31, 153, Muted, 1);
    }
    text(info.firmware, 8, 190, Muted, 1);
    text(info.serial, 8, 199, Muted, 1);
    footer(camera.ready() ? "Refresh" : "", "", "Hold B: Back");
}
