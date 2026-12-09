#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <LoRa.h>
#include <SPI.h>
#include <string.h>

#define ss 15
#define rst 16
#define dio0 -1

static const long LORA_FREQ = 433E6;
static const uint8_t LORA_SF = 11;
static const long LORA_BW = 125E3;
static const uint8_t LORA_CR = 8;
static const uint8_t LORA_SYNC = 0x12;
static const uint8_t LORA_TX_PWR = 20;

static const uint8_t MAX_NODES = 8;

static const bool ACCEPT_DIRECT_TANK = true;

static const unsigned long BURST_MS = 2000UL;
static const uint8_t BURST_MIN = 1;
static const uint8_t BURST_MAX = 2;
static const unsigned long GAP_MIN_MS = 50UL;
static const unsigned long GAP_MAX_MS = 250UL;

static const unsigned long SEND_INTERVAL_MS = 10000UL;
static const unsigned long QUIET_MS = 1500UL;
static const unsigned long MAX_WAIT_MS = 5000UL;
static const unsigned long DATA_MAX_AGE_MS = 20000UL;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;

struct Relay {
  bool hasData;
  char level[3];
  char ctl;
  unsigned long rxAt;
  char lastKey[4];
  unsigned long lastQueued;
  unsigned long queuedAt;
  bool pending;
  bool urgent;
};
Relay nodes[MAX_NODES];
unsigned long lastLoraRx = 0;

int8_t burstNode = -1;
unsigned long burstStart = 0;
unsigned long nextTxAt = 0;
uint8_t burstLeft = 0;
uint8_t nextTurn = 0;

void receiveLora(){
  uint8_t size = LoRa.parsePacket();
  if(size == 0) return;
  char p[11] = {};
  uint8_t n = 0;
  while(LoRa.available()){
    char c = (char)LoRa.read();
    if(n < 10) p[n++] = c;
  }
  if(size != 10 || n != 10) return;
  if(strncmp(p, "1022", 4) != 0) return;
  lastLoraRx = millis();
  if(p[4] != '0') return;
  if(p[5] < '1' || p[5] > '0' + MAX_NODES) return;
  if(p[6] != p[7] || p[6] < '0' || p[6] > '2') return;
  if(p[8] != '0' && p[8] != '1') return;
  bool fromReflector1 = (p[9] == '1');
  bool fromTank = (p[9] == '0');
  if(!(fromReflector1 || (ACCEPT_DIRECT_TANK && fromTank))) return;

  uint8_t i = p[5] - '1';
  Relay &r = nodes[i];
  r.level[0] = p[6];
  r.level[1] = p[7];
  r.level[2] = '\0';
  r.ctl = p[8];
  r.rxAt = millis();
  r.hasData = true;
  Serial.print("LoRa RX ");
  Serial.print(p);
  Serial.print("  RSSI ");
  Serial.println(LoRa.packetRssi());
}

void queueRelay(){
  unsigned long now = millis();
  for(uint8_t i = 0; i < MAX_NODES; i++){
    Relay &r = nodes[i];
    if(!r.hasData) continue;
    char key[4] = { r.level[0], r.level[1], r.ctl, '\0' };
    bool changed = strcmp(key, r.lastKey) != 0;
    if(!changed && now - r.lastQueued < SEND_INTERVAL_MS) continue;
    strcpy(r.lastKey, key);
    r.lastQueued = now;
    if(!r.pending) r.queuedAt = now;
    r.pending = true;
    if(changed) r.urgent = true;
    r.hasData = false;
  }
}

void startBurst(){
  if(burstNode >= 0) return;
  unsigned long now = millis();
  for(uint8_t pass = 0; pass < 2; pass++){
    for(uint8_t k = 0; k < MAX_NODES; k++){
      uint8_t i = (nextTurn + k) % MAX_NODES;
      Relay &r = nodes[i];
      if(!r.pending) continue;
      if(pass == 0 && !r.urgent) continue;
      if(now - lastLoraRx < QUIET_MS && now - r.queuedAt < MAX_WAIT_MS) continue;

      burstNode = (int8_t)i;
      burstStart = now;
      burstLeft = (uint8_t)random(BURST_MIN, BURST_MAX + 1);
      nextTxAt = now;
      r.pending = false;
      r.urgent = false;
      nextTurn = (i + 1) % MAX_NODES;
      Serial.printf("Burst start: node %d, %d packets\n", i + 1, burstLeft);
      return;
    }
  }
}

void serviceBurst(){
  if(burstNode < 0) return;
  unsigned long now = millis();
  Relay &r = nodes[burstNode];

  if(burstLeft == 0 || now - burstStart >= BURST_MS){
    Serial.printf("Burst end: node %d\n", burstNode + 1);
    burstNode = -1;
    return;
  }
  if(now - r.rxAt > DATA_MAX_AGE_MS){
    Serial.printf("Node %d data too old, dropped\n", burstNode + 1);
    burstNode = -1;
    return;
  }
  if((long)(now - nextTxAt) < 0) return;

  char out[11];
  snprintf(out, sizeof(out), "1022%02d%s%c2", burstNode + 1, r.level, r.ctl);

  if(!LoRa.beginPacket()){
    nextTxAt = now + 100UL;
    return;
  }
  LoRa.print(out);
  if(LoRa.endPacket()){
    burstLeft--;
    Serial.print("LoRa TX ");
    Serial.println(out);
  }
  nextTxAt = millis() + random(GAP_MIN_MS, GAP_MAX_MS + 1);
}

void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  if(burstNode >= 0) return;
  for(uint8_t i = 0; i < MAX_NODES; i++){
    if(nodes[i].pending || nodes[i].hasData) return;
  }
  if(millis() - lastLoraRx < 15000UL) return;
  Serial.println("Scheduled restart: repeater idle");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  delay(500);
  randomSeed(ESP.getChipId() ^ micros());
  WiFi.mode(WIFI_OFF);

  LoRa.setPins(ss, rst, dio0);
  while(!LoRa.begin(LORA_FREQ)){
    Serial.println("Waiting for LoRa radio...");
    delay(500);
  }
  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setTxPower(LORA_TX_PWR, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.setSyncWord(LORA_SYNC);
  LoRa.enableCrc();

  Serial.println("Reflector 2 (LoRa repeater) ready");
}

void loop(){
  checkScheduledRestart();
  receiveLora();
  queueRelay();
  startBurst();
  serviceBurst();
  yield();
}