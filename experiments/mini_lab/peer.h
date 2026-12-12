#pragma once

#include "controls.h"
#include <NimBLEDevice.h>

// GATT client on the incoming GAP peripheral connection. No scanner or connect().
namespace peer {
bool begin();
void update();
bool connected();
bool shutterSubscribed();
bool sendEdge(uint8_t value);
uint32_t session();
uint32_t subscription();
bool probe();
bool canProbe();
bool selected();
bool probeFailed();
void returnToHid();
bool press(lab::Buttons::Key key);
const char* label();
const char* result();
}  // namespace peer
