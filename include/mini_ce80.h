#pragma once
#include "mini_keys.h"
#include "mini_mode_sync.h"

struct ble_gap_event;

// Accessory-side remote service. Session and encryption are rechecked on send.
namespace ce80 {
void begin();
bool install();
void observe(const ble_gap_event& event);
void print();
const char* status();
bool subscribed();
bool ready();
bool standby();
mini_keys::Capture capture();
CameraMode mode();
mini_mode::Stats stats();
uint32_t recordingSeconds();
unsigned replies();
unsigned marks();
uint32_t epoch();
bool send(const mini_keys::Frame& packet, uint32_t expectedEpoch);
}  // namespace ce80
