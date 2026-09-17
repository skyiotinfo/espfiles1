#pragma once

#include <Arduino.h>

enum class ControlSource : uint8_t {
  Boot,
  App,
  Button,
  Schedule,
  Overtemperature,
  SafetyCutoff
};

struct PersistentState {
  uint32_t manualBlockUntil = 0;
  uint32_t motorOnSince = 0;
  bool motorWasOn = false;
  bool overtemperatureTripped = false;
};

class StateStore {
 public:
  void begin();
  bool load(PersistentState &state);
  void save(const PersistentState &state);

 private:
  uint32_t lastChecksum_ = 0;
};

class MotorController {
 public:
  void begin(uint8_t pin);
  bool setState(bool on, ControlSource source, uint32_t nowUnix);
  bool isOn() const;
  uint32_t runtimeSeconds(uint32_t nowUnix) const;
  uint32_t startedUnix() const;
  ControlSource source() const;

 private:
  uint8_t pin_ = 0;
  bool on_ = false;
  uint32_t startedUnix_ = 0;
  uint32_t startedMillis_ = 0;
  ControlSource source_ = ControlSource::Boot;
};

enum class SafetyEvent : uint8_t {
  None,
  OvertemperatureTrip,
  RuntimeCutoff
};

class SafetyManager {
 public:
  void begin(uint8_t sensorPin, bool restoredTrip);
  SafetyEvent evaluate(uint32_t nowUnix, MotorController &motor);
  bool isTripped() const;
  void resetTrip();

 private:
  uint8_t sensorPin_ = 0;
  uint8_t consecutiveTripReadings_ = 0;
  bool tripped_ = false;
};
