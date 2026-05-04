#pragma once

#include <Arduino.h>

#ifndef LOCK_OTA_HOSTNAME
#define LOCK_OTA_HOSTNAME "boring-lootbox"
#endif

#ifndef LOCK_OTA_SSID
#define LOCK_OTA_SSID LOCK_OTA_HOSTNAME
#endif

#ifndef LOCK_OTA_USERNAME
#define LOCK_OTA_USERNAME "ota"
#endif

#ifndef LOCK_OTA_AP_PASSWORD
#define LOCK_OTA_AP_PASSWORD "CHANGE_ME_OTA_AP_PASSWORD"
#endif

#ifndef LOCK_OTA_PASSWORD
#define LOCK_OTA_PASSWORD ""
#endif

#ifndef LOCK_BLE_PAIRING_PASSKEY
#define LOCK_BLE_PAIRING_PASSKEY 123456
#endif

namespace Config {
constexpr uint8_t PIEZO_BUTTON_PIN = 4;          // FSR analog (ADC-capable on ESP32-C3)
constexpr uint8_t PIEZO_BUZZER_PIN = 3;          // Piezo 1
constexpr uint8_t PIEZO_BUZZER_RETURN_PIN = 21;  // Piezo 2
constexpr uint8_t MOTOR_IN1_PIN = 5;
constexpr uint8_t MOTOR_IN2_PIN = 6;
constexpr uint8_t LIMIT_OPEN_PIN = 7;
constexpr uint8_t LIMIT_CLOSED_PIN = 10;
constexpr uint8_t RESERVED_PIN = 20;
constexpr uint32_t MOTOR_PWM_FREQUENCY_HZ = 20000;
constexpr uint8_t MOTOR_PWM_RESOLUTION_BITS = 8;
constexpr uint8_t MOTOR_PWM_MAX_DUTY = 255;
constexpr uint32_t MOTOR_RAMP_DURATION_MS = 120;

constexpr const char *BLE_DEVICE_NAME = "Boring Lootbox";
constexpr const char *BLE_MANUFACTURER = "Codex Lock";
constexpr const char *OTA_HOSTNAME = LOCK_OTA_HOSTNAME;
constexpr const char *OTA_SSID = LOCK_OTA_SSID;
constexpr const char *OTA_USERNAME = LOCK_OTA_USERNAME;
constexpr const char *OTA_AP_PASSWORD = LOCK_OTA_AP_PASSWORD;
constexpr const char *OTA_PASSWORD = LOCK_OTA_PASSWORD;

constexpr int BUTTON_THRESHOLD = 5;
constexpr int BUTTON_RELEASE_THRESHOLD = 2;
constexpr bool BUTTON_ACTIVE_LOW = true;
constexpr uint32_t BUTTON_NOISE_WINDOW_MS = 5000;
constexpr uint32_t BUTTON_NOISE_SAMPLE_MS = 50;
constexpr uint32_t BUTTON_CALIBRATION_MS = 1500;
constexpr int BUTTON_NOISE_TRIGGER_MULTIPLIER = 1;
constexpr int BUTTON_NOISE_TRIGGER_MIN_EXCESS = 3;
constexpr int BUTTON_NOISE_RELEASE_MULTIPLIER = 1;
constexpr int BUTTON_NOISE_RELEASE_MIN_EXCESS = 4;
constexpr uint32_t BUTTON_PRESS_STABLE_MS = 25;
constexpr uint32_t BUTTON_RELEASE_STABLE_MS = 40;
constexpr uint32_t BUTTON_STUCK_REBASE_MS = 1200;
constexpr uint32_t BUTTON_DEBUG_LOG_MS = 200;
constexpr uint32_t DEBOUNCE_MS = 80;

constexpr uint32_t MULTI_PRESS_WINDOW_MS = 1800;
constexpr uint32_t AUTH_WAIT_TIMEOUT_MS = 3000;
constexpr uint32_t AUTO_CLOSE_DELAY_MS = 60000;
constexpr uint32_t AUTO_CLOSE_WARNING_TO_CLOSE_MS = 60000;
constexpr uint32_t AUTO_CLOSE_CRICKET_MS = 5000;
constexpr uint32_t IDLE_OPEN_TIMEOUT_MS = 300000;
constexpr uint32_t DISCONNECT_GRACE_MS = 4000;
constexpr uint32_t LIMIT_IGNORE_START_MS = 80;
constexpr uint32_t LIMIT_DEBOUNCE_MS = 10;
constexpr uint32_t ACTUATOR_TIMEOUT_MS = 800;
constexpr uint32_t PAIRING_SETTLE_MS = 3000;
constexpr uint32_t PAIRING_TIMEOUT_MS = 180000;
constexpr uint32_t PAIRING_SIGNAL_MS = 2000;

constexpr int RSSI_ENTER_AUTHORIZED = -65;
constexpr int RSSI_EXIT_AUTHORIZED = -75;
constexpr int RSSI_UNKNOWN = -127;
constexpr uint32_t BLE_PAIRING_PASSKEY = LOCK_BLE_PAIRING_PASSKEY;

constexpr uint32_t RSSI_POLL_MS = 1000;
constexpr uint32_t STATUS_LOG_MS = 2000;
constexpr uint32_t HID_DRIFT_REPORT_MS = 3000;
constexpr uint32_t OTA_CONFIRM_STABLE_MS = 15000;
constexpr uint32_t OTA_WINDOW_MS = 300000;
constexpr uint32_t OTA_BLE_SETTLE_MS = 750;
constexpr uint32_t OTA_CANCEL_GUARD_MS = 4000;
constexpr uint32_t OTA_SIGNAL_MS = 2000;
constexpr uint32_t OTA_AP_DEBUG_PERIOD_MS = 2000;
constexpr uint32_t TASK_WDT_TIMEOUT_MS = 8000;
constexpr uint16_t OTA_HTTP_PORT = 80;
constexpr uint8_t OTA_AP_CHANNEL = 1;
constexpr uint8_t OTA_AP_MAX_CONNECTIONS = 3;
constexpr int8_t OTA_AP_TX_POWER = 78;

constexpr uint16_t BUZZER_FREQ_HZ = 2400;
constexpr uint8_t BUZZER_RESOLUTION_BITS = 8;
constexpr uint8_t BUZZER_DUTY = 128;
#if defined(ESP32) && (!defined(ESP_ARDUINO_VERSION_MAJOR) || ESP_ARDUINO_VERSION_MAJOR < 3)
constexpr uint8_t BUZZER_LEDC_CHANNEL = 0;
#endif
}  // namespace Config

inline constexpr uint8_t HID_REPORT_MAP[] = {
  0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x85, 0x01,
  0x09, 0x01, 0xA1, 0x00, 0x09, 0x30, 0x09, 0x31,
  0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02,
  0x81, 0x02, 0xC0, 0x05, 0x09, 0x19, 0x01, 0x29,
  0x08, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95,
  0x08, 0x81, 0x02, 0xC0
};

struct GamepadReport {
  uint8_t reportId;
  int8_t x;
  int8_t y;
  uint8_t buttons;
} __attribute__((packed));
