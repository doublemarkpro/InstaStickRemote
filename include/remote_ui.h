#pragma once

#include <M5Unified.h>
#include "config.h"
#include "insta360_ble.h"
#include "mini_hid_probe.h"

enum class RemotePage : uint8_t { Home, Modes, Menu, Image, EditImage, Camera, Power, ConfirmOff, Info, Profiles };
enum class RemoteProfile : uint8_t { Ucd2, MiniHid, Count };

constexpr uint8_t ModesMenuIndex      = 0;
constexpr uint8_t ImageMenuIndex      = 1;
constexpr uint8_t TimerMenuIndex      = 2;
constexpr uint8_t CameraMenuIndex     = 3;
constexpr uint8_t PowerMenuIndex      = 4;
constexpr uint8_t InfoMenuIndex       = 5;
constexpr uint8_t BrightnessMenuIndex = 6;
constexpr uint8_t ProfileMenuIndex    = 7;
constexpr uint8_t MainMenuCount       = ProfileMenuIndex + 1;

struct RemoteUIState {
    RemotePage page = RemotePage::Home;
    RemotePage confirmReturn = RemotePage::Home;
    uint8_t cursor = 0;
    ImageOption edit = ImageOption::Clarity;
    int stickBattery = -1;
    uint8_t countdown = 0;
    bool selfTimer = false;
    bool clockReady = false;
    uint8_t brightnessIndex = LCD_DEFAULT_BRIGHTNESS_INDEX;
    RemoteProfile profile = RemoteProfile::Ucd2;
    mini_hid::Status hid;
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
    void drawSaved(const CameraSave& saved);
    void drawProfiles(const RemoteUIState& state);
    void drawMiniHid(const RemoteUIState& state);
    const lgfx::IFont* pickFont(int font) const;
    void text(const String& value, int x, int y, uint16_t color, int font = 2, bool centered = false,
              int maxWidth = 0);
    void heading(const String& value, int y, uint16_t color);
    void status(const String& value, uint16_t color);
    void homeDetail(const char* label, const String& value, uint16_t color);
    void homeCameraDetail(const Insta360BLE& camera);
    void homePanel(const char* label, uint16_t color);
    void activityCard(const char* label, const char* title, uint8_t icon, uint16_t color, bool spinning = false);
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
    CameraLink shownLink_ = CameraLink::Offline;
    uint32_t linkAt_ = 0;
    uint32_t now_ = 0;
};
