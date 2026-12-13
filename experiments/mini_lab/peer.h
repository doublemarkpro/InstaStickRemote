#pragma once

#include "controls.h"
#include <NimBLEDevice.h>

// GATT client on the incoming GAP peripheral connection. No scanner or connect().
namespace peer {
bool begin();
void update();
void printHandshake();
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

// ATT request counters are written on the NimBLE host task and read in loop().
namespace lab_att {
void reset();
void print();
void dumpTable();
}  // namespace lab_att
