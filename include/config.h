#pragma once

#include <Arduino.h>

// Ace Pro 3 UCD2 BLE service and characteristics.
static constexpr const char* INSTA_SERVICE_UUID_PRIMARY = "0000be80-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_WRITE_UUID_PRIMARY   = "0000be81-0000-1000-8000-00805f9b34fb";
static constexpr const char* INSTA_NOTIFY_UUID_PRIMARY  = "0000be82-0000-1000-8000-00805f9b34fb";

// ===== Low-Power Settings =====
// Dim / turn off LCD backlight after idle (BLE stays connected for instant shutter)
static constexpr uint32_t SCREEN_OFF_TIMEOUT_MS = 30000;   // 30 seconds
// Auto power-off / deep sleep after long idle (not recording)
static constexpr uint32_t AUTO_SLEEP_TIMEOUT_MS = 300000;  // 5 minutes
// Keep the first four indices stable for presets already stored in NVS.
static constexpr uint8_t LCD_BRIGHTNESS_LEVELS[] = {28, 60, 110, 180, 12};
static constexpr uint8_t LCD_BRIGHTNESS_COUNT    = sizeof(LCD_BRIGHTNESS_LEVELS) / sizeof(LCD_BRIGHTNESS_LEVELS[0]);
static constexpr uint8_t LCD_DEFAULT_BRIGHTNESS_INDEX = 1;
static constexpr uint8_t LCD_ACTIVE_BRIGHTNESS   = LCD_BRIGHTNESS_LEVELS[LCD_DEFAULT_BRIGHTNESS_INDEX];
// RGB565, sampled from the StickS3 front button in the product image.
static constexpr uint16_t LCD_DEFAULT_ACCENT = 0x0BF6;

// ===== Interaction Settings =====
static constexpr uint32_t BUTTON_HOLD_MS = 800;
static constexpr uint32_t BUTTON_A_MAX_PRESS_MS = 1500;
static constexpr uint8_t TIMER_SHOT_SECONDS = 3;

// ===== IMU Shake-to-Selfie Settings =====
// Gently shake the selfie stick to trigger a 3-second countdown photo
static constexpr bool  ENABLE_SHAKE_TRIGGER = true;
static constexpr float SHAKE_G_THRESHOLD    = 2.6f;        // Acceleration magnitude in g
static constexpr uint32_t SHAKE_COOLDOWN_MS = 4000;
