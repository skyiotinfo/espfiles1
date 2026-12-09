#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}

#define VPIN LED_BUILTIN
static const uint8_t ESPNOW_CHANNEL = 1;
static const bool VALVE_ON = HIGH;
static const unsigned long READ_MS = 200UL;
static const unsigned long HOLD_LOW_MS    = 15000UL;
static const unsigned long HOLD_HIGH_MS   = 5000UL;
static const unsigned long HOLD_MIDDLE_MS = 2000UL;
static const unsigned long HOLD_UNKNOWN_MS = 3000UL;
static const unsigned long REPEAT_MS = 5000UL;
static const unsigned long COPY_GAP_MS = 250UL;
static const unsigned long VALVE_TIMEOUT_MS = 10UL * 60UL * 1000UL;
static const uint8_t COPIES = 3;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;

struct Tank {
  const char *id;
  uint8_t hsen, lsen, valve;
  uint8_t level;
  bool valveOn;
  bool lowSeen;
  unsigned long valveStart;
  uint8_t candidate;
  bool accepted;
  unsigned long since;
  uint8_t copiesLeft;
  unsigned long lastQueued;
};

Tank tanks[2] = {
  { "06", D1, D2, D8, 2, false, false, 0, 9, false, 0, 0, 0 },
  { "07", D6, D7, D5, 2, false, false, 0, 9, false, 0, 0, 0 }
};
char idA[3] = "02", idB[3] = "03";

void chooseIdsFromA0(){
  uint16_t sum = 0;
  for(uint8_t i = 0; i < 16; i++){ sum += analogRead(A0); delay(5); }
  uint16_t v = sum / 16;
  uint8_t first;
  if(v >= 750)      first = 6;
  else if(v >= 375) first = 7;
  else if(v >= 187) first = 2;
  else if(v >= 94)  first = 3;
  else if(v >= 47)  first = 4;
  else if(v >= 20)  first = 5;
  else              first = 2;
  snprintf(idA, sizeof(idA), "%02d", first);
  snprintf(idB, sizeof(idB), "%02d", first + 1);
  tanks[0].id = idA;
  tanks[1].id = idB;
  Serial.printf("A0 = %d -> tank ids %s and %s%s\n", v, idA, idB, v < 20 ? "  (A0 not connected, default)" : "");
}

const unsigned long HOLD_MS[4] = { HOLD_LOW_MS, HOLD_HIGH_MS, HOLD_MIDDLE_MS, HOLD_UNKNOWN_MS };

uint8_t broadcastAddress[] = {0xff,0xff,0xff,0xff,0xff,0xff};
unsigned long lastRead = 0, lastCopy = 0, lastBlink = 0;

void setValve(Tank &t, bool on){
  if(on == t.valveOn) return;
  t.valveOn = on;
  digitalWrite(t.valve, on ? VALVE_ON : !VALVE_ON);
  if(on) t.valveStart = millis();
  t.copiesLeft = COPIES;
  Serial.printf("Tank %s valve %s\n", t.id, on ? "ON" : "OFF");
}

uint8_t readLevel(const Tank &t){
  uint8_t h = digitalRead(t.hsen), l = digitalRead(t.lsen);
  if(h == 0 && l == 1) return 1;
  if(h == 1 && l == 0) return 0;
  if(h == 1 && l == 1) return 2;
  return 3;
}

void accept(Tank &t, uint8_t r){
  if(r == 3){
    setValve(t, false);
    t.lowSeen = false;
    return;
  }
  if(r != t.level) t.copiesLeft = COPIES;
  t.level = r;
  if(r == 1){ setValve(t, false); t.lowSeen = false; }
  else if(r == 0){
    if(!t.lowSeen){ t.lowSeen = true; setValve(t, true); }
  }else{ t.lowSeen = false; }
}

void readSensors(){
  unsigned long now = millis();
  for(uint8_t i = 0; i < 2; i++){
    Tank &t = tanks[i];
    uint8_t r = readLevel(t);
    if(r != t.candidate){
      t.candidate = r;
      t.since = now;
      t.accepted = false;
    }else if(!t.accepted && now - t.since >= HOLD_MS[r]){
      t.accepted = true;
      accept(t, r);
    }
  }
}

void sendPacket(Tank &t){
  char msg[13];
  snprintf(msg, sizeof(msg), "1022%s%s%s00", t.id,
           t.level == 0 ? "00" : t.level == 1 ? "11" : "22", t.valveOn ? "11" : "00");
  esp_now_send(broadcastAddress, (uint8_t *)msg, 12);
  Serial.print("TX ");
  Serial.println(msg);
}

void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  for(uint8_t i = 0; i < 2; i++){
    Tank &t = tanks[i];
    if(t.valveOn || t.level == 0 || t.candidate == 0 || t.copiesLeft) return;
  }
  Serial.println("Scheduled restart: valves are off");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  chooseIdsFromA0();
  pinMode(VPIN, OUTPUT);
  for(uint8_t i = 0; i < 2; i++){
    digitalWrite(tanks[i].valve, !VALVE_ON);
    pinMode(tanks[i].valve, OUTPUT);
    pinMode(tanks[i].hsen, INPUT_PULLUP);
    pinMode(tanks[i].lsen, INPUT_PULLUP);
    tanks[i].copiesLeft = COPIES;
  }
  digitalWrite(VPIN, LOW);

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setOutputPower(20.5);
  WiFi.setPhyMode(WIFI_PHY_MODE_11N);
  WiFi.setSleepMode(WIFI_MODEM_SLEEP);
  wifi_set_channel(ESPNOW_CHANNEL);

  if(esp_now_init() != 0){
    Serial.println("ESP-NOW init failed, restarting");
    delay(2000);
    ESP.restart();
  }
  esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
  esp_now_add_peer(broadcastAddress, ESP_NOW_ROLE_SLAVE, ESPNOW_CHANNEL, NULL, 0);
}

void loop(){
  checkScheduledRestart();
  unsigned long now = millis();

  if(now - lastRead >= READ_MS){
    lastRead = now;
    readSensors();
  }
  if(now - lastBlink >= 1000UL){ lastBlink = now; digitalWrite(VPIN, !digitalRead(VPIN)); }

  for(uint8_t i = 0; i < 2; i++){
    Tank &t = tanks[i];
    if(t.valveOn && now - t.valveStart >= VALVE_TIMEOUT_MS){
      Serial.printf("Tank %s: 10-minute valve limit\n", t.id);
      setValve(t, false);
    }
    if(now - t.lastQueued >= REPEAT_MS){ t.lastQueued = now; t.copiesLeft = COPIES; }
  }

  if(now - lastCopy >= COPY_GAP_MS){
    for(uint8_t i = 0; i < 2; i++){
      if(tanks[i].copiesLeft){
        tanks[i].copiesLeft--;
        sendPacket(tanks[i]);
        lastCopy = now;
        break;
      }
    }
  }
  yield();
}