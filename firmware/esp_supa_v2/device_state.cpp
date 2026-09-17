#include "device_state.h"

#include <EEPROM.h>

#include "app_config.h"

namespace {

struct __attribute__((packed)) StoredRecord {
  uint32_t magic;
  uint16_t version;
  uint16_t size;
  uint32_t manualBlockUntil;
  uint32_t motorOnSince;
  uint8_t motorWasOn;
  uint8_t overtemperatureTripped;
  uint8_t reserved[6];
  uint32_t checksum;
};

uint32_t checksumRecord(const StoredRecord &record) {
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(&record);
  uint32_t hash = 2166136261UL;
  for (size_t i = 0; i < offsetof(StoredRecord, checksum); ++i) {
    hash ^= bytes[i];
    hash *= 16777619UL;
  }
  return hash;
}

}  // namespace

void StateStore::begin() {
  EEPROM.begin(Config::EEPROM_SIZE);
}

bool StateStore::load(PersistentState &state) {
  StoredRecord record{};
  EEPROM.get(0, record);

  const uint32_t checksum = checksumRecord(record);
  if (record.magic != Config::PERSISTENCE_MAGIC ||
      record.version != Config::PERSISTENCE_VERSION ||
      record.size != sizeof(StoredRecord) ||
      record.checksum != checksum) {
    state = PersistentState{};
    lastChecksum_ = 0;
    Serial.println(F("[STORE] No valid state; using safe defaults"));
    return false;
  }

  state.manualBlockUntil = record.manualBlockUntil;
  state.motorOnSince = record.motorOnSince;
  state.motorWasOn = record.motorWasOn == 1;
  state.overtemperatureTripped = record.overtemperatureTripped == 1;
  lastChecksum_ = checksum;
  Serial.println(F("[STORE] State restored"));
  return true;
}

void StateStore::save(const PersistentState &state) {
  StoredRecord record{};
  record.magic = Config::PERSISTENCE_MAGIC;
  record.version = Config::PERSISTENCE_VERSION;
  record.size = sizeof(StoredRecord);
  record.manualBlockUntil = state.manualBlockUntil;
  record.motorOnSince = state.motorOnSince;
  record.motorWasOn = state.motorWasOn ? 1 : 0;
  record.overtemperatureTripped =
      state.overtemperatureTripped ? 1 : 0;
  record.checksum = checksumRecord(record);

  if (record.checksum == lastChecksum_) {
    return;
  }

  EEPROM.put(0, record);
  if (EEPROM.commit()) {
    lastChecksum_ = record.checksum;
    Serial.println(F("[STORE] State saved"));
  } else {
    Serial.println(F("[STORE] EEPROM commit failed"));
  }
}

void MotorController::begin(uint8_t pin) {
  pin_ = pin;
  pinMode(pin_, OUTPUT);
  digitalWrite(pin_, LOW);
  on_ = false;
  source_ = ControlSource::Boot;
}

bool MotorController::setState(bool on, ControlSource source,
                               uint32_t nowUnix) {
  if (on_ == on) {
    if (on) {
      source_ = source;
    }
    return false;
  }

  // The physical output is always changed before persistence or networking.
  digitalWrite(pin_, on ? HIGH : LOW);
  on_ = on;
  source_ = source;

  if (on) {
    startedUnix_ = nowUnix;
    startedMillis_ = millis();
  } else {
    startedUnix_ = 0;
    startedMillis_ = 0;
  }

  Serial.printf("[MOTOR] %s source=%u\n", on ? "ON" : "OFF",
                static_cast<unsigned>(source));
  return true;
}

bool MotorController::isOn() const {
  return on_;
}

uint32_t MotorController::runtimeSeconds(uint32_t nowUnix) const {
  if (!on_) {
    return 0;
  }
  if (startedUnix_ > 0 && nowUnix >= startedUnix_) {
    return nowUnix - startedUnix_;
  }
  return (millis() - startedMillis_) / 1000UL;
}

uint32_t MotorController::startedUnix() const {
  return startedUnix_;
}

ControlSource MotorController::source() const {
  return source_;
}

void SafetyManager::begin(uint8_t sensorPin, bool restoredTrip) {
  sensorPin_ = sensorPin;
  pinMode(sensorPin_, INPUT_PULLUP);
  tripped_ = restoredTrip;
}

SafetyEvent SafetyManager::evaluate(uint32_t nowUnix,
                                    MotorController &motor) {
  if (!motor.isOn()) {
    consecutiveTripReadings_ = 0;
    return SafetyEvent::None;
  }

  if (digitalRead(sensorPin_) == LOW) {
    if (consecutiveTripReadings_ < Config::OT_TRIP_COUNT) {
      ++consecutiveTripReadings_;
    }
  } else {
    consecutiveTripReadings_ = 0;
  }

  if (consecutiveTripReadings_ >= Config::OT_TRIP_COUNT) {
    tripped_ = true;
    consecutiveTripReadings_ = 0;
    motor.setState(false, ControlSource::Overtemperature, nowUnix);
    return SafetyEvent::OvertemperatureTrip;
  }

  if (motor.runtimeSeconds(nowUnix) >=
      Config::MAX_MOTOR_RUNTIME_SECONDS) {
    motor.setState(false, ControlSource::SafetyCutoff, nowUnix);
    return SafetyEvent::RuntimeCutoff;
  }

  return SafetyEvent::None;
}

bool SafetyManager::isTripped() const {
  return tripped_;
}

void SafetyManager::resetTrip() {
  tripped_ = false;
  consecutiveTripReadings_ = 0;
}
