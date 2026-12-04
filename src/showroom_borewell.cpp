#include <Arduino.h>
#include <EEPROM.h>
#include <TM1637Display.h>
#include <ESP8266WiFi.h>
#include <espnow.h>
extern "C"
{
#include "user_interface.h"
}

#define CLK D3
#define DIO D4

const uint8_t BUTTON_PIN = D9;

const uint8_t MAIN_FULL_SENSOR = D1;
const uint8_t MAIN_EMPTY_SENSOR = D2;
const uint8_t SOL_FULL_SENSOR = D7;
const uint8_t SOL_EMPTY_SENSOR = D6;
const uint8_t VALVE_PIN = D5;
const uint8_t PUMP_PIN = D8;

const unsigned long PUMP_COOLDOWN_MS = 5UL * 60UL * 1000UL;
const unsigned long PUMP_HARD_MAX_MS = 120UL * 60UL * 1000UL;

const unsigned long VALVE_MAX_RUN_MS = 10UL * 60UL * 1000UL;
const unsigned long VALVE_COOLDOWN_MS = 5UL * 60UL * 1000UL;

const unsigned long EMPTY_CONFIRM_MS = 30000UL;
const unsigned long FULL_CONFIRM_MS = 7500UL;

const unsigned long SOL_FILL_DELAY_MS = 2UL * 60UL * 1000UL;

const unsigned long BUTTON_DEBOUNCE_MS = 40UL;
const unsigned long CONFIG_TIMEOUT_MS = 20000UL;

const int EEPROM_ADDR_DURATION = 0;
const uint8_t DEFAULT_DURATION_MIN = 15;
const uint8_t DURATION_STEP_MIN = 5;
const uint8_t MAX_DURATION_MIN = 100;

const unsigned long RESTART_INTERVAL_MS = 1UL * 60UL * 60UL * 1000UL;

const unsigned long DEVICE1_STATUS_INTERVAL_MS = 8000UL;
const unsigned long STATUS_PRINT_MS = 2000UL;

TM1637Display display(CLK, DIO);

const uint8_t SEG_EMPTY[] = {SEG_A | SEG_D | SEG_E | SEG_F | SEG_G, SEG_D, SEG_D, SEG_D};
const uint8_t SEG_FULL[] = {SEG_A | SEG_G | SEG_F | SEG_E, SEG_A | SEG_G | SEG_F | SEG_E, SEG_D, SEG_D};
const uint8_t SEG_ERR[] = {0x79, 0x50, 0x50, 0x00};
long lastDisplayKey = -1;

uint8_t monitorBoardMac[6] = {0x68, 0xC6, 0x3A, 0xF1, 0x51, 0x7E};

struct Device1Packet
{
  uint8_t node1;
  uint8_t node5;
  uint8_t pump2;
  uint8_t node1_valve;
};

bool espnowReady = false;
unsigned long device1LastSentAt = 0;

bool mainEmpty = false, mainFull = false, solEmpty = false, solFull = false;

int node1_value = 0;
int node5_value = 0;

uint8_t motor_duration = DEFAULT_DURATION_MIN;
unsigned long pumpRunMs = 0;
bool pumpOn = false;
bool pumpManual = false;
bool pumpFault = false;
bool pumpCooling = false;
unsigned long pumpStartedAt = 0;
unsigned long pumpStoppedAt = 0;
unsigned long pumpStopSince = 0;
unsigned long mainEmptySince = 0;
unsigned long solFillSince = 0;
bool solFillConfirmed = false;

bool valveOn = false;
bool valveCooling = false;
unsigned long valveStartedAt = 0;
unsigned long valveStoppedAt = 0;
unsigned long valveFullSince = 0;
unsigned long solEmptySince = 0;

bool btnRaw = false;
bool btnStable = false;
unsigned long btnChangedAt = 0;

unsigned long lastStatusPrintAt = 0;

struct RtcState
{
  uint32_t magic;
  uint32_t node1;
  uint32_t node5;
};
const uint32_t RTC_MAGIC = 0xD1D1CAFE;
const uint8_t RTC_ADDR = 64;

bool heldFor(bool cond, unsigned long &since, unsigned long ms, unsigned long now)
{
  if (!cond)
  {
    since = 0;
    return false;
  }
  if (since == 0)
    since = now ? now : 1;
  return (now - since) >= ms;
}

bool cooldownActive(bool cooling, unsigned long stoppedAt, unsigned long total, unsigned long now)
{
  return cooling && (now - stoppedAt) < total;
}

unsigned long cooldownLeftSec(bool cooling, unsigned long stoppedAt, unsigned long total, unsigned long now)
{
  if (!cooldownActive(cooling, stoppedAt, total, now))
    return 0;
  return (total - (now - stoppedAt)) / 1000UL;
}

void saveRtcState()
{
  RtcState s = {RTC_MAGIC, (uint32_t)node1_value, (uint32_t)node5_value};
  system_rtc_mem_write(RTC_ADDR, &s, sizeof(s));
}

bool loadRtcState()
{
  RtcState s;
  if (!system_rtc_mem_read(RTC_ADDR, &s, sizeof(s)))
    return false;
  if (s.magic != RTC_MAGIC || s.node1 > 2 || s.node5 > 2)
    return false;
  node1_value = s.node1;
  node5_value = s.node5;
  return true;
}

void onEspNowSent(uint8_t *mac, uint8_t status) {}

void readSensors()
{
  mainFull = (digitalRead(MAIN_FULL_SENSOR) == LOW);
  mainEmpty = (digitalRead(MAIN_EMPTY_SENSOR) == LOW);
  solFull = (digitalRead(SOL_FULL_SENSOR) == LOW);
  solEmpty = (digitalRead(SOL_EMPTY_SENSOR) == LOW);
}

void updateNodeStates()
{
  int n1 = 2;
  int n5 = 2;
  if (solEmpty)
    n1 = 1;
  if (solFull)
    n1 = 0;
  if (mainEmpty)
    n5 = 1;
  if (mainFull)
    n5 = 0;
  if (n1 != node1_value || n5 != node5_value)
  {
    node1_value = n1;
    node5_value = n5;
    saveRtcState();
  }
}

void stopValve(unsigned long now, const char *reason);

void startPump(bool manual, unsigned long now)
{
  digitalWrite(PUMP_PIN, HIGH);
  pumpOn = true;
  pumpManual = manual;
  pumpStartedAt = now;
  pumpStopSince = 0;
  pumpRunMs = (unsigned long)motor_duration * 60UL * 1000UL;
  Serial.println(manual ? "Pump ON (manual)" : "Pump ON (auto)");
}

void stopPump(unsigned long now, const char *reason)
{
  digitalWrite(PUMP_PIN, LOW);
  pumpOn = false;
  pumpManual = false;
  pumpStoppedAt = now;
  pumpCooling = true;
  pumpStopSince = 0;
  Serial.print("Pump OFF: ");
  Serial.println(reason);

  if (valveOn)
    stopValve(now, "pump off");
}

bool tryStartPump(bool manual, unsigned long now)
{
  if (pumpOn)
    return true;
  if (cooldownActive(pumpCooling, pumpStoppedAt, PUMP_COOLDOWN_MS, now))
    return false;
  startPump(manual, now);
  return true;
}

void handlePump(unsigned long now)
{
  bool mainEmptyConfirmed = heldFor(mainEmpty, mainEmptySince, EMPTY_CONFIRM_MS, now);

  bool solFillRequest = solEmpty && !mainEmpty && !mainFull;
  solFillConfirmed = heldFor(solFillRequest, solFillSince, SOL_FILL_DELAY_MS, now);

  if (pumpOn)
  {
    unsigned long elapsed = now - pumpStartedAt;

    if (elapsed >= PUMP_HARD_MAX_MS)
    {
      pumpFault = true;
      stopPump(now, "HARD MAX RUNTIME reached (press button to clear)");
      return;
    }

    bool stopCondition = (elapsed >= pumpRunMs) || mainFull;
    if (heldFor(stopCondition, pumpStopSince, FULL_CONFIRM_MS, now))
    {
      stopPump(now, mainFull ? "main tank full (D1)" : "timed out");
    }
  }
  else
  {
    pumpStopSince = 0;

    if (!pumpFault && (mainEmptyConfirmed || solFillConfirmed))
    {
      tryStartPump(false, now);
    }
  }
}

void startValve(unsigned long now)
{
  digitalWrite(VALVE_PIN, HIGH);
  valveOn = true;
  valveStartedAt = now;
  valveFullSince = 0;
  Serial.println("Valve ON");
}

void stopValve(unsigned long now, const char *reason)
{
  digitalWrite(VALVE_PIN, LOW);
  valveOn = false;
  valveStoppedAt = now;
  valveCooling = true;
  valveFullSince = 0;
  Serial.print("Valve OFF: ");
  Serial.println(reason);
}

void handleValve(unsigned long now)
{

  bool solEmptyConfirmed = heldFor(solEmpty, solEmptySince, EMPTY_CONFIRM_MS, now);

  if (!pumpOn)
  {
    if (valveOn)
      stopValve(now, "pump off");
    return;
  }

  if (!valveOn)
  {
    valveFullSince = 0;

    if (solEmptyConfirmed && !solFull &&
        !cooldownActive(valveCooling, valveStoppedAt, VALVE_COOLDOWN_MS, now))
    {
      startValve(now);
    }
    return;
  }

  if ((now - valveStartedAt) >= VALVE_MAX_RUN_MS)
  {
    stopValve(now, "max runtime reached");
    return;
  }

  if (heldFor(solFull, valveFullSince, FULL_CONFIRM_MS, now))
  {
    stopValve(now, "solenoid tank full");
    if (!mainEmpty && pumpOn)
    {
      stopPump(now, "solenoid tank full");
    }
  }
}

void onButtonPress(unsigned long now)
{
  Serial.println("Button pressed");

  if (pumpOn)
  {
    stopPump(now, "button");
    return;
  }

  if (pumpFault)
  {
    pumpFault = false;
    Serial.println("Pump fault cleared");
  }

  if (!tryStartPump(true, now))
  {
    Serial.print("Pump cooldown active, ");
    Serial.print(cooldownLeftSec(pumpCooling, pumpStoppedAt, PUMP_COOLDOWN_MS, now));
    Serial.println(" s left");
  }
}

void handleButton(unsigned long now)
{
  bool raw = (digitalRead(BUTTON_PIN) == LOW);
  if (raw != btnRaw)
  {
    btnRaw = raw;
    btnChangedAt = now;
  }
  if ((now - btnChangedAt) >= BUTTON_DEBOUNCE_MS && btnStable != btnRaw)
  {
    btnStable = btnRaw;
    if (btnStable)
      onButtonPress(now);
  }
}

void updateDisplay(unsigned long now)
{
  long key;
  int minutesLeft = 0;

  if (pumpOn)
  {
    int32_t remainingMs = (int32_t)(pumpRunMs - (now - pumpStartedAt));
    minutesLeft = (remainingMs > 0) ? (int)((remainingMs + 59999L) / 60000L) : 0;
    key = 1000 + minutesLeft;
  }
  else if (pumpFault)
    key = 1;
  else if (mainEmpty)
    key = 2;
  else if (mainFull)
    key = 3;
  else
    key = 4;

  if (key == lastDisplayKey)
    return;
  lastDisplayKey = key;

  if (pumpOn)
    display.showNumberDec(minutesLeft, false);
  else if (key == 1)
    display.setSegments(SEG_ERR);
  else if (key == 2)
    display.setSegments(SEG_EMPTY);
  else if (key == 3)
    display.setSegments(SEG_FULL);
  else
    display.showNumberDec(0, false);
}

void sendDevice1Status(unsigned long now)
{
  if (!espnowReady)
    return;
  if (now - device1LastSentAt < DEVICE1_STATUS_INTERVAL_MS)
    return;
  device1LastSentAt = now;

  Device1Packet pkt;
  pkt.node1 = node1_value;
  pkt.node5 = node5_value;
  pkt.pump2 = pumpOn ? 1 : 0;
  pkt.node1_valve = valveOn ? 1 : 0;

  esp_now_send(monitorBoardMac, (uint8_t *)&pkt, sizeof(pkt));
  Serial.println("Device1 status packet sent to Monitor Board");
}

void printStatus(unsigned long now)
{
  if (now - lastStatusPrintAt < STATUS_PRINT_MS)
    return;
  lastStatusPrintAt = now;

  Serial.println("=========================================");
  Serial.printf("Uptime: %lu s | Duration setting: %u min\n", now / 1000UL, motor_duration);
  Serial.printf("Pump: %d%s%s | Valve: %d\n", pumpOn, pumpManual ? " (manual)" : "", pumpFault ? " FAULT" : "", valveOn);
  if (pumpOn)
  {
    int32_t remainingMs = (int32_t)(pumpRunMs - (now - pumpStartedAt));
    Serial.printf("Pump time left: %ld s\n", (long)(remainingMs / 1000L));
  }
  Serial.printf("Main tank:     empty=%d full=%d\n", mainEmpty, mainFull);
  Serial.printf("Solenoid tank: empty=%d full=%d\n", solEmpty, solFull);
  Serial.printf("node1=%d node5=%d\n", node1_value, node5_value);
  if (solFillSince != 0 && !solFillConfirmed)
    Serial.printf("Solenoid fill starts in: %lu s\n", (SOL_FILL_DELAY_MS - (now - solFillSince)) / 1000UL);
  else if (solFillConfirmed)
    Serial.println("Solenoid fill request: confirmed");
  Serial.printf("Cooldown left: pump %lu s, valve %lu s\n",
                cooldownLeftSec(pumpCooling, pumpStoppedAt, PUMP_COOLDOWN_MS, now),
                cooldownLeftSec(valveCooling, valveStoppedAt, VALVE_COOLDOWN_MS, now));
}

void checkRestart(unsigned long now)
{
  if (now < RESTART_INTERVAL_MS)
    return;

  if (pumpOn || valveOn)
  {
    static unsigned long lastMsgAt = 0;
    if (now - lastMsgAt >= 60000UL)
    {
      lastMsgAt = now;
      Serial.println("Restart interval reached but pump/valve running -- restart deferred");
    }
    return;
  }

  Serial.println("Restart interval reached, pump and valve idle -- restarting now");
  saveRtcState();
  Serial.flush();
  delay(100);
  ESP.restart();
}

void configureDuration()
{
  Serial.println("Config mode: press the button to add 5 min (wraps after 100). Saves after 20 s idle.");
  display.showNumberDec(motor_duration, false);

  while (digitalRead(BUTTON_PIN) == LOW)
    delay(10);
  delay(BUTTON_DEBOUNCE_MS);

  bool wasDown = false;
  unsigned long lastActivity = millis();

  while (millis() - lastActivity < CONFIG_TIMEOUT_MS)
  {
    bool down = (digitalRead(BUTTON_PIN) == LOW);
    if (down && !wasDown)
    {
      delay(BUTTON_DEBOUNCE_MS);
      if (digitalRead(BUTTON_PIN) == LOW)
      {
        motor_duration += DURATION_STEP_MIN;
        if (motor_duration > MAX_DURATION_MIN)
          motor_duration = DURATION_STEP_MIN;
        display.showNumberDec(motor_duration, false);
        Serial.printf("Duration: %u min\n", motor_duration);
        lastActivity = millis();
      }
      else
      {
        down = false;
      }
    }
    wasDown = down;
    delay(10);
  }

  if (EEPROM.read(EEPROM_ADDR_DURATION) != motor_duration)
  {
    EEPROM.write(EEPROM_ADDR_DURATION, motor_duration);
    if (EEPROM.commit())
      Serial.println("EEPROM successfully committed");
    else
      Serial.println("ERROR! EEPROM commit failed");
  }
}

void setup()
{

  Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);

  pinMode(PUMP_PIN, OUTPUT);
  pinMode(VALVE_PIN, OUTPUT);
  digitalWrite(PUMP_PIN, LOW);
  digitalWrite(VALVE_PIN, LOW);

  pinMode(BUTTON_PIN, (BUTTON_PIN == D0) ? INPUT : INPUT_PULLUP);
  pinMode(MAIN_FULL_SENSOR, INPUT_PULLUP);
  pinMode(MAIN_EMPTY_SENSOR, INPUT_PULLUP);
  pinMode(SOL_FULL_SENSOR, INPUT_PULLUP);
  pinMode(SOL_EMPTY_SENSOR, INPUT_PULLUP);

  display.setBrightness(0x0f);
  display.clear();

  delay(500);

  EEPROM.begin(16);
  motor_duration = EEPROM.read(EEPROM_ADDR_DURATION);
  if (motor_duration < 1 || motor_duration > MAX_DURATION_MIN)
    motor_duration = DEFAULT_DURATION_MIN;

  if (digitalRead(BUTTON_PIN) == LOW)
    configureDuration();

  pumpRunMs = (unsigned long)motor_duration * 60UL * 1000UL;
  Serial.printf("Pump run time: %u min\n", motor_duration);

  for (int i = 0; i < 8; i++)
  {
    display.showNumberDec(motor_duration, false);
    delay(200);
    display.clear();
    delay(200);
  }

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  wifi_set_channel(1);
  Serial.print(F("This device's MAC: "));
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != 0)
  {
    Serial.println(F("ESP-NOW init failed"));
  }
  else
  {
    esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
    esp_now_register_send_cb(onEspNowSent);
    if (esp_now_add_peer(monitorBoardMac, ESP_NOW_ROLE_SLAVE, 1, NULL, 0) == 0)
    {
      espnowReady = true;
      Serial.println(F("ESP-NOW ready -- will send status to Monitor Board"));
    }
    else
    {
      Serial.println(F("ESP-NOW add peer failed"));
    }
  }

  readSensors();
  if (!loadRtcState())
  {
    node1_value = 2;
    node5_value = 2;
  }
  updateNodeStates();

  btnRaw = btnStable = (digitalRead(BUTTON_PIN) == LOW);
  btnChangedAt = millis();

  lastDisplayKey = -1;
}

void loop()
{
  unsigned long now = millis();

  readSensors();
  updateNodeStates();
  handleButton(now);
  handlePump(now);
  handleValve(now);
  updateDisplay(now);
  sendDevice1Status(now);
  printStatus(now);
  checkRestart(now);

  delay(10);
}