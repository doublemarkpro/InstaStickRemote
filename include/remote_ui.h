#pragma once

#include <M5Unified.h>

enum class RemoteMode : uint8_t {
    Video = 0,
    Photo = 1,
    Timer3s = 2
};

struct RemoteUIState {
    RemoteMode mode = RemoteMode::Video;
    bool bleConnected = false;
    bool bleScanning = false;
    String deviceName = "SCANNING";
    int batteryPercent = 100;

    bool isRecording = false;
    uint32_t recSeconds = 0;
    uint32_t photoCount = 0;
    int countdownSeconds = 0;  // > 0 when 3s timer is counting down

    String toastText = "";
    bool flashActive = false;
};

class RemoteUI {
public:
    void begin();
    void draw(const RemoteUIState& state);

private:
    M5Canvas canvas_{&M5.Display};
};
