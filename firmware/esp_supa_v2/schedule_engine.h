#pragma once

#include <Arduino.h>

#include "app_config.h"

struct ScheduleEntry {
  int32_t sequenceId = -1;
  uint32_t startUnix = 0;
  uint32_t stopUnix = 0;
  bool enabled = false;
  bool valid = false;
};

enum class ScheduleAction : uint8_t {
  None,
  Start,
  Stop
};

struct ScheduleDecision {
  ScheduleAction action = ScheduleAction::None;
  int32_t sequenceId = -1;
};

class ScheduleEngine {
 public:
  void replace(const ScheduleEntry *entries, uint8_t count);
  ScheduleDecision evaluate(uint32_t nowUnix, bool motorOn,
                            bool startsAllowed);
  void cancelActive(bool blockRemainingWindow);
  uint32_t manualBlockUntil() const;
  void setManualBlockUntil(uint32_t value);
  int32_t activeSequenceId() const;
  uint8_t count() const;

 private:
  const ScheduleEntry *find(int32_t sequenceId) const;

  ScheduleEntry entries_[Config::MAX_SCHEDULES]{};
  uint8_t count_ = 0;
  int32_t activeSequenceId_ = -1;
  uint32_t manualBlockUntil_ = 0;
};
