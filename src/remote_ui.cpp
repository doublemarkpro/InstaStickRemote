#include "remote_ui.h"
#include "ui_fonts.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int Width = 135;
constexpr int Height = 240;
constexpr int Center = Width / 2;
constexpr int PanelX = 5;
constexpr int PanelWidth = Width - 2 * PanelX;
constexpr int PanelGap = 5;
constexpr int HalfPanel = (PanelWidth - PanelGap) / 2;
constexpr int StatusHeight = 37;
constexpr int StatusY = Height - PanelX - StatusHeight;
constexpr int TelemetryHeight = 44;
constexpr int HomeTelemetryY = StatusY - PanelGap - TelemetryHeight;
constexpr int MainY = 4;
constexpr int MainHeight = HomeTelemetryY - PanelGap - MainY;
constexpr int MainIconY = 68;
constexpr int MainTitleY = 124;
constexpr int MainValueY = 70;
constexpr int MenuTitleY = 17;
constexpr int RowHeight = 35;
constexpr int RowStep = RowHeight + 3;
constexpr int ListY = 34;
constexpr double BytesPerGB = 1000000000.0;

constexpr uint16_t Background = 0x0042;
constexpr uint16_t Surface    = 0x1127;
constexpr uint16_t SurfaceHi  = 0x220C;
constexpr uint16_t Border     = 0x3A8D;
constexpr uint16_t White      = 0xFFFF;
constexpr uint16_t Muted      = 0xBE7C;
constexpr uint16_t Disabled   = 0x84B4;
constexpr uint16_t Teal       = 0x5FB6;
constexpr uint16_t Red        = 0xFB6E;
constexpr uint16_t Amber      = 0xFE09;

constexpr uint32_t SaveMs = 1500;
constexpr uint32_t LinkedMs = 750;
constexpr uint32_t NoticeMs = 2200;

enum Icon : uint8_t {
    Offline, Bluetooth, Wake, Power, Scan, Link, Photo, Video,
    Timer, Settings, Info, Grid, ZoomIcon, Audio, Storage, Sun,
    Unlink, Modes, Saved, SwitchMode, IconCount, Blank = IconCount
};

#include "ui_icon_bitmaps.inc"

static_assert(sizeof(SmallIcons) / sizeof(*SmallIcons) == IconCount &&
              sizeof(LargeIcons) / sizeof(*LargeIcons) == IconCount, "Keep the atlas in Icon order");

constexpr int RingRadius = 42;
constexpr int RingInnerRadius = 39;
constexpr int IconTileSize = LargeIconSize + 12;
constexpr int IconTileRadius = 8;
constexpr int RingBackingRadius = RingInnerRadius - 2;
// Blitting writes the whole square. Its corners must fit inside the round backing.
static_assert(2 * RingBackingRadius * RingBackingRadius >= LargeIconSize * LargeIconSize,
              "The spinner must clear the icon bitmap");

uint16_t tintPixel(uint16_t color, uint16_t background, int level) {
    const auto mix = [=](int shift, int mask) {
        const int fg = (color >> shift) & mask;
        const int bg = (background >> shift) & mask;
        return ((fg * level + bg * (15 - level) + 7) / 15) << shift;
    };
    return mix(11, 31) | mix(5, 63) | mix(0, 31);
}

float luminance(uint16_t color) {
    const lgfx::rgb565_t rgb(color);
    const auto linear = [](uint8_t level) {
        const float channel = level / 255.0f;
        return channel <= 0.04045f ? channel / 12.92f : std::pow((channel + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * linear(rgb.R8()) + 0.7152f * linear(rgb.G8()) + 0.0722f * linear(rgb.B8());
}

String accentHex(uint16_t color) {
    const lgfx::rgb565_t rgb(color);
    char hex[8];
    snprintf(hex, sizeof(hex), "#%02X%02X%02X", unsigned(rgb.R8()), unsigned(rgb.G8()), unsigned(rgb.B8()));
    return String(hex);
}

struct OutlinePoint {
    int x;
    int y;
};

constexpr int TileExtent = IconTileSize - 1;
constexpr float OutlineStraight = TileExtent - 2 * IconTileRadius;
constexpr float OutlineSide = OutlineStraight + IconTileRadius * 1.570796327f;

OutlinePoint iconOutlinePoint(float distance) {
    const int side = static_cast<int>(distance / OutlineSide);
    const float offset = distance - side * OutlineSide;
    float x = IconTileRadius + offset;
    float y = 0;
    if (offset > OutlineStraight) {
        const float angle = (offset - OutlineStraight) / IconTileRadius;
        x = TileExtent - IconTileRadius + IconTileRadius * std::sin(angle);
        y = IconTileRadius * (1.0f - std::cos(angle));
    }
    // Rotate one straight edge and its following corner around the tile.
    const int px = std::lround(x);
    const int py = std::lround(y);
    switch (side % 4) {
        case 1: return {TileExtent - py, px};
        case 2: return {TileExtent - px, TileExtent - py};
        case 3: return {py, TileExtent - px};
        default: return {px, py};
    }
}

void drawIconOutline(M5Canvas& canvas, uint32_t elapsed, uint16_t color) {
    constexpr uint32_t PeriodMs = 1600;
    constexpr int Segments = 12;
    constexpr float Step = 2.0f;
    constexpr int Left = Center - IconTileSize / 2;
    constexpr int Top = MainIconY - IconTileSize / 2;
    const float start = (elapsed % PeriodMs) * (4 * OutlineSide / PeriodMs);
    auto previous = iconOutlinePoint(start);
    for (int i = 1; i <= Segments; ++i) {
        const auto next = iconOutlinePoint(start + i * Step);
        canvas.drawWideLine(Left + previous.x, Top + previous.y, Left + next.x, Top + next.y, 1.25f, color);
        previous = next;
    }
}

void blitIcon(M5Canvas& canvas, uint8_t icon, int x, int y, int size, uint16_t color, uint16_t background) {
    if (icon >= IconCount) return;
    const uint8_t* pixels = size == LargeIconSize ? LargeIcons[icon] : SmallIcons[icon];
    lgfx::rgb565_t palette[16];
    for (int level = 0; level < 16; ++level) palette[level] = tintPixel(color, background, level);
    canvas.pushImage(x - size / 2, y - size / 2, size, size, pixels, lgfx::palette_4bit, palette);
}

uint16_t batteryColor(int level) {
    if (level <= 15) return Red;
    if (level <= 30) return Amber;
    return Teal;
}

bool recentSave(const Insta360BLE& camera, uint32_t now) {
    return camera.lastSave().media != CameraMedia::None && now - camera.lastSave().at < SaveMs;
}

bool hasActiveNotice(const RemoteUIState& state, uint32_t now) {
    return *state.notice && now - state.noticeAt < NoticeMs;
}

const char* brightnessLabel(uint8_t index) {
    static constexpr const char* Labels[] = {"Low", "Med", "High", "Max", "Min"};
    static_assert(sizeof(Labels) / sizeof(*Labels) == LCD_BRIGHTNESS_COUNT, "Label each brightness preset");
    return Labels[index < LCD_BRIGHTNESS_COUNT ? index : LCD_DEFAULT_BRIGHTNESS_INDEX];
}

constexpr ImageChoice OffOn[] = {{0, "Off"}, {1, "On"}};
constexpr ImageChoice Zoom[] = {{100, "1.0x"}, {150, "1.5x"}, {200, "2.0x"}};
constexpr ImageChoice Fov[] = {{1, "Linear"}, {2, "Ultra"}, {13, "Dewarp"}, {14, "Mega"}};
constexpr ImageChoice Stabilization[] = {{1, "Low"}, {2, "Std"}, {3, "High"}};
constexpr ImageChoice Color[] = {{1, "Std"}, {2, "I-Log"}};
constexpr ImageControl ImageControls[] = {
    {"Clarity", OffOn, 2}, {"Zoom", Zoom, 3}, {"FOV", Fov, 4}, {"HDR", OffOn, 2},
    {"Stab", Stabilization, 3}, {"Color", Color, 2}, {"EV raw", nullptr, 0},
    {"Res", nullptr, 0}, {"WB (K)", nullptr, 0}, {"Opt 26", nullptr, 0}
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
        case CameraWork::Photo: return "Taking photo";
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
    fontDataSmall_.set(ui_fonts::UiFontSmall);
    fontDataBody_.set(ui_fonts::UiFontBody);
    fontDataHeading_.set(ui_fonts::UiFontHeading);
    fontDataTimer_.set(ui_fonts::UiFontTimer);
    fontsLoaded_ =
        fontSmall_.loadFont(&fontDataSmall_) &&
        fontBody_.loadFont(&fontDataBody_) &&
        fontHeading_.loadFont(&fontDataHeading_) &&
        fontTimer_.loadFont(&fontDataTimer_);
    setAccent(LCD_DEFAULT_ACCENT);
}

void RemoteUI::setAccent(uint16_t color) {
    accentColor_ = color;
    const float light = luminance(color);
    const float darkContrast = (light + 0.05f) / (luminance(Background) + 0.05f);
    const float whiteContrast = 1.05f / (light + 0.05f);
    selectedInk_ = darkContrast >= whiteContrast ? Background : White;

    // Lighten small text for contrast. Keep the chosen hue and saturation in the bitmaps.
    const float minInkLight = 4.5f * (luminance(SurfaceHi) + 0.05f) - 0.05f;
    accentInk_ = color;
    for (int level = 1; level <= 15 && luminance(accentInk_) < minInkLight; ++level) {
        accentInk_ = tintPixel(White, color, level);
    }

    accentIconBackground_ = Surface;
    constexpr float IconContrast = 3.0f;
    if (light + 0.05f < IconContrast * (luminance(Surface) + 0.05f)) {
        const float minBackgroundLight = IconContrast * (light + 0.05f) - 0.05f;
        for (int level = 1; level <= 15 && luminance(accentIconBackground_) < minBackgroundLight; ++level) {
            accentIconBackground_ = tintPixel(White, Surface, level);
        }
    }
}

void RemoteUI::syncLink(CameraLink link, uint32_t now) {
    if (shownLink_ != link) {
        shownLink_ = link;
        linkAt_ = now;
    }
}

const lgfx::IFont* RemoteUI::pickFont(int font) const {
    if (fontsLoaded_) {
        if (font == 1) return &fontSmall_;
        if (font == 3) return &fontHeading_;
        if (font == 7) return &fontTimer_;
        return &fontBody_;
    }
    if (font == 1) return &lgfx::fonts::Font0;
    if (font == 3) return &lgfx::fonts::FreeSansBold12pt7b;
    if (font == 7) return &lgfx::fonts::Font7;
    return &lgfx::fonts::Font2;
}

void RemoteUI::text(const String& value, int x, int y, uint16_t color, int font, bool centered, int maxWidth) {
    canvas_.setFont(pickFont(font));
    canvas_.setTextSize(1);
    float scale = font == 7 ? 1.15f : 1.0f;
    if (maxWidth > 0) {
        const int width = canvas_.textWidth(value);
        if (width > 0) scale = std::min(scale, static_cast<float>(maxWidth) / width);
    }
    canvas_.setTextSize(scale);
    canvas_.setTextDatum(centered ? middle_center : middle_left);
    canvas_.setTextColor(color);
    canvas_.drawString(value, x, y);
}

void RemoteUI::heading(const String& value, int y, uint16_t color) {
    text(value, Center, y, color, 3, true, PanelWidth - 8);
}

void RemoteUI::drawTelemetry(const RemoteUIState& state, const Insta360BLE& camera, int y) {
    constexpr int Inner = 6;
    constexpr int TrackWidth = HalfPanel - 2 * Inner;
    constexpr int RightX = PanelX + HalfPanel + PanelGap;
    auto panel = [&](int x, const char* label) {
        canvas_.fillSmoothRoundRect(x, y, HalfPanel, TelemetryHeight, 4, Surface);
        text(label, x + Inner, y + 10, Muted, 1);
    };
    auto batteryCard = [&](int x, const char* label, int level) {
        panel(x, label);
        const int bounded = std::min(level, 100);
        const String percent = bounded < 0 ? "--" : String(bounded) + '%';
        text(percent, x + Inner, y + 25, bounded >= 0 && bounded <= 15 ? Red : White, 3, false, TrackWidth);
        for (int segment = 0; segment < 5; ++segment) {
            const int left = x + Inner + segment * 10;
            canvas_.fillRect(left, y + 37, 8, 3, Border);
            const int charge = std::max(0, std::min(20, bounded - segment * 20));
            if (charge) canvas_.fillRect(left, y + 37, (8 * charge + 19) / 20, 3, batteryColor(bounded));
        }
    };

    batteryCard(PanelX, "STICK", state.stickBattery);
    if (state.profile == RemoteProfile::MiniHid && state.miniReady) {
        batteryCard(RightX, "CAM LINK", state.miniStats.battery);
    } else if (state.profile == RemoteProfile::MiniHid) {
        const auto& hid = state.hid;
        const char* label = hid.secure ? "Paired" : (hid.linked ? "Pairing" : "--");
        panel(RightX, "BLE BOND");
        text(label, RightX + Inner, y + 26, hid.secure ? Teal : White, 2, false, TrackWidth);
        canvas_.fillRect(RightX + Inner, y + 37, TrackWidth, 3, hid.secure ? Teal : Border);
    } else {
        batteryCard(RightX, "CAMERA", camera.ready() ? camera.info().battery : -1);
    }
}

void RemoteUI::status(const String& value, uint16_t color) {
    canvas_.fillSmoothRoundRect(PanelX, StatusY, PanelWidth, StatusHeight, 4, SurfaceHi);
    canvas_.fillRect(PanelX, StatusY + 5, 3, StatusHeight - 10, color);
    text(value, Center + 2, StatusY + StatusHeight / 2, color, 2, true, PanelWidth - 14);
}

void RemoteUI::homeDetail(const char* label, const String& value, uint16_t color) {
    canvas_.fillSmoothRoundRect(PanelX, StatusY, PanelWidth, StatusHeight, 4, Surface);
    canvas_.fillRect(PanelX, StatusY + 5, 3, StatusHeight - 10, color);
    text(label, PanelX + 10, StatusY + 9, color, 1, false, PanelWidth - 16);
    text(value, PanelX + 10, StatusY + 24, White, 2, false, PanelWidth - 16);
}

void RemoteUI::homeCameraDetail(const Insta360BLE& camera) {
    const auto& info = camera.info();
    if (info.totalBytes) {
        const char* location = info.cardLocation == 2 ? "INTERNAL STORAGE" :
                               info.cardLocation == 3 ? "SD STORAGE" : "STORAGE";
        homeDetail(location, String(info.freeBytes / BytesPerGB, 1) + " GB free", accentInk_);
    } else {
        homeDetail("CAMERA", camera.deviceLabel(), accentInk_);
    }
}

void RemoteUI::homePanel(const char* label, uint16_t color) {
    canvas_.fillSmoothRoundRect(PanelX, MainY, PanelWidth, MainHeight, 5, Surface);
    canvas_.drawRoundRect(PanelX, MainY, PanelWidth, MainHeight, 5, tintPixel(Border, Surface, 9));
    canvas_.fillCircle(PanelX + 11, MainY + 12, 2, color);
    text(label, PanelX + 19, MainY + 12, color, 1, false, PanelWidth - 24);
}

void RemoteUI::activityCard(const char* label, const char* title, uint8_t icon, uint16_t statusColor, bool spinning) {
    homePanel(label, statusColor);
    uint16_t iconBackground = accentIconBackground_;
    const bool needsLightBacking = iconBackground != Surface;
    if (spinning) {
        if (needsLightBacking) canvas_.fillCircle(Center, MainIconY, RingBackingRadius, iconBackground);
        const int angle = (now_ / 12) % 360;
        canvas_.fillArc(Center, MainIconY, RingRadius, RingRadius - 2, 0, 360,
                        needsLightBacking ? iconBackground : Border);
        canvas_.fillArc(Center, MainIconY, RingRadius, RingInnerRadius, angle, angle + 100, accentColor_);
    } else {
        if (!needsLightBacking) iconBackground = tintPixel(accentColor_, Surface, 2);
        canvas_.fillSmoothRoundRect(Center - IconTileSize / 2, MainIconY - IconTileSize / 2,
                                    IconTileSize, IconTileSize, IconTileRadius, iconBackground);
        canvas_.drawRoundRect(Center - IconTileSize / 2, MainIconY - IconTileSize / 2,
                              IconTileSize, IconTileSize, IconTileRadius,
                              tintPixel(accentColor_, iconBackground, 5));
    }
    blitIcon(canvas_, icon, Center, MainIconY, LargeIconSize, accentColor_, iconBackground);
    heading(title, MainTitleY, White);
}

bool RemoteUI::animated(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) const {
    if (state.page != RemotePage::Home) return false;
    if (state.profile == RemoteProfile::MiniHid) {
        return state.hid.advertising || state.hid.waking || state.hid.syncing || state.miniPoweringOff || state.miniSwitching ||
               (state.hid.linked && !state.miniReady && !state.miniWaiting);
    }
    return (camera.link() != CameraLink::Offline && !camera.ready()) ||
           camera.work() != CameraWork::None || camera.capturing() || recentSave(camera, now) ||
           (shownLink_ == CameraLink::Ready && now - linkAt_ < LinkedMs);
}

void RemoteUI::draw(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) {
    if (state.accentColor != accentColor_) setAccent(state.accentColor);
    now_ = now;
    syncLink(camera.link(), now);
    canvas_.fillSprite(Background);
    const bool dashboard = state.page == RemotePage::Home || state.page == RemotePage::ConfirmOff;
    if (dashboard) drawTelemetry(state, camera, HomeTelemetryY);
    else if (state.page == RemotePage::Info) drawTelemetry(state, camera, 4);

    if (state.page == RemotePage::Profiles) drawProfiles(state);
    else if (state.page == RemotePage::Color) drawColor(state);
    else if (state.page == RemotePage::ConfirmOff) drawConfirmOff(camera);
    else if (state.page == RemotePage::Home && state.profile == RemoteProfile::MiniHid) drawMiniHid(state);
    else if (state.page == RemotePage::Home) drawHome(state, camera);
    else if (state.page == RemotePage::Info) drawInfo(camera);
    else drawList(state, camera);
    canvas_.pushSprite(0, 0);
}

void RemoteUI::drawLink(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "Offline";
    const char* detailLabel = camera.hasSavedCamera() ? "LAST CAMERA" : "CAMERA";
    const char* detail = camera.hasSavedCamera() ? camera.deviceLabel() : "No camera linked";
    const auto link = camera.link();
    const bool retrying = camera.reconnectPending();
    Icon icon = Offline;
    switch (link) {
        case CameraLink::Offline:
            if (retrying) {
                title = "Reconnecting";
                detailLabel = "AUTO RETRY";
                detail = camera.retryCount() == 1 ? "Attempt 1 of 2" : "Attempt 2 of 2";
                icon = Link;
            } else if (*camera.feedback()) {
                detailLabel = "LINK STATUS";
                detail = camera.feedback();
            }
            break;
        case CameraLink::Waking:
            title = "Waking"; detailLabel = "ORBIT WAKE"; detail = "Sending signal"; icon = Wake;
            break;
        case CameraLink::Scanning:
            title = "Scanning";
            detailLabel = "LINK STATUS";
            detail = camera.scanningAfterWake() ? "Finding woken camera" : "Finding camera";
            icon = Scan;
            break;
        case CameraLink::Connecting:
            title = "Connecting"; detailLabel = "TARGET"; detail = camera.deviceLabel(); icon = Bluetooth;
            break;
        case CameraLink::Syncing:
            title = "Syncing"; detailLabel = "LINK STATUS"; detail = "Reading camera state"; icon = Link;
            break;
        case CameraLink::Ready:
            title = "Connected"; detailLabel = "CAMERA"; detail = camera.deviceLabel(); icon = Link;
            break;
    }

    const uint16_t statusColor = link == CameraLink::Offline && !retrying ? Amber : accentInk_;
    const bool tracing = link == CameraLink::Scanning || link == CameraLink::Waking;
    const bool spinning = link == CameraLink::Connecting || link == CameraLink::Syncing;
    activityCard("CAMERA LINK", title, icon, statusColor, spinning);
    if (tracing) drawIconOutline(canvas_, now_ - linkAt_, accentColor_);
    const bool showNotice = hasActiveNotice(state, now_);
    homeDetail(showNotice ? "STATUS" : detailLabel, showNotice ? state.notice : detail,
               showNotice ? Amber : statusColor);
}

void RemoteUI::drawCapture(const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    const bool photo = mode && mode->option == 40;

    homePanel(photo ? "CAPTURING" : "RECORDING", Red);

    drawElapsed(camera.captureSeconds());
    if (mode) heading(mode->label, MainTitleY, White);
    if (mode && mode->stop) homeCameraDetail(camera);
    else homeDetail("CAPTURE STATUS", "Check camera", Amber);
}

void RemoteUI::drawElapsed(uint32_t elapsedSeconds) {
    const unsigned long seconds = elapsedSeconds;
    char elapsed[20];
    if (seconds >= 3600) {
        snprintf(elapsed, sizeof(elapsed), "%lu:%02lu:%02lu", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    } else {
        snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu", seconds / 60, seconds % 60);
    }
    text(elapsed, Center, MainValueY, White, 7, true, PanelWidth - 12);
}

void RemoteUI::drawSaved(const CameraSave& saved) {
    activityCard("CAPTURE", "Saved", Saved, accentInk_);
    homeDetail("MEDIA", saved.media == CameraMedia::Photo ? "Photo" : "Video", accentInk_);
}

void RemoteUI::drawConfirmOff(const Insta360BLE& camera) {
    activityCard("CAMERA POWER", "Power off?", Power, Red);
    homeDetail("CAMERA", camera.deviceLabel(), Amber);
}

void RemoteUI::drawHome(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    const auto work = camera.work();
    const char* feedback = camera.feedback();

    if (!camera.ready()) {
        drawLink(state, camera);
    } else if (work != CameraWork::None) {
        const bool stopping = work == CameraWork::Stopping;
        const bool off = work == CameraWork::PowerOff;
        uint8_t icon = Video;
        if (stopping) icon = Storage;
        else if (off) icon = Power;
        else if (work == CameraWork::Photo) icon = Photo;
        else if (work == CameraWork::Switching) icon = SwitchMode;
        activityCard(off ? "CAMERA POWER" : "CAPTURE", workText(work), icon, off ? Red : accentInk_, true);
        if (mode && !off) homeDetail("MODE", mode->label, accentInk_);
        else homeDetail("CAMERA", camera.deviceLabel(), off ? Red : accentInk_);
    } else if (camera.continuousCapture()) {
        drawCapture(camera);
    } else if (state.countdown) {
        homePanel("SELF-TIMER", accentInk_);
        text(String(state.countdown), Center, MainValueY, White, 7, true, PanelWidth - 12);
        heading("Photo", MainTitleY, White);
        homeCameraDetail(camera);
    } else if (recentSave(camera, now_)) {
        drawSaved(camera.lastSave());
    } else if (camera.capturing()) {
        activityCard("CAPTURE", "Taking photo", Photo, accentInk_, true);
        homeCameraDetail(camera);
    } else if (now_ - linkAt_ < LinkedMs) {
        drawLink(state, camera);
    } else if (!mode || !camera.captureKnown()) {
        activityCard("CAMERA STATUS", !mode ? "Unknown mode" : "Syncing", Info, accentInk_);
        if (*feedback) homeDetail("STATUS", feedback, Amber);
        else homeDetail("CAMERA", camera.deviceLabel(), accentInk_);
    } else {
        const bool timer = camera.mode() == CameraMode::Photo && state.selfTimer;
        activityCard(timer ? "SELF-TIMER READY" : "READY", mode->label, mode->option == 40 ? Photo : Video, accentInk_);
        if (hasActiveNotice(state, now_)) homeDetail("STATUS", state.notice, Amber);
        else if (*feedback) homeDetail("STATUS", feedback, accentInk_);
        else if (timer) homeDetail("PHOTO DELAY", "3 seconds", accentInk_);
        else homeCameraDetail(camera);
    }
}

void RemoteUI::drawThemedMenuIcon(uint8_t icon, int x, int y) {
    if (icon >= IconCount) return;
    if (accentIconBackground_ != Surface) {
        constexpr int BackingSize = SmallIconSize + 4;
        canvas_.fillSmoothRoundRect(x - BackingSize / 2, y - BackingSize / 2,
                                    BackingSize, BackingSize, 4, accentIconBackground_);
    }
    blitIcon(canvas_, icon, x, y, SmallIconSize, accentColor_, accentIconBackground_);
}

void RemoteUI::row(int y, const char* label, const String& value, bool selected, uint8_t icon, bool disabled) {
    const bool highlighted = selected && !disabled;
    const uint16_t bg = highlighted ? accentColor_ : Surface;
    const uint16_t fg = highlighted ? selectedInk_ : (disabled ? Disabled : White);
    constexpr int Right = PanelX + PanelWidth - 5;
    const int centerY = y + RowHeight / 2;
    canvas_.fillSmoothRoundRect(PanelX, y, PanelWidth, RowHeight, 4, bg);
    if (selected) canvas_.drawRoundRect(PanelX, y, PanelWidth, RowHeight, 4, accentInk_);
    if (highlighted || disabled) blitIcon(canvas_, icon, 18, centerY, SmallIconSize, fg, bg);
    else drawThemedMenuIcon(icon, 18, centerY);

    const int x = icon == Blank ? 11 : 32;
    int valueFont = 2;
    int valueWidth = 0;
    if (value.length()) {
        canvas_.setTextSize(1);
        canvas_.setFont(pickFont(valueFont));
        valueWidth = canvas_.textWidth(value);
        if (x + canvas_.textWidth(label) + 5 + valueWidth > Right) {
            valueFont = 1;
            canvas_.setFont(pickFont(valueFont));
            valueWidth = std::min<int>(60, canvas_.textWidth(value));
        }
    }
    text(label, x, centerY, fg, 2, false, Right - x - (valueWidth ? valueWidth + 5 : 0));
    if (valueWidth) text(value, Right - valueWidth, centerY, fg, valueFont, false, valueWidth);
}

void RemoteUI::drawProfiles(const RemoteUIState& state) {
    text("BLE Mode", 6, MenuTitleY, White, 3);
    row(ListY, "UCD2", state.profile == RemoteProfile::Ucd2 ? "Now" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::Ucd2), Video);
    row(ListY + RowStep, "Mini HID", state.profile == RemoteProfile::MiniHid ? "Now" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::MiniHid), Bluetooth);

    const bool showNotice = hasActiveNotice(state, now_);
    status(showNotice ? state.notice : "Switching reboots", showNotice ? Amber : White);
}

void RemoteUI::drawColor(const RemoteUIState& state) {
    text("Color", 6, MenuTitleY, White, 3);
    canvas_.fillSmoothRoundRect(PanelX, ListY, PanelWidth, RowHeight, 4, accentColor_);
    canvas_.drawRoundRect(PanelX, ListY, PanelWidth, RowHeight, 4, accentInk_);
    heading(accentHex(accentColor_), ListY + RowHeight / 2, selectedInk_);

    const lgfx::rgb565_t color(accentColor_);
    row(ListY + RowStep, "Red", String(color.R8()), state.cursor == RedColorIndex, Blank);
    row(ListY + RowStep * 2, "Green", String(color.G8()), state.cursor == GreenColorIndex, Blank);
    row(ListY + RowStep * 3, "Blue", String(color.B8()), state.cursor == BlueColorIndex, Blank);
    row(ListY + RowStep * 4, "Reset", "", state.cursor == ResetColorIndex, Blank);
    if (hasActiveNotice(state, now_)) text(state.notice, Center, Height - 8, Amber, 1, true, PanelWidth);
}

void RemoteUI::drawMiniHid(const RemoteUIState& state) {
    const auto& hid = state.hid;
    const bool ready = hid.linked && hid.secure && state.miniReady;
    const bool showNotice = hasActiveNotice(state, now_);
    if (!ready || showNotice || state.miniPoweringOff || state.miniSwitching) miniHintsAt_ = now_;
    const char* detailLabel = "LINK STATUS";
    const char* detail = "";
    if (state.miniPoweringOff) {
        activityCard("MINI HID", "Powering off", Power, Amber);
        drawIconOutline(canvas_, now_, accentColor_);
        detailLabel = "CAMERA POWER";
        detail = "Sending request";
    } else if (hid.syncing) {
        activityCard("MINI HID", "Syncing", Link, accentInk_, true);
        detailLabel = "CAMERA";
        detail = "Reading status";
    } else if (hid.waking) {
        activityCard("MINI HID", "Waking", Wake, accentInk_);
        drawIconOutline(canvas_, now_, accentColor_);
        detailLabel = "ORBIT WAKE";
        detail = "Sending signal";
    } else if (state.miniStandby) {
        activityCard("MINI HID", "Standby", Power, accentInk_);
        detailLabel = "CAMERA WAKE";
        detail = "Hold A 2s";
    } else if (ready && state.miniRecording) {
        homePanel("RECORDING", Red);
        drawElapsed(state.miniSeconds);
        const auto* mode = cameraModeSpec(state.miniMode);
        heading(mode && mode->option == 41 ? mode->label : "Video", MainTitleY, White);
        detailLabel = "A 1x  STOP";
        detail = "A 2x Mark";
    } else if (ready && state.miniSwitching) {
        activityCard("MINI HID", "Switching", SwitchMode, accentInk_, true);
        detailLabel = "CAMERA MODE";
        detail = "Wait for camera";
    } else if (ready) {
        const auto* mode = cameraModeSpec(state.miniMode);
        if (mode) activityCard("MINI HID  READY", mode->label, mode->option == 40 ? Photo : Video, accentInk_);
        else activityCard("MINI HID", "Ready", Link, Teal);
        // Alternate the two pairs of shortcuts in the existing two-line panel.
        const bool holds = ((now_ - miniHintsAt_) / 4000u) % 2u;
        detailLabel = holds ? "A 2s  CAMERA OFF" : (mode ? "A 1x  SHUTTER" : "MODE NOT SYNCED");
        detail = holds ? "Hold B Settings" : "A 2x Mode";
    } else if (hid.linked && state.miniWaiting) {
        activityCard("MINI HID", "Reconnect", Bluetooth, Amber);
        detailLabel = "CAMERA MENU";
        detail = "Pair again";
    } else if (hid.linked) {
        activityCard("MINI HID", hid.secure ? "Handshake" : "Pairing", Link, accentInk_, true);
        detail = hid.secure ? "Waiting for keys" : "Securing link";
    } else if (hid.available) {
        activityCard("MINI HID", hid.advertising ? "Advertising" : "Offline", Bluetooth,
                     hid.advertising ? accentInk_ : Amber, hid.advertising);
        detailLabel = hid.orbitAvailable ? "HOLD A 2s TO WAKE" : "HOLD B SETTINGS";
        detail = hid.advertising ? "Pair on camera" : "B advertise";
    } else {
        activityCard("MINI HID", "BLE error", Bluetooth, Amber);
        detail = "BLE unavailable";
    }
    if (showNotice) {
        homeDetail("STATUS", state.notice, Amber);
    } else if (ready && !state.miniPoweringOff && !state.miniSwitching && state.miniStats.totalBytes) {
        const auto& stats = state.miniStats;
        const char* label = stats.location == 2 ? "INTERNAL AT LINK" :
                            stats.location == 3 ? "SD AT LINK" : "STORAGE AT LINK";
        homeDetail(label, String(stats.freeBytes / BytesPerGB, 1) + " GB free", accentInk_);
    } else {
        homeDetail(detailLabel, detail, accentInk_);
    }
}

void RemoteUI::drawList(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "";
    uint8_t count = 0;
    const bool offlinePower = state.page == RemotePage::Power && !camera.ready();
    switch (state.page) {
        case RemotePage::Modes: title = "Modes"; count = CameraModeCount; break;
        case RemotePage::Menu: title = "Menu"; count = MainMenuCount; break;
        case RemotePage::Settings: title = "Settings"; count = settingsCount(state.profile); break;
        case RemotePage::Image: title = "Image"; count = static_cast<uint8_t>(ImageOption::Count); break;
        case RemotePage::EditImage: title = imageControl(state.edit).label; count = imageControl(state.edit).count; break;
        case RemotePage::Camera: title = "Camera"; count = 3; break;
        case RemotePage::Power:
            title = "Power";
            count = (offlinePower ? 2 : 3) + (camera.hasSavedCamera() ? 1 : 0);
            break;
        default: break;
    }

    text(title, 6, MenuTitleY, White, 3, false, 95);
    constexpr uint8_t visibleRows = 5;
    if (count > visibleRows) {
        const String idx = String(state.cursor + 1) + '/' + count;
        canvas_.setFont(pickFont(1));
        canvas_.setTextSize(1);
        text(idx, 128 - canvas_.textWidth(idx), MenuTitleY, Muted, 1);
    }

    const uint8_t first = state.cursor < visibleRows ? 0 : state.cursor - (visibleRows - 1);
    for (uint8_t i = first; i < count && i - first < visibleRows; ++i) {
        const char* label = "";
        String value;
        uint8_t icon = Blank;
        bool disabled = false;
        switch (state.page) {
            case RemotePage::Modes:
                label = CameraModes[i].label;
                if (i == static_cast<uint8_t>(camera.mode())) value = "Now";
                break;
            case RemotePage::Menu: {
                static const char* labels[MainMenuCount] = {
                    "Modes", "Image", "Camera", "Power", "Settings", "Info"
                };
                static const uint8_t icons[MainMenuCount] = {
                    Modes, Settings, Photo, Power, Settings, Info
                };
                label = labels[i];
                icon = icons[i];
                if (i == ModesMenuIndex || i == ImageMenuIndex || i == CameraMenuIndex) disabled = !camera.ready();
                break;
            }
            case RemotePage::Settings: {
                static const char* labels[SettingsCount] = {"Screen", "Bright", "Color", "BLE Mode", "Timer"};
                static const uint8_t icons[SettingsCount] = {Wake, Sun, Grid, Bluetooth, Timer};
                label = labels[i];
                icon = icons[i];
                if (i == ScreenSettingIndex) value = display_power::Presets[state.screenIndex].label;
                else if (i == TimerSettingIndex) value = state.selfTimer ? "3s" : "Off";
                else if (i == BrightnessSettingIndex) value = brightnessLabel(state.brightnessIndex);
                else if (i == ProfileSettingIndex) value = state.profile == RemoteProfile::MiniHid ? "Mini" : "UCD2";
                break;
            }
            case RemotePage::Image:
                label = ImageControls[i].label;
                value = imageValue(camera, static_cast<ImageOption>(i));
                icon = i <= 1 ? ZoomIcon : i == 2 ? Grid : Settings;
                disabled = camera.mode() != CameraMode::Video || !ImageControls[i].count;
                break;
            case RemotePage::EditImage:
                label = imageControl(state.edit).choices[i].label;
                break;
            case RemotePage::Camera: {
                static const char* labels[] = {"Mute", "Grid", "Clock"};
                label = labels[i];
                icon = i == 0 ? Audio : i == 1 ? Grid : Timer;
                if (i == 0) value = toggleValue(camera.toggle(CameraToggle::Mute));
                else if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Grid));
                else value = state.clockReady ? "Sync" : "None";
                break;
            }
            case RemotePage::Power:
                if (offlinePower) {
                    if (i == 0) {
                        const bool saved = camera.hasSavedCamera();
                        label = saved ? "Wake" : "Link";
                        icon = saved ? Wake : Link;
                    } else if (i == 1) {
                        label = "Scan";
                        icon = Scan;
                    } else {
                        label = "Forget";
                        icon = Unlink;
                    }
                } else {
                    static const char* labels[] = {"Power off", "BT wake", "Reconnect", "Forget"};
                    static const uint8_t icons[] = {Power, Wake, Link, Unlink};
                    label = labels[i];
                    icon = icons[i];
                    if (i == 1) value = toggleValue(camera.toggle(CameraToggle::Wake));
                }
                break;
            default: break;
        }
        const int y = ListY + (i - first) * RowStep;
        const bool selected = i == state.cursor;
        row(y, label, value, selected, icon, disabled);
        if (state.page == RemotePage::Settings && i == ColorSettingIndex) {
            constexpr int SwatchWidth = 20;
            constexpr int SwatchHeight = 15;
            const int x = PanelX + PanelWidth - SwatchWidth - 6;
            const int top = y + (RowHeight - SwatchHeight) / 2;
            canvas_.fillSmoothRoundRect(x, top, SwatchWidth, SwatchHeight, 3, accentColor_);
            canvas_.drawRoundRect(x, top, SwatchWidth, SwatchHeight, 3, selected ? selectedInk_ : accentInk_);
        }
    }

    const bool showNotice = hasActiveNotice(state, now_);
    const char* feedback = camera.feedback();
    if (state.page == RemotePage::Settings) {
        if (state.profile == RemoteProfile::MiniHid)
            text("Hold B to return", Center, 204, Muted, 1, true, PanelWidth);
        if (state.cursor == ScreenSettingIndex) {
            feedback = state.screenIndex == display_power::Linked ? "On when connected" :
                       state.screenIndex == display_power::Always ? "No auto power off" : "Screen timeout";
        } else {
            feedback = "A select   B next";
        }
    }
    if (showNotice || *feedback) {
        text(showNotice ? state.notice : feedback, Center, Height - 8, showNotice ? Amber : accentInk_, 1, true, PanelWidth);
    }
}

void RemoteUI::drawInfo(const Insta360BLE& camera) {
    const auto& info = camera.info();
    const bool ready = camera.ready();
    text(info.name.length() ? info.name : String("Camera info"), 6, 60, White, 3, false, ready ? PanelWidth : 81);
    if (!ready) text("Offline", 89, 60, Amber, 1);

    canvas_.fillSmoothRoundRect(PanelX, 75, PanelWidth, 58, 4, Surface);
    if (info.totalBytes) drawThemedMenuIcon(Storage, 19, 104);
    else blitIcon(canvas_, Storage, 19, 104, SmallIconSize, Disabled, Surface);
    if (info.totalBytes) {
        const char* storage = info.cardLocation == 2 ? "INT" : (info.cardLocation == 3 ? "SD" : "MEM");
        text(String(info.freeBytes / BytesPerGB, 1) + " GB free", 32, 95, White, 2, false, 92);
        text(String(storage) + " / " + String(info.totalBytes / BytesPerGB, 1) + " GB", 32, 113, Muted, 1, false, 92);
    } else {
        text(info.cardState < 0 ? "Storage --" : "No card", 32, 104, Muted, 2);
    }

    auto field = [&](int y, const char* label, const String& value) {
        canvas_.fillSmoothRoundRect(PanelX, y, PanelWidth, 45, 4, Surface);
        text(label, 11, y + 14, Muted, 1);
        text(value.length() ? value : String("--"), 11, y + 30, White, 2, false, PanelWidth - 12);
    };
    field(139, "Firmware", info.firmware);
    field(190, "Serial", info.serial);
}
