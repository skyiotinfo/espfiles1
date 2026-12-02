#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <espnow.h>
extern "C" {
  #include "user_interface.h"
}

#define DEVICE_ID 3

const uint8_t EMPTY_SENSOR_PIN  = D2;
const uint8_t FULL_SENSOR_PIN   = D1;
const uint8_t VALVE_PIN         = D8;
const bool    SENSOR_ACTIVE_LOW = true;

// No MAC addresses needed: broadcast to everyone, motor board filters by header/id.
uint8_t motorMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

const unsigned long DEBOUNCE_MS             = 200;    
const unsigned long EMPTY_CONFIRM_MS        = 15000;   
const unsigned long FULL_CONFIRM_MS         = 5000;   
const unsigned long REQUEST_RETRY_MS        = 3000;   // was 3000 -- more time for a slow reply to arrive before resending
const unsigned long HEARTBEAT_MS            = 8000;  // one heartbeat (sent SEND_REPEAT times) every 8 s
const uint8_t       SEND_REPEAT             = 5;     // every signal is sent 5 times ...
const unsigned long SEND_GAP_MS             = 200;   // ... 200 ms apart (e.g. 2111 2111 2111 2111 2111)
const unsigned long OPEN_REQUEST_TIMEOUT_MS = 120000; // was 60000 -- don't give up on a genuinely slow (not lost) reply
const unsigned long MOTOR_SILENCE_TIMEOUT_MS = 120000; // was 60000 -- same reasoning while valve is open

const unsigned long VALVE_MAX_RUN_MS  = 30UL * 60UL * 1000UL; 
const unsigned long VALVE_COOLDOWN_MS = 5UL  * 60UL * 1000UL; 


bool valveOpen = false;  

bool rawEmptyStable = false;
bool rawFullStable  = false;
bool candEmpty = false, candFull = false;
unsigned long candidateSince = 0;

bool prevEmptyStable = false;
bool prevFullStable  = false;
unsigned long emptySustainedSince = 0; 
unsigned long fullSustainedSince  = 0; 

bool wantOpenRequested  = false;
bool wantCloseRequested = false;
unsigned long lastRequestAt = 0;
unsigned long lastHeartbeat = 0;


unsigned long openRequestStreakStart = 0; 


unsigned long lastCommandReceivedAt = 0;
bool          everReceivedCommand   = false;

unsigned long valveOpenedAt      = 0; 
unsigned long valveCooldownUntil = 0; 

volatile uint16_t rxQueue[8];
volatile uint8_t  rxHead = 0;
volatile bool     rxAvailable = false;


bool readSensor(uint8_t pin);
uint16_t buildRequest(bool wantsOpen);
void sendRequest(bool wantsOpen);
void openValveLocal();
void closeValveLocal();
void handleCommand(uint16_t signal);
void updateSensors();
void evaluateAndRequest();
void checkMotorSilence();
void checkValveRunLimit(); 


bool readSensor(uint8_t pin) {
  bool raw = digitalRead(pin);
  return SENSOR_ACTIVE_LOW ? (raw == LOW) : (raw == HIGH);
}

uint16_t buildRequest(bool wantsOpen) {
  return 2000 + (DEVICE_ID * 100) + (wantsOpen ? 11 : 0);
}

// Signal = 2 <id> <high> <low>
//   2x11 = empty   (needs water  -> OPEN request / valve already open)
//   2x10 = middle  (neither full nor empty -> keep running as it is)
//   2x00 = full    (CLOSE)
//   2x01 = error   (sensors contradict each other)
uint16_t levelCode(uint8_t high, uint8_t low) {
  return 2000 + (DEVICE_ID * 100) + (high * 10) + low;
}

// Code sent as the 4 s heartbeat. A real OPEN request (2x11) is only sent by the
// confirm/cooldown logic in evaluateAndRequest(), so the heartbeat never says "empty"
// unless the valve is already open.
uint16_t heartbeatCode() {
  if (rawEmptyStable && rawFullStable) return levelCode(0, 1);              // error
  if (valveOpen) return rawEmptyStable ? levelCode(1, 1) : levelCode(1, 0); // empty : middle
  return rawFullStable ? levelCode(0, 0) : levelCode(1, 0);                 // full  : middle
}

uint16_t      burstCode   = 0;
uint8_t       burstLeft   = 0;
unsigned long burstNextAt = 0;

void sendCode(uint16_t code)
{
  esp_now_send(motorMac, (uint8_t *)&code, sizeof(code));
  for (int i = 0; i < SEND_REPEAT; i++)
  {
    Serial.printf("%04d ", code);
  }
  Serial.println();
  lastRequestAt = millis();
  burstCode = code; // the other copies go out from serviceBurst()
  burstLeft = SEND_REPEAT - 1;
  burstNextAt = millis() + SEND_GAP_MS;
}

void serviceBurst() {
  if (burstLeft > 0 && (long)(millis() - burstNextAt) >= 0) {
    esp_now_send(motorMac, (uint8_t *)&burstCode, sizeof(burstCode));
    burstLeft--;
    burstNextAt = millis() + SEND_GAP_MS;
  }
}

void sendRequest(bool wantsOpen) {
  sendCode(buildRequest(wantsOpen));
}

void openValveLocal() {
  if (!valveOpen) {
    digitalWrite(VALVE_PIN, HIGH);
    valveOpen = true;
    valveOpenedAt = millis(); 
    Serial.println("🚿 Valve OPEN (approved by motor board)");
  }
  wantOpenRequested = false;
  openRequestStreakStart = 0; 
}

void closeValveLocal() {
  if (valveOpen) {
    digitalWrite(VALVE_PIN, LOW);
    valveOpen = false;
    valveOpenedAt = 0;                                 
    valveCooldownUntil = millis() + VALVE_COOLDOWN_MS;  
    Serial.println("🚿 Valve CLOSED (5 min cooldown before it can reopen)");
  }
  wantCloseRequested = false;
}

void handleCommand(uint16_t signal) {
  uint8_t header = signal / 1000;
  if (header != 3) return; 

  uint8_t id = (signal / 100) % 10;
  if (id != DEVICE_ID) return; 


  lastCommandReceivedAt = millis();
  everReceivedCommand   = true;

  uint16_t sub = signal % 100;
  if (sub == 1) {
    openValveLocal();
  } else if (sub == 0) {
    closeValveLocal();
  }
}

void updateSensors() {
  bool nowEmpty = readSensor(EMPTY_SENSOR_PIN);
  bool nowFull  = readSensor(FULL_SENSOR_PIN);

 
  if (nowEmpty != candEmpty || nowFull != candFull) {
    candEmpty = nowEmpty;
    candFull  = nowFull;
    candidateSince = millis();
  } else if (millis() - candidateSince >= DEBOUNCE_MS) {
    rawEmptyStable = candEmpty;
    rawFullStable  = candFull;
  }

  if (rawEmptyStable) {
    if (!prevEmptyStable) emptySustainedSince = millis();
  } else {
    emptySustainedSince = 0;
  }
  prevEmptyStable = rawEmptyStable;

  if (rawFullStable) {
    if (!prevFullStable) fullSustainedSince = millis();
  } else {
    fullSustainedSince = 0;
  }
  prevFullStable = rawFullStable;
}

void evaluateAndRequest() {
  bool emptyActive = rawEmptyStable;
  bool fullActive  = rawFullStable;

  if (emptyActive && fullActive) {
    // Sensors contradict each other: no request, only report the error (2x01) every heartbeat
    if (millis() - lastHeartbeat >= HEARTBEAT_MS) {
      Serial.println("⚠️  Both level sensors active at once — reporting error (check wiring)");
      sendCode(heartbeatCode());
      lastHeartbeat = millis();
    }
    return;
  }

  bool emptyConfirmed = rawEmptyStable && emptySustainedSince != 0 &&
                         (millis() - emptySustainedSince >= EMPTY_CONFIRM_MS);
  bool fullConfirmed  = rawFullStable && fullSustainedSince != 0 &&
                         (millis() - fullSustainedSince >= FULL_CONFIRM_MS);

  bool cooldownActive = (millis() < valveCooldownUntil); 
  bool needsOpen  = emptyConfirmed && !valveOpen && !cooldownActive; 
  bool needsClose = fullConfirmed  && valveOpen;

  unsigned long now = millis();
  bool retryDue     = (now - lastRequestAt >= REQUEST_RETRY_MS);
  bool heartbeatDue = (now - lastHeartbeat >= HEARTBEAT_MS);

  if (needsOpen && (!wantOpenRequested || retryDue)) {
    if (!wantOpenRequested) {
      openRequestStreakStart = now; 
    }
    wantOpenRequested  = true;
    wantCloseRequested = false;
    sendRequest(true);
  } else if (needsClose && (!wantCloseRequested || retryDue)) {
    wantCloseRequested = true;
    wantOpenRequested  = false;
    openRequestStreakStart = 0;
    sendRequest(false);
  } else if (heartbeatDue && !wantOpenRequested && !wantCloseRequested) { // FIX: don't heartbeat over a pending request
    sendCode(heartbeatCode());
  }

  if (heartbeatDue) lastHeartbeat = now;

  if (wantOpenRequested && openRequestStreakStart != 0 &&
      (now - openRequestStreakStart >= OPEN_REQUEST_TIMEOUT_MS)) {
    Serial.println("⏱️  No response from motor board for 60s while requesting OPEN — keeping valve CLOSED for safety");
    closeValveLocal();
    wantOpenRequested = false;
    openRequestStreakStart = 0; 
  }
}


void checkMotorSilence() {
  if (!valveOpen || !everReceivedCommand) return; 

  if (millis() - lastCommandReceivedAt >= MOTOR_SILENCE_TIMEOUT_MS) {
    Serial.println("⏱️  No response from motor board for 60s while valve OPEN — closing valve for safety (pump status unknown)");
    closeValveLocal();
    wantOpenRequested  = false;
    wantCloseRequested = false;
    openRequestStreakStart = 0;

  }
}


void checkValveRunLimit() {
  if (!valveOpen || valveOpenedAt == 0) return;

  if (millis() - valveOpenedAt >= VALVE_MAX_RUN_MS) {
    Serial.println("⏱️  Valve has run continuously for 30 minutes — closing for a 5 min cooldown");
    closeValveLocal();
    wantOpenRequested  = false;
    wantCloseRequested = false;
    openRequestStreakStart = 0;
  }
}


void onReceive(uint8_t *mac, uint8_t *data, uint8_t len) {
  if (len < 2 || rxHead >= 8) return;
  uint16_t signal = 0;
  memcpy(&signal, data, sizeof(uint16_t));
  rxQueue[rxHead++] = signal;
  rxAvailable = true;
}

void onSent(uint8_t *mac, uint8_t status) {}

void handleQueued() {
  if (!rxAvailable) return;

  noInterrupts();
  uint8_t count = rxHead;
  rxHead = 0;
  interrupts();

  for (uint8_t i = 0; i < count; i++) {
    handleCommand(rxQueue[i]);
  }
  rxAvailable = false;
}


void setup() {
  Serial.begin(115200);
  Serial.printf("\n🌱 Slave Node #%d booting...\n", DEVICE_ID);

  pinMode(EMPTY_SENSOR_PIN, INPUT_PULLUP);
  pinMode(FULL_SENSOR_PIN, INPUT_PULLUP);
  pinMode(VALVE_PIN, OUTPUT);
  digitalWrite(VALVE_PIN, LOW); 

  WiFi.mode(WIFI_STA);
  wifi_set_channel(1);

  if (esp_now_init() != 0) {
    Serial.println(F("❌ ESP-NOW init failed"));
    return;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_send_cb(onSent);
  esp_now_register_recv_cb(onReceive);
  esp_now_add_peer(motorMac, ESP_NOW_ROLE_COMBO, 1, NULL, 0);

  candEmpty = readSensor(EMPTY_SENSOR_PIN);
  candFull  = readSensor(FULL_SENSOR_PIN);
  rawEmptyStable = candEmpty;
  rawFullStable  = candFull;
  candidateSince = millis();

  Serial.println(F("✅ Slave Node ready\n"));
}

void loop() {
  handleQueued();
  serviceBurst();
  updateSensors();
  evaluateAndRequest();
  checkMotorSilence();
  checkValveRunLimit(); 
  delay(50);
}
