#include "remote_ui.h"

namespace {
constexpr int Width = 135;
constexpr int Height = 240;
constexpr uint16_t Background = 0x0862;
constexpr uint16_t Divider = 0x2988;
constexpr uint16_t Highlight = 0x19A7;
constexpr uint16_t White = 0xF7BF;
constexpr uint16_t Muted = 0xA5FB;
constexpr uint16_t Cyan = 0x867E;
constexpr uint16_t Red = 0xFB6F;
constexpr uint16_t Yellow = 0xFEAE;
constexpr uint16_t Orange = 0xFDEC;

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

const char* linkText(CameraLink link) {
    switch (link) {
        case CameraLink::Scanning: return "Scanning...";
        case CameraLink::Waking: return "Waking camera...";
        case CameraLink::Connecting: return "Connecting...";
        case CameraLink::Syncing: return "Syncing...";
        case CameraLink::Offline: return "Offline";
        case CameraLink::Ready: return "Ready";
    }
    return "";
}

const char* workText(CameraWork work) {
    switch (work) {
        case CameraWork::Switching: return "Switching...";
        case CameraWork::Starting: return "Starting...";
        case CameraWork::Stopping: return "Saving...";
        case CameraWork::Photo: return "Capturing...";
        case CameraWork::PowerOff: return "Powering off...";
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
    canvas_.setTextFont(font);
    canvas_.setTextSize(1);
    canvas_.setTextDatum(centered ? middle_center : middle_left);
    canvas_.setTextColor(color);
    canvas_.drawString(value, x, y);
}

void RemoteUI::footer(const char* top, const char* bottom) {
    canvas_.drawFastHLine(8, 204, 119, Divider);
    text(top, Width / 2, bottom[0] ? 214 : 222, White, 2, true);
    if (bottom[0]) text(bottom, Width / 2, 230, Muted, 2, true);
}

void RemoteUI::draw(const RemoteUIState& state, const Insta360BLE& camera) {
    canvas_.fillSprite(Background);
    canvas_.fillCircle(11, 14, 3, camera.ready() ? Cyan : Orange);
    text(camera.deviceLabel(), 18, 14, White, 1);
    String battery = camera.ready() && camera.info().battery >= 0 ? String("CAM ") + camera.info().battery + '%' : "CAM --";
    text(battery, 82, 14, Muted, 1);
    canvas_.drawFastHLine(8, 27, 119, Divider);

    if (state.page == RemotePage::Home) drawHome(state, camera);
    else if (state.page == RemotePage::Info) drawInfo(state, camera);
    else drawList(state, camera);
    canvas_.pushSprite(0, 0);
}

void RemoteUI::drawHome(const RemoteUIState& state, const Insta360BLE& camera) {
    constexpr int Center = Width / 2;
    const auto* mode = cameraModeSpec(camera.mode());
    const char* feedback = camera.feedback();
    if (!camera.ready()) {
        text("CAMERA", Center, 58, Muted, 2, true);
        text(linkText(camera.link()), Center, 113, White, 2, true);
        if (*feedback) text(feedback, Center, 159, Orange, 1, true);
        const bool reconnect = camera.link() == CameraLink::Offline || camera.link() == CameraLink::Scanning;
        footer(reconnect ? "A Reconnect" : "Please wait", "Hold B: Menu");
        return;
    }
    if (camera.work() != CameraWork::None) {
        text(mode ? mode->label : "CAMERA", Center, 59, Muted, 2, true);
        text(workText(camera.work()), Center, 115, White, 4, true);
        footer("Please wait");
        return;
    }
    if (camera.continuousCapture()) {
        text(mode ? mode->label : "CAPTURE", Center, 54, Muted, 2, true);
        canvas_.fillCircle(50, 81, 3, Red);
        text("REC", 57, 81, Red);
        const unsigned long seconds = camera.captureSeconds();
        char elapsed[20];
        if (seconds >= 3600) {
            snprintf(elapsed, sizeof(elapsed), "%lu:%02lu:%02lu", seconds / 3600, (seconds / 60) % 60, seconds % 60);
        } else {
            snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu", seconds / 60, seconds % 60);
        }
        text(elapsed, Center, 125, White, 4, true);
        text(mode && mode->option == 40 ? "Capturing" : "Recording", Center, 168, Muted, 2, true);
        footer(mode && mode->stop ? "A Stop" : "Check camera");
        return;
    }
    if (state.countdown) {
        text("SELF-TIMER", Center, 58, Cyan, 2, true);
        text(String(state.countdown), Center, 112, Yellow, 7, true);
        text("Single photo", Center, 165, Muted, 2, true);
        footer("A Cancel");
        return;
    }
    if (camera.capturing()) {
        text("Capturing...", Center, 115, White, 4, true);
        footer("Please wait");
        return;
    }
    if (!mode || !camera.captureKnown()) {
        text(!mode ? "Unknown mode" : "Checking status", Center, 113, White, 2, true);
        footer("B Modes", "Hold B: Menu");
        return;
    }

    const bool photo = mode->option == 40;
    const bool single = camera.mode() == CameraMode::Photo;
    const uint16_t color = photo ? Yellow : Red;
    text(photo ? "PHOTO" : "VIDEO", Center, 56, Muted, 2, true);
    canvas_.drawCircle(Center, 101, 24, color);
    canvas_.drawCircle(Center, 101, 23, color);
    if (photo) {
        canvas_.drawRoundRect(Center - 13, 94, 26, 16, 3, color);
        canvas_.drawCircle(Center, 102, 4, color);
        canvas_.fillRect(Center - 6, 91, 10, 3, color);
    } else {
        canvas_.fillCircle(Center, 101, 13, color);
    }
    text(mode->heading, Center, 145, White, 4, true);
    text(*feedback ? feedback : (single && state.selfTimer ? "Self-timer 3s" : "Ready"), Center, 178, Muted, 2, true);
    footer(single ? (state.selfTimer ? "A Timer   B Modes" : "A Shoot   B Modes") : "A Start   B Modes", "Hold B: Menu");
}

void RemoteUI::row(uint8_t index, const char* label, const String& value, bool selected) {
    const int y = 56 + index * 25;
    if (selected) {
        canvas_.fillRect(7, y, 121, 23, Highlight);
        canvas_.fillRect(7, y, 2, 23, Cyan);
    }
    text(label, 13, y + 11, White);
    canvas_.setTextFont(1);
    text(value, 124 - canvas_.textWidth(value), y + 11, Muted, 1);
}

void RemoteUI::drawList(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "";
    const char* hints = "A Select   B Next";
    uint8_t count = 0;
    switch (state.page) {
        case RemotePage::Modes: title = "Modes"; count = CameraModeCount; break;
        case RemotePage::Menu: title = "Menu"; count = 5; break;
        case RemotePage::Image:
            title = "Image";
            count = static_cast<uint8_t>(ImageOption::Count);
            if (camera.mode() != CameraMode::Video) hints = "B Next";
            break;
        case RemotePage::EditImage: title = imageControl(state.edit).label; count = imageControl(state.edit).count; hints = "A Apply   B Next"; break;
        case RemotePage::Camera: title = "Camera"; count = 3; break;
        case RemotePage::Power: title = "Power"; count = camera.ready() ? 3 : 2; break;
        case RemotePage::ConfirmOff: title = "Power off?"; count = 2; break;
        default: break;
    }
    text(title, 10, 42, White, 2);
    const uint8_t first = state.cursor < 5 ? 0 : state.cursor - 4;
    for (uint8_t i = first; i < count && i - first < 5; ++i) {
        const char* label = "";
        String value;
        switch (state.page) {
            case RemotePage::Modes:
                label = CameraModes[i].label;
                if (i == static_cast<uint8_t>(camera.mode())) value = "NOW";
                break;
            case RemotePage::Menu: {
                static const char* labels[] = {"Image", "Self-timer", "Camera", "Power", "Info"};
                label = labels[i];
                if (i == 1) value = state.selfTimer ? "3s" : "Off";
                break;
            }
            case RemotePage::Image:
                label = ImageControls[i].label;
                value = imageValue(camera, static_cast<ImageOption>(i));
                break;
            case RemotePage::EditImage:
                label = imageControl(state.edit).choices[i].label;
                break;
            case RemotePage::Camera: {
                static const char* labels[] = {"Mute", "Grid", "Sync time"};
                label = labels[i];
                if (i == 0) value = toggleValue(camera.toggle(CameraToggle::Mute));
                else if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Grid));
                else value = state.clockReady ? "Ready" : "No clock";
                break;
            }
            case RemotePage::Power:
                if (!camera.ready()) label = i == 0 ? "Wake camera" : "Reconnect";
                else {
                    static const char* labels[] = {"Power off", "BT wake-up", "Reconnect"};
                    label = labels[i];
                    if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Wake));
                }
                break;
            case RemotePage::ConfirmOff:
                label = i == 0 ? "Cancel" : "Power off";
                break;
            default: break;
        }
        row(i - first, label, value, i == state.cursor);
    }
    const char* feedback = camera.feedback();
    if (*feedback) text(feedback, 10, 192, Cyan, 1);
    else if (count > 5) text(String(state.cursor + 1) + '/' + count, 10, 192, Muted, 1);
    footer(hints, "Hold B: Back");
}

void RemoteUI::drawInfo(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto& info = camera.info();
    text("Info", 10, 42, White);
    text(info.name.length() ? "Ace Pro 3" : "Camera offline", 10, 67, White);
    if (info.firmware.length()) text(info.firmware, 10, 88, Muted);
    if (info.serial.length()) text(info.serial, 10, 108, Muted);
    const String camBattery = info.battery < 0 ? "--" : String(info.battery) + '%';
    const String stickBattery = state.stickBattery < 0 ? "--" : String(state.stickBattery) + '%';
    text(String("Cam ") + camBattery + "  Stick " + stickBattery, 10, 134, White, 1);
    if (info.totalBytes) {
        constexpr double BytesPerGB = 1000000000.0;
        const char* storage = info.cardLocation == 2 ? "INT " : (info.cardLocation == 3 ? "SD " : "Store ");
        text(String(storage) + String(info.freeBytes / BytesPerGB, 1) + '/' + String(info.totalBytes / BytesPerGB, 1) + " GB", 10, 157, White);
    } else {
        text(info.cardState < 0 ? "Storage --" : "Storage unavailable", 10, 157, Muted);
    }
    footer(camera.ready() ? "A Refresh" : "", "Hold B: Back");
}
