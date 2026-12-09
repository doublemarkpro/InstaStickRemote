#pragma once

#include <Arduino.h>

class NimBLEAdvertisementData;

namespace camera_wake {

constexpr uint32_t OrbitDurationMs = 5000;
bool validSuffix(const String& suffix);
String loadSavedSuffix();
bool setAdvertisementData(NimBLEAdvertisementData& packet);
bool startOrbit(const String& suffix);

}  // namespace camera_wake
