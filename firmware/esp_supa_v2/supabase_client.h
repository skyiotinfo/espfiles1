#pragma once

#include <Arduino.h>

#include "schedule_engine.h"

class TimeService;

class SupabaseClient {
 public:
  void begin();
  bool service(bool tlsClockReady);

  bool wifiConnected() const;
  bool ready() const;
  bool pollCommand(int &state1, int &state2);
  bool fetchSchedules(const TimeService &timeService,
                      ScheduleEntry *entries, uint8_t &count);
  bool setDeviceCommand(int state1, int state2);
  bool reportDeviceState(bool motorOn, const String &lastError);

 private:
  bool checkReachability();
  bool login();
  bool get(const String &url, String &response);
  bool post(const String &url, const String &body);
  void handleHttpStatus(int statusCode);
  bool tokenNeedsRefresh() const;

  String accessToken_;
  String deviceUrl_;
  String schedulesUrl_;
  String commandRpcUrl_;
  String reportRpcUrl_;
  bool reachable_ = false;
  bool authenticated_ = false;
  uint32_t tokenIssuedMs_ = 0;
  uint32_t tokenLifetimeMs_ = 0;
  uint32_t lastWifiAttemptMs_ = 0;
  uint32_t lastReachabilityCheckMs_ = 0;
  uint32_t lastLoginAttemptMs_ = 0;
};
