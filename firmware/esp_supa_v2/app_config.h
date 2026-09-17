#pragma once

#include <Arduino.h>

namespace Config {

constexpr uint32_t DEVICE_ID = 1001UL;
constexpr char FIRMWARE_VERSION[] = "4.0.0";

constexpr uint8_t MOTOR_PIN = D6;
constexpr uint8_t DISPLAY_CLK_PIN = D3;
constexpr uint8_t DISPLAY_DIO_PIN = D4;
constexpr uint8_t OT_SENSOR_PIN = D8;
constexpr uint8_t BUTTON_PIN = D9;

constexpr uint8_t MAX_SCHEDULES = 8;
constexpr uint8_t OT_TRIP_COUNT = 5;
constexpr uint32_t MAX_MOTOR_RUNTIME_SECONDS = 30UL * 60UL;

constexpr uint32_t LOOP_INTERVAL_MS = 50UL;
constexpr uint32_t DISPLAY_INTERVAL_MS = 500UL;
constexpr uint32_t STATUS_INTERVAL_MS = 5000UL;
constexpr uint32_t SENSOR_INTERVAL_MS = 100UL;
constexpr uint32_t WIFI_RETRY_INTERVAL_MS = 30000UL;
constexpr uint32_t INTERNET_CHECK_INTERVAL_MS = 10000UL;
constexpr uint32_t LOGIN_RETRY_INTERVAL_MS = 15000UL;
constexpr uint32_t COMMAND_POLL_INTERVAL_MS = 10000UL;
constexpr uint32_t HEARTBEAT_INTERVAL_MS = 30000UL;
constexpr uint32_t SCHEDULE_FETCH_INTERVAL_MS = 120000UL;
constexpr uint32_t TIME_SYNC_INTERVAL_MS = 3600000UL;
constexpr uint32_t TIME_SYNC_RETRY_INTERVAL_MS = 5000UL;
constexpr uint32_t HTTP_CONNECT_TIMEOUT_MS = 3000UL;
constexpr uint32_t HTTP_RESPONSE_TIMEOUT_MS = 5000UL;
constexpr uint32_t TOKEN_REFRESH_BEFORE_SECONDS = 120UL;
constexpr uint32_t BUTTON_DEBOUNCE_MS = 200UL;
constexpr int32_t RTC_DRIFT_THRESHOLD_SECONDS = 30;

constexpr uint16_t EEPROM_SIZE = 64;
constexpr uint32_t PERSISTENCE_MAGIC = 0x534B5932UL;  // "SKY2"
constexpr uint16_t PERSISTENCE_VERSION = 1;

}  // namespace Config
