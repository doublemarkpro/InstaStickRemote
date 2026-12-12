#include <M5Unified.h>
#include "config.h"
#include "mini_hid_probe.h"
#include "peer.h"

namespace {
M5Canvas screen(&M5.Display);
lab::Clicks clicks;
uint32_t lastLink, lastSub, redrawAt, messageUntil;
bool triedA, initialized;
const char* message = "";

void notice(const char* text) {
    message = text;
    messageUntil = millis() + 1800;
    Serial.printf("[LAB] %s\n", text);
}

void draw(const mini_hid::Status& hid) {
    constexpr uint16_t bg = 0x0863, panel = 0x1105, blue = 0x451F, green = 0x474F, dim = 0x9516;
    auto line = [](const char* text, int y, uint16_t color, bool big = false) {
        screen.setTextColor(color);
        screen.setTextSize(big && strlen(text) <= 10 ? 2 : 1);
        screen.drawCenterString(text, 67, y);
    };
    const bool active = peer::selected();
    const bool ready = hid.secure && peer::shutterSubscribed();
    screen.fillSprite(bg);
    line("STICK S3  /  MINI LAB", 10, blue);
    screen.fillRoundRect(4, 30, 127, 59, 7, panel);
    line(active ? "UCD2 ON SAME LINK" : "HID PERIPHERAL", 42, dim);
    line(!initialized ? "Init error" : hid.waking ? "ORBIT" : !hid.linked ?
         (hid.advertising ? "Pair now" : "Offline") : active ? peer::label() :
         ready ? "Try R1" : "Connected", 61, TFT_WHITE, true);
    auto flag = [&](const char* name, bool on, int y) {
        screen.setTextSize(1);
        screen.setTextColor(TFT_WHITE);
        screen.drawString(name, 10, y);
        screen.setTextColor(on ? green : dim);
        screen.drawString(on ? "YES" : "--", 103, y);
    };
    flag("Secure bond", hid.secure, 103);
    flag("R1 shutter", peer::shutterSubscribed(), 121);
    flag("R2 wake", hid.subscribed, 139);
    screen.drawFastHLine(8, 159, 119, panel);
    line(!hid.linked ? "Pair on camera" : peer::probeFailed() ? "Probe stopped" : active ? "A shutter   B mode" :
         ready ? "A single   B double" : "R1 not ready", 172, TFT_WHITE);
    line(!hid.linked ? (hid.orbitAvailable ? "Hold A for ORBIT" : "B advertise") :
         active ? "HID keys disabled" : peer::canProbe() ? "Hold B to test BE80" : "Reconnect for BE80", 190, dim);
    if (lab::due(millis(), messageUntil)) message = "";
    line(*message ? message : active ? peer::result() : "Insta360 Mini Remote", 218, blue);
    screen.pushSprite(0, 0);
}

void execute(bool a, bool held, const mini_hid::Status& hid) {
    if (clicks.edges || hid.waking) return notice("Busy");
    if (!hid.linked) {
        if (!a && !held) notice(mini_hid::advertise() ? "Advertising" : "Not available");
        else if (a && held && hid.orbitAvailable && !peer::connected())
            notice(mini_hid::sendWake() == mini_hid::WakeResult::Orbit ? "ORBIT" : "Wake unavailable");
        else notice("Pair on camera");
        return;
    }
    if (!peer::connected()) return notice("Link changed");
    if (held) {
        if (!a) {
            if (peer::probeFailed()) {
                peer::returnToHid();
                notice("HID selected");
            } else if (!peer::probe()) notice("Reconnect to reset");
        } else if (!peer::selected() && hid.secure && hid.subscribed) {
            notice(mini_hid::sendWake() == mini_hid::WakeResult::Hid ? "R2 wake test" : "Wake unavailable");
        } else notice("Wake unavailable");
        return;
    }
    if (peer::selected()) {
        if (!peer::press(a ? lab::Buttons::Key::Shutter : lab::Buttons::Key::Mode)) notice(peer::label());
        return;
    }
    if (!peer::shutterSubscribed()) return notice(peer::canProbe() ? "No R1 - hold B" : "No R1 subscription");
    if (!hid.secure) return notice("Need secure bond");
    if (!a && !triedA) return notice("Try A first");
    clicks.start(!a, millis());
}

struct Key {
    bool down = false;
    uint32_t since = 0;
    void poll(bool a, bool pressed, bool released, const mini_hid::Status& hid) {
        if (pressed) { down = true; since = millis(); }
        if (released && down) {
            down = false;
            execute(a, millis() - since >= BUTTON_HOLD_MS, hid);
        }
    }
} keyA, keyB;
}  // namespace

void setup() {
    M5.begin(M5.config());
    Serial.begin(115200);
    M5.Display.setRotation(0);
    M5.Display.setBrightness(LCD_ACTIVE_BRIGHTNESS);
    screen.setColorDepth(16);
    screen.createSprite(135, 240);
    initialized = peer::begin();
}

void loop() {
    M5.update();
    mini_hid::update();
    if (initialized) peer::update();
    const auto hid = mini_hid::status();
    if (peer::session() != lastLink || peer::subscription() != lastSub) {
        lastLink = peer::session();
        lastSub = peer::subscription();
        clicks.edges = 0;
        triedA = keyA.down = keyB.down = false;
        message = "";
    }
    if (initialized) {
        if (Serial.available() && Serial.read() == '?') {
            Serial.printf("[LAB] linked=%u secure=%u R1=%u R2=%u path=%s state=%s\n",
                          hid.linked, hid.secure, peer::shutterSubscribed(), hid.subscribed,
                          peer::selected() ? "BE80" : "HID", peer::label());
        }
        keyA.poll(true, M5.BtnA.wasPressed(), M5.BtnA.wasReleased(), hid);
        keyB.poll(false, M5.BtnB.wasPressed(), M5.BtnB.wasReleased(), hid);
        uint8_t value;
        if (clicks.poll(millis(), hid.secure && peer::shutterSubscribed(), value)) {
            if (!peer::sendEdge(value)) {
                clicks.edges = 0;
                notice("R1 TX failed");
            } else if (!clicks.edges) {
                triedA = true;
                notice("R1 sent - check cam");
            }
        }
    }
    if (lab::due(millis(), redrawAt)) {
        redrawAt = millis() + 120;
        draw(hid);
    }
    delay(5);
}
