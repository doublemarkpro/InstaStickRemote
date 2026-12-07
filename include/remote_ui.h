#pragma once

#include <M5Unified.h>
#include "insta360_ble.h"

enum class RemotePage : uint8_t { Home, Modes, Menu, Image, EditImage, Camera, Power, ConfirmOff, Info };

struct RemoteUIState {
    RemotePage page = RemotePage::Home;
    uint8_t cursor = 0;
    ImageOption edit = ImageOption::Clarity;
    int stickBattery = -1;
    uint8_t countdown = 0;
    bool selfTimer = false;
    bool clockReady = false;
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
    void draw(const RemoteUIState& state, const Insta360BLE& camera);

private:
    void drawHome(const RemoteUIState& state, const Insta360BLE& camera);
    void drawList(const RemoteUIState& state, const Insta360BLE& camera);
    void drawInfo(const RemoteUIState& state, const Insta360BLE& camera);
    void text(const String& value, int x, int y, uint16_t color, int font = 2, bool centered = false);
    void footer(const char* top, const char* bottom = "");
    void row(uint8_t row, const char* label, const String& value, bool selected);

    M5Canvas canvas_{&M5.Display};
};
