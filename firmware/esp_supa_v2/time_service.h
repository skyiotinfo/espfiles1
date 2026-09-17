#pragma once

#include <Arduino.h>
#include <RTClib.h>

class TimeService {
 public:
  void begin();
  void service(bool networkAvailable);
  uint32_t now() const;
  uint32_t dailyTime(uint8_t hour, uint8_t minute,
                     int32_t offsetSeconds) const;
  bool hasValidTime() const;
  bool rtcAvailable() const;
  DateTime displayTime() const;

 private:
  mutable RTC_DS1307 rtc_;
  bool rtcAvailable_ = false;
  uint32_t lastAttemptMs_ = 0;
  uint32_t lastSuccessMs_ = 0;
};
