#pragma once

#include <M5Unified.h>
#include "insta360_ble.h"
#include "mini_hid_probe.h"

enum class RemotePage : uint8_t { Home, Modes, Menu, Image, EditImage, Camera, Power, ConfirmOff, Info, Profiles };
enum class RemoteProfile : uint8_t { Ucd2, MiniHid, Count };
constexpr uint8_t UpdateMenuIndex = static_cast<uint8_t>(RemoteProfile::Count);
constexpr uint8_t ProfileMenuIndex = 5;
constexpr uint8_t MainMenuCount = ProfileMenuIndex + 1;

struct RemoteUIState {
    RemotePage page = RemotePage::Home;
    uint8_t cursor = 0;
    ImageOption edit = ImageOption::Clarity;
    int stickBattery = -1;
    uint8_t countdown = 0;
    bool selfTimer = false;
    bool clockReady = false;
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
    void draw(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now);
    bool animated(const RemoteUIState& state, const Insta360BLE& camera, uint32_t now) const;

private:
    void drawHome(const RemoteUIState& state, const Insta360BLE& camera);
    void drawList(const RemoteUIState& state, const Insta360BLE& camera);
    void drawInfo(const RemoteUIState& state, const Insta360BLE& camera);
    void drawLink(const Insta360BLE& camera);
    void drawCapture(const Insta360BLE& camera);
    void drawSaved(const CameraSave& saved);
    void drawProfiles(const RemoteUIState& state);
    void drawMiniHid(const RemoteUIState& state);
    void text(const String& value, int x, int y, uint16_t color, int font = 2, bool centered = false);
    void heading(const String& value, int y, uint16_t color);
    void footer(const char* a, const char* b = "", const char* note = "");
    void row(int y, const char* label, const String& value, bool selected, uint8_t icon);

    M5Canvas canvas_{&M5.Display};
    CameraLink shownLink_ = CameraLink::Offline;
    uint32_t linkAt_ = 0;
    uint32_t now_ = 0;
};
