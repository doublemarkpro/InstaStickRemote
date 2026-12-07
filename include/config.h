#pragma once

#include <Arduino.h>

// ===== Insta360 BLE Service & Characteristic UUIDs =====
// Primary (most Insta360 cameras including X3 / Ace Pro series)
static constexpr const char* INSTA_SERVICE_UUID_PRIMARY = "0000be80-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_WRITE_UUID_PRIMARY   = "0000be81-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_NOTIFY_UUID_PRIMARY  = "0000be82-0000-1000-8000-00805f9b34fb";

// Fallback variant seen on some Insta360 models/firmwares
static constexpr const char* INSTA_SERVICE_UUID_ALT     = "0000ce80-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_WRITE_UUID_ALT       = "0000ce81-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_NOTIFY_UUID_ALT      = "0000ce82-0000-1000-8000-00805f9b34fb";

// If iOS Insta360BLELab test shows Ace Pro 3 needs Write Without Response, set this to false
static constexpr bool INSTA_WRITE_WITH_RESPONSE = true;

// ===== Low-Power Settings =====
// Dim / turn off LCD backlight after idle (BLE stays connected for instant shutter)
static constexpr uint32_t SCREEN_OFF_TIMEOUT_MS = 15000;   // 15 seconds
// Auto power-off / deep sleep after long idle (not recording)
static constexpr uint32_t AUTO_SLEEP_TIMEOUT_MS = 300000;  // 5 minutes
// LCD brightness when active (0-255)
static constexpr uint8_t LCD_ACTIVE_BRIGHTNESS  = 160;

// ===== Interaction Settings =====
static constexpr uint32_t DOUBLE_CLICK_WINDOW_MS = 320;
static constexpr uint32_t LONG_PRESS_SLEEP_MS    = 1500;
static constexpr uint8_t  TIMER_SHOT_SECONDS     = 3;

// ===== IMU Shake-to-Selfie Settings =====
// Gently shake the selfie stick to trigger a 3-second countdown photo
static constexpr bool  ENABLE_SHAKE_TRIGGER = true;
static constexpr float SHAKE_G_THRESHOLD    = 2.6f;        // Acceleration magnitude in g
static constexpr uint32_t SHAKE_COOLDOWN_MS = 4000;
