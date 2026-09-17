#include <Arduino.h>
#include <TM1637Display.h>

#include "app_config.h"
#include "device_state.h"
#include "schedule_engine.h"
#include "supabase_client.h"
#include "time_service.h"

namespace {

StateStore stateStore;
MotorController motor;
SafetyManager safety;
ScheduleEngine schedules;
SupabaseClient cloud;
TimeService timeService;
TM1637Display display(Config::DISPLAY_CLK_PIN, Config::DISPLAY_DIO_PIN);

volatile bool buttonInterruptPending = false;
volatile uint32_t lastButtonInterruptMs = 0;

bool pendingCommandSync = false;
bool pendingReport = true;
bool state2Known = false;
int knownState2 = 0;
String pendingError;

uint32_t lastSensorMs = 0;
uint32_t lastDisplayMs = 0;
uint32_t lastStatusMs = 0;
uint32_t lastPollMs = 0;
uint32_t lastHeartbeatMs = 0;
uint32_t lastScheduleFetchMs = 0;
uint32_t scheduleDay = UINT32_MAX;
bool colonVisible = false;

void persistState() {
  PersistentState state;
  state.manualBlockUntil = schedules.manualBlockUntil();
  state.motorOnSince = motor.startedUnix();
  state.motorWasOn = motor.isOn();
  state.overtemperatureTripped = safety.isTripped();
  stateStore.save(state);
}

bool changeMotor(bool on, ControlSource source, bool syncCommand) {
  if (on && safety.isTripped()) {
    Serial.println(F("[MOTOR] ON rejected: overtemperature latch"));
    return false;
  }

  const bool changed = motor.setState(on, source, timeService.now());
  if (changed) {
    pendingCommandSync = pendingCommandSync || syncCommand;
    pendingReport = true;
    persistState();
  }
  return changed;
}

void IRAM_ATTR onButtonInterrupt() {
  const uint32_t nowMs = millis();
  if (nowMs - lastButtonInterruptMs >= Config::BUTTON_DEBOUNCE_MS) {
    lastButtonInterruptMs = nowMs;
    buttonInterruptPending = true;
  }
}

void handleButton() {
  noInterrupts();
  const bool pressed = buttonInterruptPending;
  buttonInterruptPending = false;
  interrupts();
  if (!pressed) {
    return;
  }

  if (safety.isTripped()) {
    safety.resetTrip();
    pendingError = "";
    pendingReport = true;
    persistState();
    Serial.println(F("[BUTTON] Overtemperature latch reset"));
    return;
  }

  const bool turningOn = !motor.isOn();
  if (!turningOn) {
    schedules.cancelActive(true);
  }
  changeMotor(turningOn, ControlSource::Button, true);
}

void serviceSafety() {
  const uint32_t nowMs = millis();
  if (nowMs - lastSensorMs < Config::SENSOR_INTERVAL_MS) {
    return;
  }
  lastSensorMs = nowMs;

  const SafetyEvent event = safety.evaluate(timeService.now(), motor);
  if (event == SafetyEvent::None) {
    return;
  }

  schedules.cancelActive(true);
  pendingCommandSync = true;
  pendingReport = true;
  pendingError =
      event == SafetyEvent::OvertemperatureTrip
          ? "Overtemperature trip"
          : "Maximum motor runtime exceeded";
  persistState();
  Serial.printf("[SAFETY] %s\n", pendingError.c_str());
}

void serviceSchedules() {
  const uint32_t nowUnix = timeService.now();
  if (nowUnix == 0) {
    return;
  }

  const uint32_t previousBlock = schedules.manualBlockUntil();
  const ScheduleDecision decision = schedules.evaluate(
      nowUnix, motor.isOn(), !safety.isTripped());
  if (previousBlock != schedules.manualBlockUntil()) {
    persistState();
  }

  if (decision.action == ScheduleAction::Start) {
    Serial.printf("[SCHEDULE] Starting sequence %ld\n",
                  static_cast<long>(decision.sequenceId));
    changeMotor(true, ControlSource::Schedule, true);
  } else if (decision.action == ScheduleAction::Stop) {
    Serial.printf("[SCHEDULE] Stopping sequence %ld\n",
                  static_cast<long>(decision.sequenceId));
    changeMotor(false, ControlSource::Schedule, true);
  }
}

void applyCloudCommand(int state1) {
  if (pendingCommandSync) {
    return;
  }

  const bool requestedOn = state1 == 1;
  if (!requestedOn && schedules.activeSequenceId() >= 0) {
    schedules.cancelActive(true);
    persistState();
  }

  if (requestedOn && safety.isTripped()) {
    pendingCommandSync = true;  // Reconcile the unsafe cloud ON to OFF.
    pendingReport = true;
    return;
  }

  changeMotor(requestedOn, ControlSource::App, false);
}

void serviceCloudWork(bool connectivityRequestPerformed) {
  if (connectivityRequestPerformed || !cloud.ready()) {
    return;
  }

  const uint32_t nowMs = millis();

  // Learn state_2 before sending state_1 so this firmware never
  // accidentally overwrites another output with a hardcoded zero.
  if (!state2Known) {
    int state1 = 0;
    int state2 = 0;
    lastPollMs = nowMs;
    if (cloud.pollCommand(state1, state2)) {
      knownState2 = state2;
      state2Known = true;
      applyCloudCommand(state1);
    }
    return;
  }

  if (pendingCommandSync) {
    if (cloud.setDeviceCommand(motor.isOn() ? 1 : 0, knownState2)) {
      pendingCommandSync = false;
      pendingReport = true;
    }
    return;
  }

  if (pendingReport ||
      nowMs - lastHeartbeatMs >= Config::HEARTBEAT_INTERVAL_MS) {
    lastHeartbeatMs = nowMs;
    if (cloud.reportDeviceState(motor.isOn(), pendingError)) {
      pendingReport = false;
      pendingError = "";
    }
    return;
  }

  const uint32_t currentDay = timeService.now() / 86400UL;
  if (scheduleDay != currentDay ||
      lastScheduleFetchMs == 0 ||
      nowMs - lastScheduleFetchMs >=
          Config::SCHEDULE_FETCH_INTERVAL_MS) {
    lastScheduleFetchMs = nowMs;
    ScheduleEntry entries[Config::MAX_SCHEDULES];
    uint8_t count = 0;
    if (cloud.fetchSchedules(timeService, entries, count)) {
      schedules.replace(entries, count);
      scheduleDay = currentDay;
    }
    return;
  }

  if (lastPollMs == 0 ||
      nowMs - lastPollMs >= Config::COMMAND_POLL_INTERVAL_MS) {
    lastPollMs = nowMs;
    int state1 = 0;
    int state2 = knownState2;
    if (cloud.pollCommand(state1, state2)) {
      knownState2 = state2;
      applyCloudCommand(state1);
    }
  }
}

void updateDisplay() {
  const uint32_t nowMs = millis();
  if (nowMs - lastDisplayMs < Config::DISPLAY_INTERVAL_MS) {
    return;
  }
  lastDisplayMs = nowMs;

  if (safety.isTripped()) {
    const uint8_t errorSegments[4] = {0x79, 0x50, 0x50, 0x3F};
    display.setSegments(errorSegments);
    return;
  }

  if (motor.isOn()) {
    const uint32_t runtime = motor.runtimeSeconds(timeService.now());
    const uint32_t elapsedMinutes = runtime / 60UL;
    const uint16_t minutes =
        static_cast<uint16_t>(elapsedMinutes > 99UL ? 99UL
                                                   : elapsedMinutes);
    const uint8_t seconds = runtime % 60UL;
    display.showNumberDecEx(minutes * 100 + seconds, 0b01000000, true);
    return;
  }

  if (timeService.hasValidTime()) {
    colonVisible = !colonVisible;
    const DateTime now = timeService.displayTime();
    display.showNumberDecEx(now.hour() * 100 + now.minute(),
                            colonVisible ? 0b01000000 : 0, true);
  } else {
    display.clear();
  }
}

void printStatus() {
  const uint32_t nowMs = millis();
  if (nowMs - lastStatusMs < Config::STATUS_INTERVAL_MS) {
    return;
  }
  lastStatusMs = nowMs;
  Serial.printf(
      "[STATUS] motor=%d trip=%d wifi=%d cloud=%d schedules=%u active=%ld "
      "heap=%u\n",
      motor.isOn(), safety.isTripped(), cloud.wifiConnected(), cloud.ready(),
      schedules.count(), static_cast<long>(schedules.activeSequenceId()),
      ESP.getFreeHeap());
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(100);
  Serial.printf("\n=== SkyIoT Pump Controller %s ===\n",
                Config::FIRMWARE_VERSION);

  motor.begin(Config::MOTOR_PIN);  // Fail-safe boot state is always OFF.
  stateStore.begin();
  PersistentState restored;
  stateStore.load(restored);
  schedules.setManualBlockUntil(restored.manualBlockUntil);
  safety.begin(Config::OT_SENSOR_PIN,
               restored.overtemperatureTripped);

  if (restored.motorWasOn) {
    pendingCommandSync = true;
    pendingError = "Power restored; motor held OFF for safety";
  }
  persistState();

  pinMode(Config::BUTTON_PIN, INPUT_PULLUP);
  attachInterrupt(digitalPinToInterrupt(Config::BUTTON_PIN),
                  onButtonInterrupt, FALLING);

  display.setBrightness(0x0A);
  display.clear();
  timeService.begin();
  cloud.begin();
}

void loop() {
  handleButton();
  serviceSafety();
  serviceSchedules();

  timeService.service(cloud.wifiConnected());
  const bool connectivityRequestPerformed =
      cloud.service(timeService.hasValidTime());
  serviceCloudWork(connectivityRequestPerformed);

  updateDisplay();
  printStatus();
  delay(Config::LOOP_INTERVAL_MS);
}
