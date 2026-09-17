#include "time_service.h"

#include <ESP8266WiFi.h>
#include <Wire.h>
#include <time.h>

#include "app_config.h"

namespace {

constexpr uint32_t MIN_VALID_UNIX_TIME = 1000000000UL;

uint32_t systemUnixTime() {
  const time_t value = time(nullptr);
  return value > static_cast<time_t>(MIN_VALID_UNIX_TIME)
             ? static_cast<uint32_t>(value)
             : 0;
}

}  // namespace

void TimeService::begin() {
  Wire.begin();
  rtcAvailable_ = rtc_.begin();
  if (rtcAvailable_) {
    Serial.printf("[TIME] DS1307 found, running=%d\n", rtc_.isrunning());
  } else {
    Serial.println(F("[TIME] DS1307 not found; using NTP clock"));
  }

  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
}

void TimeService::service(bool networkAvailable) {
  if (!networkAvailable) {
    return;
  }

  const uint32_t nowMs = millis();
  const uint32_t interval =
      lastSuccessMs_ == 0 ? Config::TIME_SYNC_RETRY_INTERVAL_MS
                          : Config::TIME_SYNC_INTERVAL_MS;
  if (lastAttemptMs_ != 0 && nowMs - lastAttemptMs_ < interval) {
    return;
  }
  lastAttemptMs_ = nowMs;

  const uint32_t ntpTime = systemUnixTime();
  if (ntpTime == 0) {
    Serial.println(F("[TIME] Waiting for NTP"));
    return;
  }

  if (rtcAvailable_) {
    if (!rtc_.isrunning()) {
      rtc_.adjust(DateTime(ntpTime));
      Serial.println(F("[TIME] Started RTC from NTP"));
    } else {
      const int64_t drift =
          static_cast<int64_t>(ntpTime) - rtc_.now().unixtime();
      const uint32_t absoluteDrift =
          static_cast<uint32_t>(drift < 0 ? -drift : drift);
      if (absoluteDrift > Config::RTC_DRIFT_THRESHOLD_SECONDS) {
        rtc_.adjust(DateTime(ntpTime));
        Serial.printf("[TIME] RTC corrected by %lu seconds\n",
                      static_cast<unsigned long>(absoluteDrift));
      }
    }
  }

  lastSuccessMs_ = nowMs;
}

uint32_t TimeService::now() const {
  if (rtcAvailable_ && rtc_.isrunning()) {
    return rtc_.now().unixtime();
  }
  return systemUnixTime();
}

uint32_t TimeService::dailyTime(uint8_t hour, uint8_t minute,
                                int32_t offsetSeconds) const {
  const uint32_t current = now();
  if (current == 0 || hour > 23 || minute > 59) {
    return 0;
  }

  time_t currentTime = static_cast<time_t>(current);
  struct tm utc {};
  gmtime_r(&currentTime, &utc);

  const int64_t midnight =
      static_cast<int64_t>(current) -
      (static_cast<int64_t>(utc.tm_hour) * 3600LL +
       static_cast<int64_t>(utc.tm_min) * 60LL + utc.tm_sec);
  const int64_t result =
      midnight + static_cast<int64_t>(hour) * 3600LL +
      static_cast<int64_t>(minute) * 60LL + offsetSeconds;

  return result > MIN_VALID_UNIX_TIME && result <= UINT32_MAX
             ? static_cast<uint32_t>(result)
             : 0;
}

bool TimeService::hasValidTime() const {
  return now() > MIN_VALID_UNIX_TIME;
}

bool TimeService::rtcAvailable() const {
  return rtcAvailable_ && rtc_.isrunning();
}

DateTime TimeService::displayTime() const {
  return DateTime(now());
}
