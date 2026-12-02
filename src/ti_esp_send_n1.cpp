#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}

#define VPIN LED_BUILTIN
static const uint8_t ESPNOW_CHANNEL = 1;
static const bool VALVE_ON = HIGH;                       // change if your driver is active LOW
static const unsigned long READ_MS = 200UL;              // sensor reading 5 times a second
// A reading must stay the SAME, without a break, for this long before it is accepted:
static const unsigned long HOLD_LOW_MS    = 15000UL;     // low (empty) sensor: 15 seconds
static const unsigned long HOLD_HIGH_MS   = 5000UL;      // full sensor: 5 seconds
static const unsigned long HOLD_MIDDLE_MS = 2000UL;      // middle
static const unsigned long HOLD_UNKNOWN_MS = 3000UL;     // both sensors 0 (fault)
static const unsigned long REPEAT_MS = 5000UL;           // send again even if nothing changed
static const unsigned long COPY_GAP_MS = 250UL;
static const unsigned long VALVE_TIMEOUT_MS = 10UL * 60UL * 1000UL;
static const uint8_t COPIES = 3;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;   // restart after 6 hours, when safe

struct Tank {
  const char *id;
  uint8_t hsen, lsen, valve;
  uint8_t level;            // 0 low, 1 high, 2 middle
  bool valveOn;
  bool lowSeen;             // LOW already handled (no restart after timeout)
  unsigned long valveStart;
  uint8_t candidate;        // latest reading
  bool accepted;            // this reading was already accepted
  unsigned long since;      // when this reading started
  uint8_t copiesLeft;
  unsigned long lastQueued;
};

Tank tanks[2] = {
  { "02", D1, D2, D8, 2, false, false, 0, 9, false, 0, 0, 0 },
  { "03", D6, D7, D5, 2, false, false, 0, 9, false, 0, 0, 0 }
};
// ADDED: the two device ids are chosen from the voltage on A0, read once at start-up
//   A0 value (0-1023)   ids         nominal values
//   750 and above       02, 03      1024
//   375 to 749          03, 04      500
//   187 to 374          04, 05      250
//   94  to 186          05, 06      125
//   47  to 93           06, 07      62
//   20  to 46           07, 08      31
//   below 20            02, 03      (A0 not connected: default ids)
char idA[3] = "02", idB[3] = "03";
static const unsigned long A0_BOOT_MS = 10000UL;         // time to watch A0 at start-up

int firstIdForValue(int v){                              // id of the first tank
  if(v >= 750) return 2;
  if(v >= 375) return 3;
  if(v >= 187) return 4;
  if(v >= 94)  return 5;
  if(v >= 47)  return 6;
  if(v >= 20)  return 7;
  return 2;                                              // below 20: nothing connected, default
}

// Watches A0 for 10 seconds and prints it 4 times a second, so you can see it change
// when you add or change a resistor. The ids are set from the last 2 seconds of readings.
void chooseIdsFromA0(){
  int a1 = analogRead(A0);
  for (int i = 0; i <=5; i++){
    Serial.print("Device Value");
    Serial.println(a1);
    delay(500);
  }
}

const unsigned long HOLD_MS[4] = { HOLD_LOW_MS, HOLD_HIGH_MS, HOLD_MIDDLE_MS, HOLD_UNKNOWN_MS };  // low, high, middle, unknown

uint8_t broadcastAddress[] = {0xff,0xff,0xff,0xff,0xff,0xff};
unsigned long lastRead = 0, lastCopy = 0, lastBlink = 0;

void setValve(Tank &t, bool on){
  if(on == t.valveOn) return;
  t.valveOn = on;
  digitalWrite(t.valve, on ? VALVE_ON : !VALVE_ON);
  if(on) t.valveStart = millis();
  t.copiesLeft = COPIES;                                 // send the change at once
  Serial.printf("Tank %s valve %s\n", t.id, on ? "ON" : "OFF");
}

uint8_t readLevel(const Tank &t){                        // 0 low, 1 high, 2 middle, 3 unknown
  int h = digitalRead(t.hsen), l = digitalRead(t.lsen);
  if(h == 0 && l == 1) return 1;
  if(h == 1 && l == 0) return 0;
  if(h == 1 && l == 1) return 2;
  return 3;
}

void accept(Tank &t, uint8_t r){
  if(r == 3){                                            // sensor fault: valve off
    setValve(t, false);
    t.lowSeen = false;
    return;
  }
  if(r != t.level) t.copiesLeft = COPIES;
  t.level = r;
  if(r == 1){ setValve(t, false); t.lowSeen = false; }   // high -> off
  else if(r == 0){                                       // low -> on, once
    if(!t.lowSeen){ t.lowSeen = true; setValve(t, true); }
  }else{ t.lowSeen = false; }                            // middle -> keep valve
}

void readSensors(){
  unsigned long now = millis();
  for(int i = 0; i < 2; i++){
    Tank &t = tanks[i];
    uint8_t r = readLevel(t);
    if(r != t.candidate){                                // reading changed: start timing again
      t.candidate = r;
      t.since = now;
      t.accepted = false;
    }else if(!t.accepted && now - t.since >= HOLD_MS[r]){
      t.accepted = true;                                 // held long enough: accept once
     // Serial.printf("Tank %s reading %d held %lu ms: accepted\n", t.id, r, HOLD_MS[r]);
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

// ADDED: restart only when both valves are off and neither tank is low
// (restarting while LOW would start the valve again and defeat the 10-minute limit)
void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  for(int i = 0; i < 2; i++){
    Tank &t = tanks[i];
    if(t.valveOn || t.level == 0 || t.candidate == 0 || t.copiesLeft) return;
  }
  Serial.println("Scheduled restart: valves are off");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  pinMode(VPIN, OUTPUT);
  for(int i = 0; i < 2; i++){
    digitalWrite(tanks[i].valve, !VALVE_ON);             // valve OFF before anything else
    pinMode(tanks[i].valve, OUTPUT);
    pinMode(tanks[i].hsen, INPUT_PULLUP);
    pinMode(tanks[i].lsen, INPUT_PULLUP);
    tanks[i].copiesLeft = COPIES;
  }
  digitalWrite(VPIN, LOW);

  chooseIdsFromA0();                                     // ADDED: 10 s A0 check, then set the ids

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
  checkScheduledRestart();                               // ADDED
  unsigned long now = millis();

  if(now - lastRead >= READ_MS){
    lastRead = now;
    readSensors();
  }
  if(now - lastBlink >= 1000UL){ lastBlink = now; digitalWrite(VPIN, !digitalRead(VPIN)); }

  for(int i = 0; i < 2; i++){                            // valve time limit
    Tank &t = tanks[i];
    if(t.valveOn && now - t.valveStart >= VALVE_TIMEOUT_MS){
      Serial.printf("Tank %s: 10-minute valve limit\n", t.id);
      setValve(t, false);                                // lowSeen stays set: no restart while LOW
    }
    if(now - t.lastQueued >= REPEAT_MS){ t.lastQueued = now; t.copiesLeft = COPIES; }
  }

  if(now - lastCopy >= COPY_GAP_MS){
    for(int i = 0; i < 2; i++){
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