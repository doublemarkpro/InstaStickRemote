#include <M5Unified.h>
#include "config.h"
#include "mini_hid_probe.h"
#include "pairing.h"
#include "mini_ce80.h"
#include "peer.h"

namespace {
M5Canvas screen(&M5.Display);
lab::Clicks clicks;
lab::CeShutter shutter;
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
    const bool privateReady = hid.secure && ce80::ready();
    screen.fillSprite(bg);
    line("MINI LAB  /  CE82", 10, blue);
    screen.fillRoundRect(4, 30, 127, 59, 7, panel);
    line(active ? "UCD2 ON SAME LINK" : pairing::label(), 42, dim);
    line(!initialized ? "Init error" : hid.waking ? "ORBIT" : !hid.linked ?
         (hid.advertising ? "Pair now" : "Offline") : active ? peer::label() :
         privateReady ? "CE82 READY" : ce80::subscribed() ? "CE82 WAIT" :
         ready ? "Try R1" : "Connected", 61, privateReady && !active ? green : TFT_WHITE, true);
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
         privateReady ? "A shutter  /  1 click" : ce80::subscribed() ? "Wait for handshake" :
         ready ? "A single   B double" : "Waiting for remote", 172, TFT_WHITE);
    line(!hid.linked ? (hid.orbitAvailable && hid.advertising ? "B profile  Hold A wake" : "B advertise") :
         active ? "HID keys disabled" : ce80::status(), 190, dim);
    if (lab::due(millis(), messageUntil)) message = "";
    line(*message ? message : active ? peer::result() : "Insta360 Mini Remote", 218, blue);
    screen.pushSprite(0, 0);
}

void execute(bool a, bool held, const mini_hid::Status& hid, uint32_t ceEpoch, bool ceArmed) {
    if (clicks.edges || hid.waking) return notice("Busy");
    if (ceEpoch != ce80::epoch()) return notice("Link changed");
    if (!hid.linked) {
        if (!a && !held && hid.advertising && hid.orbitAvailable)
            notice(pairing::cycle() ? pairing::label() : "Switch failed");
        else if (!a && !held) notice(mini_hid::advertise() ? "Advertising" : "Not available");
        else if (a && held && hid.orbitAvailable && !peer::connected())
            notice(mini_hid::sendWake() == mini_hid::WakeResult::Orbit ? "ORBIT" : "Wake unavailable");
        else notice("Pair on camera");
        return;
    }
    if (!peer::connected()) return notice("Link changed");
    if (!peer::selected() && (ceArmed || ce80::subscribed())) {
        if (!a || held) return notice("Short A only");
        if (!ceArmed || !hid.secure) return notice("CE82 not ready");
        lab::CeShutter::Frame packet{};
        if (!shutter.take(ceEpoch, millis(), packet)) return notice("Wait before next A");
        return notice(ce80::send(packet, ceEpoch) ? "CE82 sent - check cam" : "CE82 TX failed");
    }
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
    if (!peer::shutterSubscribed()) return notice("No R1 subscription");
    if (!hid.secure) return notice("Need secure bond");
    if (!a && !triedA) return notice("Try A first");
    clicks.start(!a, millis());
}

struct Key {
    bool down = false, ceArmed = false;
    uint32_t since = 0, ceEpoch = 0;
    void poll(bool a, bool pressed, bool released, const mini_hid::Status& hid) {
        if (pressed) {
            down = true;
            since = millis();
            ceEpoch = ce80::epoch();
            ceArmed = a && hid.secure && ce80::ready() && !peer::selected();
        }
        if (released && down) {
            down = false;
            execute(a, millis() - since >= BUTTON_HOLD_MS, hid, ceEpoch, ceArmed);
        }
    }
} keyA, keyB;
}  // namespace

void setup() {
    Serial.setTxBufferSize(4096);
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
        const int command = Serial.available() ? Serial.read() : -1;
        if (command == 't') lab_att::dumpTable();
        if (command == '?') {
            Serial.printf("[LAB] linked=%u secure=%u R1=%u R2=%u path=%s state=%s\n",
                          hid.linked, hid.secure, peer::shutterSubscribed(), hid.subscribed,
                          peer::selected() ? "BE80" : ce80::subscribed() ? "CE82" : "HID",
                          !peer::selected() && ce80::subscribed() ? ce80::status() : peer::label());
            Serial.printf("[PAIR] profile=%s advertising=%u target=%u\n",
                          pairing::label(), hid.advertising, hid.orbitAvailable);
            peer::printHandshake();
        }
        if ((keyA.down || M5.BtnA.wasPressed()) && (keyB.down || M5.BtnB.wasPressed())) {
            keyA.down = keyB.down = false;
            notice("One key at a time");
        } else {
            keyA.poll(true, M5.BtnA.wasPressed(), M5.BtnA.wasReleased(), hid);
            keyB.poll(false, M5.BtnB.wasPressed(), M5.BtnB.wasReleased(), hid);
        }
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
