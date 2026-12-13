#pragma once

#include <M5Unified.h>
#include "config.h"
#include "display_power.h"
#include "insta360_ble.h"
#include "mini_hid_probe.h"
#include "mini_mode_sync.h"

enum class RemotePage : uint8_t { Home, Modes, Menu, Image, EditImage, Camera, Power, ConfirmOff, Info, Settings, Color, Profiles };
enum class RemoteProfile : uint8_t { Ucd2, MiniHid, Count };

constexpr uint8_t ModesMenuIndex      = 0;
constexpr uint8_t ImageMenuIndex      = 1;
constexpr uint8_t CameraMenuIndex   = 2;
constexpr uint8_t PowerMenuIndex    = 3;
constexpr uint8_t SettingsMenuIndex = 4;
constexpr uint8_t InfoMenuIndex     = 5;
constexpr uint8_t MainMenuCount     = InfoMenuIndex + 1;

constexpr uint8_t ScreenSettingIndex     = 0;
constexpr uint8_t BrightnessSettingIndex = 1;
constexpr uint8_t ColorSettingIndex      = 2;
constexpr uint8_t ProfileSettingIndex    = 3;
constexpr uint8_t TimerSettingIndex      = 4; // UCD2 only
constexpr uint8_t SettingsCount          = TimerSettingIndex + 1;
constexpr uint8_t settingsCount(RemoteProfile profile) {
    return profile == RemoteProfile::MiniHid ? TimerSettingIndex : SettingsCount;
}

constexpr uint8_t RedColorIndex   = 0;
constexpr uint8_t GreenColorIndex = 1;
constexpr uint8_t BlueColorIndex  = 2;
constexpr uint8_t ResetColorIndex = 3;
constexpr uint8_t ColorCount      = ResetColorIndex + 1;

struct RemoteUIState {
    RemotePage page = RemotePage::Home;
    RemotePage confirmReturn = RemotePage::Home;
    uint8_t cursor = 0;
    ImageOption edit = ImageOption::Clarity;
    int stickBattery = -1;
    uint8_t countdown = 0;
    bool selfTimer = false;
    bool clockReady = false;
    uint8_t screenIndex = display_power::Linked;
    uint8_t brightnessIndex = LCD_DEFAULT_BRIGHTNESS_INDEX;
    uint16_t accentColor = LCD_DEFAULT_ACCENT;
    RemoteProfile profile = RemoteProfile::Ucd2;
    mini_hid::Status hid;
    CameraMode miniMode = CameraMode::Unknown;
    mini_mode::Stats miniStats;
    uint32_t miniSeconds = 0;
    bool miniSwitching = false;
    bool miniReady = false;
    bool miniPoweringOff = false;
    bool miniStandby = false;
    bool miniRecording = false;
    bool miniWaiting = false;
    const char* notice = "";
    uint32_t noticeAt = 0;
};

struct ImageChoice {
    int16_t value;
    const char* label;
};

struct ImageControl {
    const char* label;
    const ImageChoice* choices;
    uint8_t count;
};

const ImageControl& imageControl(ImageOption option);

class RemoteUI {
public:
    void begin();
    void syncLink(CameraLink link, uint32_t now);
    void draw(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now);
    bool animated(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) const;

private:
    void drawTelemetry(const RemoteUIState& state, const Insta360BLE& camera, int y);
    void drawHome(const RemoteUIState& state, const Insta360BLE& camera);
    void drawList(const RemoteUIState& state, const Insta360BLE& camera);
    void drawConfirmOff(const Insta360BLE& camera);
    void drawInfo(const Insta360BLE& camera);
    void drawLink(const RemoteUIState& state, const Insta360BLE& camera);
    void drawCapture(const Insta360BLE& camera);
    void drawElapsed(uint32_t elapsedSeconds);
    void drawSaved(const CameraSave& saved);
    void drawProfiles(const RemoteUIState& state);
    void drawColor(const RemoteUIState& state);
    void setAccent(uint16_t color);
    void drawMiniHid(const RemoteUIState& state);
    const lgfx::IFont* pickFont(int font) const;
    void text(const String& value, int x, int y, uint16_t color, int font = 2, bool centered = false,
              int maxWidth = 0);
    void heading(const String& value, int y, uint16_t color);
    void status(const String& value, uint16_t color);
    void homeDetail(const char* label, const String& value, uint16_t color);
    void homeCameraDetail(const Insta360BLE& camera);
    void homePanel(const char* label, uint16_t color);
    void activityCard(const char* label, const char* title, uint8_t icon, uint16_t statusColor, bool spinning = false);
    void drawThemedMenuIcon(uint8_t icon, int x, int y);
    void row(int y, const char* label, const String& value, bool selected, uint8_t icon, bool disabled = false);

    M5Canvas canvas_{&M5.Display};
    lgfx::PointerWrapper fontDataSmall_;
    lgfx::PointerWrapper fontDataBody_;
    lgfx::PointerWrapper fontDataHeading_;
    lgfx::PointerWrapper fontDataTimer_;
    lgfx::VLWfont fontSmall_;
    lgfx::VLWfont fontBody_;
    lgfx::VLWfont fontHeading_;
    lgfx::VLWfont fontTimer_;
    bool fontsLoaded_ = false;
    uint16_t accentColor_ = LCD_DEFAULT_ACCENT;
    uint16_t accentInk_ = LCD_DEFAULT_ACCENT;
    uint16_t accentIconBackground_ = 0;
    uint16_t selectedInk_ = 0xFFFF;
    CameraLink shownLink_ = CameraLink::Offline;
    uint32_t linkAt_ = 0;
    uint32_t miniHintsAt_ = 0;
    uint32_t now_ = 0;
};
