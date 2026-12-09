#include "remote_ui.h"
#include "ui_fonts.h"

#include <algorithm>
#include <cmath>

namespace {
constexpr int Width = 135;
constexpr int Height = 240;
constexpr int Center = Width / 2;

// Sci-Fi Tactical HUD Palette (high contrast even at comfortable indoor brightness)
constexpr uint16_t Background  = 0x0042;  // #000810 deep space obsidian
constexpr uint16_t Surface     = 0x10C4;  // #101822 tactical dark panel
constexpr uint16_t SurfaceHi   = 0x1926;  // #182432 elevated HUD card
constexpr uint16_t SurfaceDim  = 0x0883;  // #081018 dimmed offline card
constexpr uint16_t Border      = 0x29A8;  // #283442 crisp tactical hairline
constexpr uint16_t Divider     = 0x1925;  // #18242A subtle separator
constexpr uint16_t White       = 0xFFFF;  // #FFFFFF primary crisp white
constexpr uint16_t Muted       = 0x9D36;  // #9AA6B4 cool tactical slate
constexpr uint16_t Disabled    = 0x4A8B;  // #48505A dimmed unavailable text
constexpr uint16_t Cyan        = 0x073F;  // #00E5FF electric HUD cyan
constexpr uint16_t CyanMid     = 0x04B6;  // #0096B4 mid spinner trail
constexpr uint16_t CyanSoft    = 0x024A;  // #004852 subtle cyan glow
constexpr uint16_t Teal        = 0x1FF6;  // #18FFB2 neon emerald-teal
constexpr uint16_t TealSoft    = 0x0B8A;  // #087050 soft teal halo
constexpr uint16_t Red         = 0xF9A8;  // #FF3442 tactical crimson
constexpr uint16_t RedDark     = 0x70A3;  // #701418 dark red bevel
constexpr uint16_t RedGlow     = 0x4862;  // #480C10 soft red pulse halo
constexpr uint16_t Amber       = 0xFD84;  // #FFB020 tactical amber alert

constexpr uint32_t SaveMs = 1500;
constexpr uint32_t LinkedMs = 750;
constexpr uint32_t PulseMs = 1100;
constexpr uint32_t NoticeMs = 2200;
constexpr float Radians = 0.01745329252f;

enum Icon : uint8_t {
    Blank, Offline, Bluetooth, Wake, Power, Scan, Link, Photo, Video,
    Timer, Settings, Info, Grid, ZoomIcon, Audio, Storage, Stick, Sun, Unlink, Modes
};

#include "ui_icon_bitmaps.inc"

struct IconBitmap {
    const uint8_t* small;
    const uint8_t* medium;
    const uint8_t* large;
};

constexpr int SmallIconSize = 14;
constexpr int MediumIconSize = 32;
constexpr int LargeIconSize = 68;
constexpr IconBitmap GeneratedIcons[] = {
    {Offline14, Offline32, nullptr},
    {Bluetooth14, Bluetooth32, nullptr},
    {Wake14, Wake32, nullptr},
    {Power14, Power32, nullptr},
    {Scan14, Scan32, nullptr},
    {Link14, Link32, nullptr},
    {Photo14, Photo32, Photo68},
    {Video14, Video32, Video68},
};
static_assert(sizeof(GeneratedIcons) / sizeof(*GeneratedIcons) == Video - Offline + 1,
              "Keep the bitmap table in Icon order");

uint16_t tintPixel(uint16_t color, uint16_t background, int level) {
    const auto mix = [=](int shift, int mask) {
        const int fg = (color >> shift) & mask;
        const int bg = (background >> shift) & mask;
        return ((fg * level + bg * (15 - level) + 7) / 15) << shift;
    };
    return mix(11, 31) | mix(5, 63) | mix(0, 31);
}

void drawGeneratedIcon(M5Canvas& canvas, uint8_t icon, int x, int y, int size,
                       uint16_t color, uint16_t background) {
    const auto& bitmap = GeneratedIcons[icon - Offline];
    int sourceSize = MediumIconSize;
    const uint8_t* pixels = bitmap.medium;
    if (size <= 16) {
        sourceSize = SmallIconSize;
        pixels = bitmap.small;
    } else if (bitmap.large && size > MediumIconSize) {
        sourceSize = LargeIconSize;
        pixels = bitmap.large;
    }

    lgfx::rgb565_t palette[16];
    for (int level = 0; level < 16; ++level) palette[level] = tintPixel(color, background, level);
    if (size == sourceSize) {
        canvas.pushImage(x, y, size, size, pixels, lgfx::palette_4bit, palette);
        return;
    }
    const float scale = static_cast<float>(size) / sourceSize;
    canvas.pushImageRotateZoomWithAA(x + size * 0.5f, y + size * 0.5f,
                                     sourceSize * 0.5f, sourceSize * 0.5f, 0.0f,
                                     scale, scale, sourceSize, sourceSize, pixels,
                                     lgfx::palette_4bit, palette);
}

uint16_t batteryColor(int level, bool active) {
    if (!active || level < 0) return Disabled;
    if (level <= 15) return Red;
    if (level <= 30) return Amber;
    return Teal;
}

void drawHudBrackets(M5Canvas& canvas, int x, int y, int w, int h, int len, uint16_t color) {
    // Crisp L-shaped sci-fi corner brackets
    canvas.drawFastHLine(x, y, len, color);
    canvas.drawFastVLine(x, y, len, color);
    canvas.drawFastHLine(x + w - len, y, len, color);
    canvas.drawFastVLine(x + w - 1, y, len, color);
    canvas.drawFastHLine(x, y + h - 1, len, color);
    canvas.drawFastVLine(x, y + h - len, len, color);
    canvas.drawFastHLine(x + w - len, y + h - 1, len, color);
    canvas.drawFastVLine(x + w - 1, y + h - len, len, color);
}

void drawTechRule(M5Canvas& canvas, int y, uint16_t accent = CyanSoft) {
    canvas.drawFastHLine(6, y, 123, Divider);
    canvas.drawFastHLine(6, y, 14, accent);
    canvas.drawFastHLine(115, y, 14, accent);
}

void drawIcon(M5Canvas& canvas, uint8_t icon, int x, int y, int size, uint16_t color, uint16_t cutout = Surface) {
    if (icon >= Offline && icon <= Video) {
        drawGeneratedIcon(canvas, icon, x, y, size, color, cutout);
        return;
    }

    const float s = size / 16.0f;
    auto fx = [=](float n) { return x + n * s; };
    auto fy = [=](float n) { return y + n * s; };
    const float stroke = std::max(1.25f, size * 0.095f);
    auto wline = [&](float x0, float y0, float x1, float y1, float w = 0.0f) {
        canvas.drawWideLine(fx(x0), fy(y0), fx(x1), fy(y1), w > 0.0f ? w : stroke, color);
    };

    switch (icon) {
        case Modes: {
            const int b = std::max(3, int(std::round(5.4f * s)));
            canvas.fillSmoothRoundRect(int(std::round(fx(1.8f))), int(std::round(fy(1.8f))), b, b, 1, color);
            canvas.fillSmoothRoundRect(int(std::round(fx(8.8f))), int(std::round(fy(1.8f))), b, b, 1, color);
            canvas.fillSmoothRoundRect(int(std::round(fx(1.8f))), int(std::round(fy(8.8f))), b, b, 1, color);
            canvas.fillSmoothRoundRect(int(std::round(fx(8.8f))), int(std::round(fy(8.8f))), b, b, 1, color);
            break;
        }
        case Timer: {
            const int cx = int(std::round(fx(8.0f)));
            const int cy = int(std::round(fy(9.2f)));
            const int rOut = std::max(3, int(std::round(5.6f * s)));
            const int rIn = std::max(1, rOut - std::max(1, int(std::round(stroke * 1.05f))));
            canvas.fillArc(cx, cy, rOut, rIn, 0, 360, color);
            wline(5.8f, 1.8f, 10.2f, 1.8f, stroke * 1.1f);
            wline(8.0f, 9.2f, 8.0f, 5.5f, stroke * 0.95f);
            wline(8.0f, 9.2f, 10.8f, 10.4f, stroke * 0.95f);
            break;
        }
        case Settings: {
            const float knobs[3] = {5.5f, 10.5f, 6.8f};
            for (int i = 0; i < 3; ++i) {
                const float ly = 3.5f + i * 4.5f;
                wline(1.5f, ly, 14.5f, ly, stroke * 0.85f);
                canvas.fillSmoothCircle(int(std::round(fx(knobs[i]))), int(std::round(fy(ly))),
                                        std::max(2, int(std::round(1.8f * s))), color);
            }
            break;
        }
        case Info: {
            const int cx = int(std::round(fx(8.0f)));
            const int cy = int(std::round(fy(8.0f)));
            const int rOut = std::max(4, int(std::round(6.5f * s)));
            const int rIn = std::max(2, rOut - std::max(1, int(std::round(stroke * 1.05f))));
            canvas.fillArc(cx, cy, rOut, rIn, 0, 360, color);
            canvas.fillSmoothCircle(cx, int(std::round(fy(5.0f))), std::max(1, int(std::round(1.0f * s))), color);
            wline(8.0f, 7.6f, 8.0f, 11.6f, stroke * 1.1f);
            break;
        }
        case Grid: {
            wline(2.0f, 2.0f, 5.8f, 2.0f); wline(2.0f, 2.0f, 2.0f, 5.8f);
            wline(14.0f, 2.0f, 10.2f, 2.0f); wline(14.0f, 2.0f, 14.0f, 5.8f);
            wline(2.0f, 14.0f, 5.8f, 14.0f); wline(2.0f, 14.0f, 2.0f, 10.2f);
            wline(14.0f, 14.0f, 10.2f, 14.0f); wline(14.0f, 14.0f, 14.0f, 10.2f);
            canvas.fillSmoothCircle(int(std::round(fx(8.0f))), int(std::round(fy(8.0f))),
                                    std::max(1, int(std::round(1.1f * s))), color);
            break;
        }
        case ZoomIcon: {
            const int cx = int(std::round(fx(6.8f)));
            const int cy = int(std::round(fy(6.8f)));
            const int rOut = std::max(3, int(std::round(5.0f * s)));
            const int rIn = std::max(1, rOut - std::max(1, int(std::round(stroke * 1.1f))));
            canvas.fillArc(cx, cy, rOut, rIn, 0, 360, color);
            wline(10.3f, 10.3f, 14.5f, 14.5f, stroke * 1.25f);
            break;
        }
        case Audio: {
            canvas.fillSmoothRoundRect(int(std::round(fx(1.5f))), int(std::round(fy(5.8f))),
                                       int(std::round(3.5f * s)), int(std::round(4.4f * s)), 1, color);
            canvas.fillTriangle(int(std::round(fx(4.0f))), int(std::round(fy(6.0f))),
                                int(std::round(fx(8.8f))), int(std::round(fy(2.6f))),
                                int(std::round(fx(8.8f))), int(std::round(fy(13.4f))), color);
            canvas.fillTriangle(int(std::round(fx(4.0f))), int(std::round(fy(10.0f))),
                                int(std::round(fx(8.8f))), int(std::round(fy(13.4f))),
                                int(std::round(fx(4.0f))), int(std::round(fy(6.0f))), color);
            const int cx = int(std::round(fx(8.8f)));
            const int cy = int(std::round(fy(8.0f)));
            canvas.fillArc(cx, cy, std::max(2, int(std::round(3.6f * s))),
                           std::max(1, int(std::round(2.5f * s))), -48, 48, color);
            canvas.fillArc(cx, cy, std::max(3, int(std::round(6.0f * s))),
                           std::max(2, int(std::round(4.9f * s))), -52, 52, color);
            break;
        }
        case Storage: {
            canvas.fillSmoothRoundRect(int(std::round(fx(3.0f))), int(std::round(fy(2.0f))),
                                       int(std::round(10.0f * s)), int(std::round(12.2f * s)),
                                       std::max(1, int(std::round(1.6f * s))), color);
            canvas.fillTriangle(int(std::round(fx(2.5f))), int(std::round(fy(1.5f))),
                                int(std::round(fx(6.4f))), int(std::round(fy(1.5f))),
                                int(std::round(fx(2.5f))), int(std::round(fy(5.4f))), cutout);
            for (int p = 0; p < 3; ++p) {
                const float px = 7.0f + p * 2.1f;
                canvas.drawWideLine(fx(px), fy(3.8f), fx(px), fy(6.6f), std::max(1.0f, stroke * 0.7f), cutout);
            }
            break;
        }
        case Stick: {
            const int r = std::max(2, int(std::round(2.0f * s)));
            canvas.fillSmoothRoundRect(int(std::round(fx(4.0f))), int(std::round(fy(1.2f))),
                                       int(std::round(8.0f * s)), int(std::round(13.6f * s)), r, color);
            canvas.fillSmoothRoundRect(int(std::round(fx(5.4f))), int(std::round(fy(2.8f))),
                                       int(std::round(5.2f * s)), int(std::round(6.2f * s)), 1, cutout);
            canvas.fillSmoothRoundRect(int(std::round(fx(5.8f))), int(std::round(fy(10.6f))),
                                       int(std::round(4.4f * s)), int(std::round(2.0f * s)), 1, cutout);
            break;
        }
        case Sun: {
            const int cx = int(std::round(fx(8.0f)));
            const int cy = int(std::round(fy(8.0f)));
            canvas.fillSmoothCircle(cx, cy, std::max(2, int(std::round(3.0f * s))), color);
            for (int deg = 0; deg < 360; deg += 45) {
                const float rad = deg * Radians;
                wline(8.0f + std::cos(rad) * 4.8f, 8.0f + std::sin(rad) * 4.8f,
                      8.0f + std::cos(rad) * 6.8f, 8.0f + std::sin(rad) * 6.8f, stroke * 0.9f);
            }
            break;
        }
        case Unlink: {
            const float bw = std::max(1.3f, stroke);
            wline(3.0f, 3.0f, 13.0f, 13.0f, bw);
            wline(13.0f, 3.0f, 3.0f, 13.0f, bw);
            break;
        }
        default: break;
    }
}

void drawSegments(M5Canvas& canvas, int y, int lit, uint16_t color, uint16_t mid, uint16_t soft, bool orbit, int radius = 29) {
    constexpr int Count = 12;
    for (int i = 0; i < Count; ++i) {
        uint16_t segColor = Divider;
        if (orbit) {
            const int behind = (lit + Count - i) % Count;
            if (behind == 0) segColor = color;
            else if (behind == 1) segColor = mid;
            else if (behind == 2 || behind == 3) segColor = soft;
        } else if (i < lit) {
            segColor = color;
        }
        canvas.fillArc(Center, y, radius, radius - 4, -90 + i * 30, -68 + i * 30, segColor);
    }
}

void drawCheckMark(M5Canvas& canvas, int y, float progress, uint16_t color) {
    const float first = std::min(1.0f, progress * 2.5f);
    const float second = std::max(0.0f, (progress - 0.4f) / 0.6f);
    canvas.drawWideLine(Center - 12.0f, y + 0.5f, Center - 12.0f + 8.5f * first, y + 0.5f + 8.5f * first, 2.8f, color);
    if (second > 0.0f) {
        canvas.drawWideLine(Center - 3.5f, y + 9.0f, Center - 3.5f + 17.0f * second, y + 9.0f - 18.5f * second, 2.8f, color);
    }
}

void drawMiniBattery(M5Canvas& canvas, int x, int y, int level, bool active) {
    const uint16_t frame = active ? Muted : Disabled;
    canvas.fillSmoothRoundRect(x, y, 13, 7, 2, frame);
    canvas.fillRect(x + 1, y + 1, 11, 5, Background);
    canvas.fillRect(x + 13, y + 2, 2, 3, frame);
    if (active && level > 0) {
        const int fillW = std::max(2, std::min(level, 100) * 9 / 100);
        canvas.fillRect(x + 2, y + 2, fillW, 3, batteryColor(level, true));
    }
}

bool recentSave(const Insta360BLE& camera, uint32_t now) {
    return camera.lastSave().media != CameraMedia::None && now - camera.lastSave().at < SaveMs;
}

bool hasActiveNotice(const RemoteUIState& state, uint32_t now) {
    return *state.notice && now - state.noticeAt < NoticeMs;
}

const char* brightnessLabel(uint8_t index) {
    static const char* Labels[] = {"Low", "Med", "High", "Max"};
    return index < LCD_BRIGHTNESS_COUNT ? Labels[index] : "Med";
}

// Compact uppercase tactical headings that NEVER require ugly font shrinking
const char* shortModeHeading(CameraMode mode) {
    switch (mode) {
        case CameraMode::Video: return "VIDEO";
        case CameraMode::Photo: return "PHOTO";
        case CameraMode::PureVideo: return "PUREVID";
        case CameraMode::FreeFrame: return "FREEFRM";
        case CameraMode::Timelapse: return "TIMELPS";
        case CameraMode::TimeShift: return "TSHIFT";
        case CameraMode::Loop: return "LOOP";
        case CameraMode::SlowMotion: return "SLOW MO";
        case CameraMode::Interval: return "INTERVL";
        case CameraMode::Starlapse: return "STARLPS";
        default: return "UNKNOWN";
    }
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
        case CameraWork::Switching: return "SWITCH";
        case CameraWork::Starting: return "START";
        case CameraWork::Stopping: return "SAVING";
        case CameraWork::Photo: return "SHOOT";
        case CameraWork::PowerOff: return "SHUTDN";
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

void RemoteUI::text(const String& value, int x, int y, uint16_t color, int font, bool centered) {
    const lgfx::IFont* chosen = pickFont(font);
    canvas_.setFont(chosen);
    canvas_.setTextSize(1);
    if (centered && canvas_.textWidth(value) > Width - 10 && font > 1 && font != 7) {
        canvas_.setFont(pickFont(font == 3 ? 2 : 1));
    }
    canvas_.setTextDatum(centered ? middle_center : middle_left);
    canvas_.setTextColor(color);
    canvas_.drawString(value, x, y);
}

void RemoteUI::heading(const String& value, int y, uint16_t color) {
    text(value, Center, y, color, 3, true);
}

void RemoteUI::drawTopBar(const RemoteUIState& state, const Insta360BLE& camera) {
    const bool mini = state.profile == RemoteProfile::MiniHid;
    const bool linked = mini ? state.hid.linked : camera.ready();
    const bool busyLink = mini ? state.hid.waking : !camera.ready() && camera.link() != CameraLink::Offline;

    // Left pill: StickS3 battery (STK + %)
    canvas_.fillSmoothRoundRect(4, 4, 58, 22, 4, Surface);
    text("STK", 8, 11, Cyan, 1);
    drawMiniBattery(canvas_, 8, 17, state.stickBattery, true);
    const String stkPct = state.stickBattery < 0 ? "--" : String(state.stickBattery) + '%';
    canvas_.setFont(pickFont(1));
    canvas_.setTextSize(1);
    text(stkPct, 59 - canvas_.textWidth(stkPct), 15,
         state.stickBattery >= 0 && state.stickBattery <= 15 ? Red : White, 1);

    // Center telemetry link indicator
    uint16_t linkColor = Disabled;
    if (linked) linkColor = Cyan;
    else if (busyLink) linkColor = ((now_ / 250) % 2) ? Cyan : CyanSoft;
    drawIcon(canvas_, linked || busyLink ? Bluetooth : Offline, Center - 5, 10, 10, linkColor, Background);

    // Right pill: Ace Pro 3 battery (CAM + %) or Mini HID status
    canvas_.fillSmoothRoundRect(73, 4, 58, 22, 4, Surface);
    if (mini) {
        text("BLE", 77, 15, Cyan, 1);
        const char* st = state.hid.linked ? "UP" : (state.hid.waking ? "TX" : (state.hid.advertising ? "ADV" : "IDL"));
        canvas_.setFont(pickFont(1));
        text(st, 128 - canvas_.textWidth(st), 15, state.hid.linked ? Teal : Muted, 1);
    } else {
        const int camBat = camera.ready() ? camera.info().battery : -1;
        text("CAM", 77, 11, linked ? Teal : Muted, 1);
        drawMiniBattery(canvas_, 77, 17, camBat, linked);
        const String camPct = camBat < 0 ? "--" : String(camBat) + '%';
        canvas_.setFont(pickFont(1));
        canvas_.setTextSize(1);
        text(camPct, 128 - canvas_.textWidth(camPct), 15,
             camBat >= 0 && camBat <= 15 ? Red : (linked ? White : Disabled), 1);
    }

    drawTechRule(canvas_, 30, linked ? Cyan : CyanSoft);
}

void RemoteUI::dock(const char* a, const char* b, const char* note, bool aDanger, uint8_t aIcon, uint8_t bIcon) {
    drawTechRule(canvas_, 191, aDanger ? RedDark : CyanSoft);
    const bool hasA = *a != '\0';
    const bool hasB = *b != '\0';
    const bool hasNote = *note != '\0';
    const int pillY = hasNote ? 196 : 204;
    const int pillH = 23;

    auto drawPill = [&](int x, int w, char key, const char* label, bool primary, bool danger, uint8_t icon) {
        const uint16_t fill = danger ? Red : (primary ? Cyan : SurfaceHi);
        const uint16_t border = danger ? Red : (primary ? Cyan : Border);
        const uint16_t txt = (primary || danger) ? Background : White;
        const uint16_t badgeBg = (primary || danger) ? Background : CyanSoft;
        const uint16_t badgeFg = danger ? Red : (primary ? Cyan : White);

        canvas_.fillSmoothRoundRect(x, pillY, w, pillH, 5, border);
        if (!primary && !danger) canvas_.fillSmoothRoundRect(x + 1, pillY + 1, w - 2, pillH - 2, 4, fill);

        canvas_.fillSmoothRoundRect(x + 3, pillY + 4, 14, 15, 3, badgeBg);
        text(String(key), x + 10, pillY + 12, badgeFg, 1, true);
        text(label, x + 20, pillY + 12, txt, 1);
        constexpr int IconSize = 10;
        const int iconX = x + w - IconSize - 4;
        if (icon && x + 20 + canvas_.textWidth(label) + 1 <= iconX) {
            drawIcon(canvas_, icon, iconX, pillY + 7, IconSize, txt, fill);
        }
    };

    if (hasA && hasB) {
        drawPill(4, 62, 'A', a, true, aDanger, aIcon);
        drawPill(69, 62, 'B', b, false, false, bIcon);
    } else if (hasA || hasB) {
        const char* label = hasA ? a : b;
        canvas_.setFont(pickFont(1));
        canvas_.setTextSize(1);
        const auto icon = hasA ? aIcon : bIcon;
        const int w = std::min(125, std::max(78, 28 + canvas_.textWidth(label) + (icon ? 10 : 0)));
        drawPill(Center - w / 2, w, hasA ? 'A' : 'B', label, hasA, aDanger, icon);
    }

    if (hasNote) text(note, Center, 230, Muted, 1, true);
}

bool RemoteUI::animated(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) const {
    if (state.page != RemotePage::Home) return false;
    if (state.profile == RemoteProfile::MiniHid) return state.hid.advertising || state.hid.waking;
    return (camera.link() != CameraLink::Offline && !camera.ready()) ||
           camera.work() != CameraWork::None || camera.capturing() || recentSave(camera, now) ||
           (shownLink_ == CameraLink::Ready && now - linkAt_ < LinkedMs);
}

void RemoteUI::draw(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) {
    now_ = now;
    syncLink(camera.link(), now);
    canvas_.fillSprite(Background);
    drawTopBar(state, camera);

    if (state.page == RemotePage::Profiles) drawProfiles(state);
    else if (state.page == RemotePage::ConfirmOff) drawConfirmOff();
    else if (state.page == RemotePage::Home && state.profile == RemoteProfile::MiniHid) drawMiniHid(state);
    else if (state.page == RemotePage::Home) drawHome(state, camera);
    else if (state.page == RemotePage::Info) drawInfo(state, camera);
    else drawList(state, camera);
    canvas_.pushSprite(0, 0);
}

void RemoteUI::drawLink(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "OFFLINE";
    const char* detail = camera.hasSavedCamera() ? camera.deviceLabel() : "NO CAMERA";
    const auto link = camera.link();
    const bool ready = link == CameraLink::Ready;
    Icon icon = Offline;
    switch (link) {
        case CameraLink::Offline:
            if (*camera.feedback()) detail = camera.feedback();
            break;
        case CameraLink::Waking: title = "WAKING"; detail = "ORBIT BLE TX"; icon = Wake; break;
        case CameraLink::Scanning:
            title = "SCANNING";
            detail = camera.scanningAfterWake() ? "AFTER ORBIT" : "FINDING CAM";
            icon = Scan;
            break;
        case CameraLink::Connecting: title = "LINKING"; detail = "BLE CONNECT"; icon = Bluetooth; break;
        case CameraLink::Syncing: title = "SYNCING"; detail = "READ STATE"; icon = Link; break;
        case CameraLink::Ready: title = "LINKED"; detail = "ACE PRO 3"; icon = Link; break;
    }

    constexpr int HeroY = 86;
    drawHudBrackets(canvas_, Center - 46, HeroY - 40, 92, 80, 10, ready ? TealSoft : CyanSoft);
    if (ready) {
        const auto elapsed = now_ - linkAt_;
        drawSegments(canvas_, HeroY, std::min<uint32_t>(12, 1 + elapsed / 25), Teal, Teal, TealSoft, false, 29);
    } else if (link == CameraLink::Offline) {
        canvas_.fillArc(Center, HeroY, 29, 25, 0, 360, SurfaceHi);
        canvas_.fillArc(Center, HeroY, 29, 27, -120, -60, Cyan);
        canvas_.fillArc(Center, HeroY, 29, 27, 60, 120, Cyan);
    } else {
        drawSegments(canvas_, HeroY, ((now_ - linkAt_) / 65) % 12, Cyan, CyanMid, CyanSoft, true, 29);
    }
    const uint16_t iconColor = ready ? Teal : (icon == Offline ? Amber : Cyan);
    drawIcon(canvas_, icon, Center - MediumIconSize / 2, HeroY - MediumIconSize / 2,
             MediumIconSize, iconColor, Background);

    heading(title, 146, ready ? Teal : White);
    const bool showNotice = hasActiveNotice(state, now_);
    const char* sub = showNotice ? state.notice : detail;
    const uint16_t subCol = showNotice ? Amber : (link == CameraLink::Offline ? Amber : Cyan);
    canvas_.fillSmoothRoundRect(16, 162, 103, 20, 4, Surface);
    text(sub, Center, 172, subCol, 1, true);

    const bool canAct = !camera.linkBusy() && (link == CameraLink::Offline || link == CameraLink::Scanning);
    if (canAct) {
        const bool saved = camera.hasSavedCamera();
        dock(saved ? "WAKE" : "LINK", "SCAN", "Hold B: Menu", false, saved ? Wake : Link, Scan);
    } else {
        dock("", "", ready ? "" : "Please wait");
    }
}

void RemoteUI::drawCapture(const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    const bool photo = mode && mode->option == 40;

    drawHudBrackets(canvas_, 6, 36, 123, 148, 12, RedDark);

    const uint32_t phase = now_ % PulseMs;
    const uint32_t pulse = std::min(phase, PulseMs - phase);
    const int dotX = photo ? 34 : 46;
    canvas_.fillSmoothCircle(dotX, 55, 5 + pulse / 180, RedGlow);
    canvas_.fillSmoothCircle(dotX, 55, 3, Red);
    text(photo ? "CAPTURE" : "REC", dotX + 10, 55, Red, 2);

    text(shortModeHeading(camera.mode()), Center, 76, Muted, 1, true);

    const unsigned long seconds = camera.captureSeconds();
    char elapsed[20];
    if (seconds >= 3600) {
        snprintf(elapsed, sizeof(elapsed), "%lu:%02lu:%02lu", seconds / 3600, (seconds / 60) % 60, seconds % 60);
    } else {
        snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu", seconds / 60, seconds % 60);
    }
    text(elapsed, Center, 114, White, 7, true);

    // Animated sci-fi telemetry waveform bars
    const int head = (now_ / 100) % 11;
    for (int i = 0; i < 11; ++i) {
        const int dist = (i + 11 - head) % 11;
        const int h = dist == 0 ? 12 : (dist == 1 ? 8 : (dist == 2 ? 5 : 3));
        const uint16_t barColor = dist == 0 ? Red : (dist <= 2 ? RedDark : Divider);
        canvas_.fillSmoothRoundRect(15 + i * 10, 162 - h / 2, 6, h, 2, barColor);
    }

    dock(mode && mode->stop ? "STOP REC" : "", "", mode && mode->stop ? "" : "Check cam", true);
}

void RemoteUI::drawSaved(const CameraSave& saved) {
    const uint32_t elapsed = now_ - saved.at;
    constexpr int Y = 92;
    drawHudBrackets(canvas_, Center - 46, Y - 42, 92, 84, 10, TealSoft);
    drawSegments(canvas_, Y, std::min<uint32_t>(12, 1 + elapsed / 30), Teal, Teal, TealSoft, false, 29);
    drawCheckMark(canvas_, Y, std::min(1.0f, elapsed / 380.0f), Teal);
    heading("SAVED", 150, Teal);
    canvas_.fillSmoothRoundRect(30, 166, 75, 20, 4, Surface);
    text(saved.media == CameraMedia::Photo ? "PHOTO" : "VIDEO", Center, 176, White, 1, true);
}

void RemoteUI::drawConfirmOff() {
    constexpr int Y = 86;
    drawHudBrackets(canvas_, Center - 46, Y - 40, 92, 80, 12, RedDark);
    canvas_.fillArc(Center, Y, 30, 27, 0, 360, RedGlow);
    canvas_.fillArc(Center, Y, 26, 23, 0, 360, Red);
    drawIcon(canvas_, Power, Center - 13, Y - 13, 26, Red, Background);
    heading("POWER OFF", 146, Red);
    canvas_.fillSmoothRoundRect(16, 162, 103, 20, 4, Surface);
    text("Shut down cam?", Center, 172, Muted, 1, true);
    dock("OFF", "BACK", "A: Confirm  B: Cancel", true);
}

void RemoteUI::drawHome(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto* mode = cameraModeSpec(camera.mode());
    const auto work = camera.work();
    const char* feedback = camera.feedback();

    if (!camera.ready()) {
        drawLink(state, camera);
    } else if (work != CameraWork::None) {
        constexpr int Y = 86;
        const bool stopping = work == CameraWork::Stopping;
        const bool off = work == CameraWork::PowerOff;
        drawHudBrackets(canvas_, Center - 46, Y - 40, 92, 80, 10, off ? RedDark : (stopping ? TealSoft : CyanSoft));
        drawSegments(canvas_, Y, (now_ / 60) % 12,
                     off ? Red : (stopping ? Teal : Cyan),
                     off ? RedDark : (stopping ? Teal : CyanMid),
                     off ? RedGlow : (stopping ? TealSoft : CyanSoft), true, 29);
        const uint8_t icon = stopping ? Storage : (off ? Power : (work == CameraWork::Photo ? Photo : Video));
        drawIcon(canvas_, icon, Center - 13, Y - 13, 26, White, Background);
        heading(workText(work), 146, White);
        if (mode) {
            canvas_.fillSmoothRoundRect(24, 162, 87, 20, 4, Surface);
            text(shortModeHeading(camera.mode()), Center, 172, Muted, 1, true);
        }
        dock("", "", "Please wait");
    } else if (camera.continuousCapture()) {
        drawCapture(camera);
    } else if (state.countdown) {
        drawHudBrackets(canvas_, Center - 46, 48, 92, 118, 12, CyanSoft);
        text("SELF-TIMER", Center, 64, Cyan, 1, true);
        text(String(state.countdown), Center, 112, White, 7, true);
        text("3s PHOTO", Center, 150, Muted, 1, true);
        dock("CANCEL", "", "", true);
    } else if (recentSave(camera, now_)) {
        drawSaved(camera.lastSave());
    } else if (camera.capturing()) {
        drawHudBrackets(canvas_, Center - 46, 46, 92, 80, 10, CyanSoft);
        drawSegments(canvas_, 86, (now_ / 60) % 12, Cyan, CyanMid, CyanSoft, true, 29);
        drawIcon(canvas_, Photo, Center - 13, 73, 26, White, Background);
        heading("SHOOT", 146, White);
        dock("", "", "Please wait");
    } else if (now_ - linkAt_ < LinkedMs) {
        drawLink(state, camera);
    } else if (!mode || !camera.captureKnown()) {
        drawHudBrackets(canvas_, Center - 46, 46, 92, 80, 10, CyanSoft);
        drawIcon(canvas_, Info, Center - 14, 72, 28, Cyan, Background);
        heading(!mode ? "MODE?" : "SYNCING", 146, White);
        if (*feedback) text(feedback, Center, 172, Amber, 1, true);
        dock("", "", "Hold B: Menu");
    } else {
        const bool isPhoto = camera.mode() == CameraMode::Photo;
        const bool photoFamily = mode->option == 40;
        drawHudBrackets(canvas_, Center - 46, 42, 92, 84, 10, CyanSoft);
        drawIcon(canvas_, photoFamily ? Photo : Video, Center - LargeIconSize / 2, 84 - LargeIconSize / 2,
                 LargeIconSize, Cyan, Background);

        heading(shortModeHeading(camera.mode()), 146, White);

        const bool showNotice = hasActiveNotice(state, now_);
        const char* pillText = showNotice ? state.notice : (*feedback ? feedback : (isPhoto && state.selfTimer ? "TIMER 3S" : "READY"));
        const uint16_t pillCol = showNotice ? Amber : (*feedback ? Muted : Teal);
        canvas_.fillSmoothRoundRect(16, 162, 103, 20, 4, Surface);
        text(pillText, Center, 172, pillCol, 1, true);

        const char* aLabel = isPhoto ? (state.selfTimer ? "TIMER" : "SHOOT") : "REC";
        const char* bLabel = isPhoto ? "VIDEO" : "PHOTO";
        dock(aLabel, bLabel, "Hold A:Off  B:Menu", false,
             isPhoto ? (state.selfTimer ? Blank : Photo) : Video, isPhoto ? Video : Photo);
    }
}

void RemoteUI::row(int y, const char* label, const String& value, bool selected, uint8_t icon, bool disabled) {
    const uint16_t bg = selected ? Cyan : (disabled ? SurfaceDim : Surface);
    const uint16_t fg = selected ? Background : (disabled ? Disabled : White);
    const uint16_t ic = selected ? Background : (disabled ? Disabled : Cyan);
    const uint16_t vc = selected ? Background : (disabled ? Disabled : Muted);

    canvas_.fillSmoothRoundRect(6, y, 123, 24, 5, bg);
    if (!selected && !disabled) {
        canvas_.fillSmoothRoundRect(6, y + 4, 2, 16, 1, CyanSoft);
    }
    if (icon) drawIcon(canvas_, icon, 12, y + 5, 14, ic, bg);

    const int x = icon ? 31 : 13;
    canvas_.setTextSize(1);
    canvas_.setFont(pickFont(1));
    const int valW = value.length() ? canvas_.textWidth(value) : 0;
    const int right = 124 - valW;

    canvas_.setFont(pickFont(2));
    const int labelFont = (x + canvas_.textWidth(label) < right - 4) ? 2 : 1;
    text(label, x, y + 12, fg, labelFont);
    if (valW > 0) text(value, right, y + 12, vc, 1);
}

void RemoteUI::drawProfiles(const RemoteUIState& state) {
    text("BLE PROFILE", 8, 43, Cyan, 2);
    row(62, "UCD2", state.profile == RemoteProfile::Ucd2 ? "NOW" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::Ucd2), Video);
    row(94, "Mini HID", state.profile == RemoteProfile::MiniHid ? "NOW" : "",
        state.cursor == static_cast<uint8_t>(RemoteProfile::MiniHid), Bluetooth);

    const bool showNotice = hasActiveNotice(state, now_);
    canvas_.fillSmoothRoundRect(12, 142, 111, 22, 4, Surface);
    text(showNotice ? state.notice : "Select to reboot", Center, 153, showNotice ? Amber : Muted, 1, true);
    dock("APPLY", "NEXT", "Hold B: Back");
}

void RemoteUI::drawMiniHid(const RemoteUIState& state) {
    const auto& hid = state.hid;
    const bool hidReady = hid.secure && hid.subscribed;
    const bool canWake = hid.available && !hid.waking && (hidReady || hid.orbitAvailable);
    const char* detail = "";
    text("MINI HID", 8, 42, Cyan, 2);
    if (hid.waking) {
        drawHudBrackets(canvas_, Center - 46, 54, 92, 76, 10, CyanSoft);
        drawSegments(canvas_, 92, (now_ / 65) % 12, Cyan, CyanMid, CyanSoft, true, 28);
        drawIcon(canvas_, Wake, Center - 14, 78, 28, Cyan, Background);
        heading("WAKING", 148, White);
        detail = "ORBIT wake request";
    } else if (hid.linked) {
        row(58, "Link", "OK", false, Link);
        row(88, "Bond", hid.secure ? "OK" : "PAIRING", false, Info);
        row(118, "Wake", hidReady ? "HID" : (hid.orbitAvailable ? "ORBIT" : "--"), false, Wake);
        if (!canWake) detail = "Connect via UCD2";
    } else if (hid.advertising) {
        drawHudBrackets(canvas_, Center - 46, 54, 92, 76, 10, CyanSoft);
        drawSegments(canvas_, 92, (now_ / 65) % 12, Cyan, CyanMid, CyanSoft, true, 26);
        drawIcon(canvas_, Bluetooth, Center - 12, 80, 24, Cyan, Background);
        heading("ADV ON", 148, White);
        detail = hid.orbitAvailable ? "Pair on camera" : "Connect via UCD2";
    } else {
        drawHudBrackets(canvas_, Center - 46, 54, 92, 76, 10, Divider);
        drawIcon(canvas_, Bluetooth, Center - 12, 80, 24, Muted, Background);
        heading(hid.available ? "IDLE" : "ERROR", 148, White);
        if (hid.available) detail = hid.orbitAvailable ? "Camera offline" : "Connect via UCD2";
    }
    const bool showNotice = hasActiveNotice(state, now_);
    text(showNotice ? state.notice : detail, Center, 172, showNotice ? Amber : Muted, 1, true);
    dock(canWake ? (hidReady ? "HID" : "ORBIT") : "", hid.available && !hid.linked && !hid.waking ? "ADV" : "", "Hold B: Profile",
         false, Wake, Bluetooth);
}

void RemoteUI::drawList(const RemoteUIState& state, const Insta360BLE& camera) {
    const char* title = "";
    const char* action = "OK";
    uint8_t count = 0;
    const bool offlinePower = state.page == RemotePage::Power && !camera.ready();
    switch (state.page) {
        case RemotePage::Modes: title = "MODES"; count = CameraModeCount; break;
        case RemotePage::Menu: title = "MENU"; count = MainMenuCount; break;
        case RemotePage::Image:
            title = "IMAGE";
            count = static_cast<uint8_t>(ImageOption::Count);
            action = camera.mode() == CameraMode::Video && ImageControls[state.cursor].count ? "EDIT" : "";
            break;
        case RemotePage::EditImage: title = imageControl(state.edit).label; count = imageControl(state.edit).count; action = "SET"; break;
        case RemotePage::Camera: title = "CAMERA"; count = 3; break;
        case RemotePage::Power:
            title = "POWER";
            count = (offlinePower ? 2 : 3) + (camera.hasSavedCamera() ? 1 : 0);
            break;
        default: break;
    }

    text(title, 8, 42, Cyan, 2);
    const uint8_t visibleRows = 4;
    if (count > visibleRows) {
        const String idx = String(state.cursor + 1) + '/' + count;
        canvas_.setFont(pickFont(1));
        text(idx, 128 - canvas_.textWidth(idx), 42, Muted, 1);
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
                icon = CameraModes[i].timelapseType ? Timer : (CameraModes[i].option == 40 ? Photo : Video);
                if (i == static_cast<uint8_t>(camera.mode())) value = "NOW";
                break;
            case RemotePage::Menu: {
                static const char* labels[MainMenuCount] = {
                    "Modes", "Image", "Timer", "Camera", "Power", "Info", "Bright", "BLE"
                };
                static const uint8_t icons[MainMenuCount] = {
                    Modes, Settings, Timer, Photo, Power, Info, Sun, Bluetooth
                };
                label = labels[i];
                icon = icons[i];
                if (i == ModesMenuIndex || i == ImageMenuIndex || i == CameraMenuIndex) disabled = !camera.ready();
                if (i == TimerMenuIndex) value = state.selfTimer ? "3s" : "Off";
                else if (i == BrightnessMenuIndex) value = brightnessLabel(state.brightnessIndex);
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
                        label = saved ? "Wake cam" : "Link";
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
        row(55 + (i - first) * 29, label, value, i == state.cursor, icon, disabled);
    }

    const bool showNotice = hasActiveNotice(state, now_);
    const char* feedback = camera.feedback();
    if (showNotice) text(state.notice, Center, 180, Amber, 1, true);
    else if (*feedback) text(feedback, Center, 180, Cyan, 1, true);
    dock(action, "NEXT", "Hold B: Back");
}

void RemoteUI::drawInfo(const RemoteUIState& state, const Insta360BLE& camera) {
    const auto& info = camera.info();
    text("INFO", 8, 42, Cyan, 2);
    if (!camera.ready()) text("OFFLINE", 82, 42, Amber, 1);

    auto batteryCard = [&](int y, uint8_t icon, const char* label, int level, bool active) {
        canvas_.fillSmoothRoundRect(6, y, 123, 30, 5, Surface);
        drawIcon(canvas_, icon, 12, y + 6, 15, active ? Cyan : Disabled, Surface);
        text(label, 32, y + 11, active ? White : Muted, 2);
        const String pct = level < 0 ? "--" : String(level) + '%';
        canvas_.setFont(pickFont(1));
        canvas_.setTextSize(1);
        text(pct, 123 - canvas_.textWidth(pct), y + 11, active ? White : Muted, 1);
        canvas_.fillSmoothRoundRect(32, y + 22, 91, 4, 2, Background);
        if (level > 0) {
            const int fillW = std::max(4, std::min(level, 100) * 91 / 100);
            canvas_.fillSmoothRoundRect(32, y + 22, fillW, 4, 2, batteryColor(level, active));
        }
    };

    batteryCard(54, Photo, "AcePro3", info.battery, camera.ready());
    batteryCard(89, Stick, "StickS3", state.stickBattery, true);

    canvas_.fillSmoothRoundRect(6, 124, 123, 33, 5, Surface);
    drawIcon(canvas_, Storage, 12, 132, 16, info.totalBytes ? Cyan : Disabled, Surface);
    if (info.totalBytes) {
        constexpr double BytesPerGB = 1000000000.0;
        const char* storage = info.cardLocation == 2 ? "INT" : (info.cardLocation == 3 ? "SD" : "MEM");
        text(String(info.freeBytes / BytesPerGB, 1) + "G Free", 32, 134, White, 2);
        text(String(storage) + " / " + String(info.totalBytes / BytesPerGB, 1) + " GB", 32, 149, Muted, 1);
    } else {
        text(info.cardState < 0 ? "Storage --" : "No card", 32, 141, Muted, 1);
    }

    if (info.firmware.length()) text(info.firmware, 8, 168, Muted, 1);
    if (info.serial.length()) text(info.serial, 8, 181, Muted, 1);
    dock(camera.ready() ? "SYNC" : "", "", "Hold B: Back");
}
