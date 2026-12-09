#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
#include <user_interface.h>
}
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

static const uint8_t ESPNOW_CHANNEL = 1;
static const uint8_t MAX_NODES = 8;

static const unsigned long BURST_MS = 2000UL;
static const uint8_t BURST_MIN = 1;
static const uint8_t BURST_MAX = 2;
static const unsigned long GAP_MIN_MS = 50UL;
static const unsigned long GAP_MAX_MS = 250UL;

static const unsigned long SEND_INTERVAL_MS = 10000UL;
static const unsigned long QUIET_MS = 1500UL;
static const unsigned long MAX_WAIT_MS = 5000UL;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;
static const unsigned long CTL_TIMEOUT_MS = 10UL * 60UL * 1000UL;

typedef struct __attribute__((packed))
{
    int node_id;
    int sensor_state;
    int mt_state;
    int packet_type;
    int timeout;
    int sender_node_id;
} ESP_PACKET;

struct Inbox {
  volatile bool fresh;
  volatile uint8_t level;
  volatile int8_t textCtl;
};
Inbox inbox[MAX_NODES];

struct Tank {
  bool hasData;
  bool ctl;
  bool local;
  bool lowSeen;
  unsigned long ctlStart;
  char level[3];
  char lastKey[4];
  unsigned long lastQueued;
  unsigned long queuedAt;
  bool pending;
  bool urgent;
};
Tank tanks[MAX_NODES];
unsigned long lastLoraRx = 0;

int8_t burstNode = -1;
unsigned long burstStart = 0;
unsigned long nextTxAt = 0;
uint8_t burstLeft = 0;
uint8_t nextTurn = 0;

void onEspNow(uint8_t *mac, uint8_t *data, uint8_t len){
  int id = 0;
  uint8_t level = 0;
  int8_t ctl = -1;

  if(len == sizeof(ESP_PACKET)){
    ESP_PACKET p;
    memcpy(&p, data, sizeof(p));
    if(p.packet_type != 0 || p.sensor_state < 0 || p.sensor_state > 3) return;
    id = p.node_id;
    level = p.sensor_state;
  }else if(len == 12 || (len == 13 && data[12] == '\0')){
    const char *t = (const char *)data;
    if(strncmp(t, "1022", 4) != 0 || t[4] != '0') return;
    if(t[6] != t[7] || t[6] < '0' || t[6] > '2') return;
    if(t[8] != t[9] || (t[8] != '0' && t[8] != '1')) return;
    if(t[10] != '0' || t[11] != '0') return;
    id = t[5] - '0';
    level = t[6] - '0';
    ctl = t[8] - '0';
  }else if(len == 10 || (len == 11 && data[10] == '\0')){
    const char *t = (const char *)data;
    if(strncmp(t, "1022", 4) != 0 || t[4] != '0') return;
    if(t[6] != t[7] || t[6] < '0' || t[6] > '2') return;
    if((t[8] != '0' && t[8] != '1') || t[9] < '0' || t[9] > '9') return;
    id = t[5] - '0';
    level = t[6] - '0';
    ctl = t[8] - '0';
  }else{
    return;
  }
  if(id < 1 || id > MAX_NODES) return;

  inbox[id - 1].level = level;
  inbox[id - 1].textCtl = ctl;
  inbox[id - 1].fresh = true;
}

void processInbox(){
  for(uint8_t i = 0; i < MAX_NODES; i++){
    Tank &t = tanks[i];

    if(t.ctl && t.local && millis() - t.ctlStart >= CTL_TIMEOUT_MS){
      t.ctl = false;
      Serial.printf("Tank %d: CTL OFF, 10-minute timeout\n", i + 1);
    }

    if(!inbox[i].fresh) continue;
    noInterrupts();
    uint8_t level = inbox[i].level;
    int8_t textCtl = inbox[i].textCtl;
    inbox[i].fresh = false;
    interrupts();
    t.local = (textCtl < 0);

    if(textCtl >= 0){
      if(textCtl && !t.ctl) t.ctlStart = millis();
      t.ctl = textCtl;
    }else if(level == 1){
      t.ctl = false;
      t.lowSeen = false;
    }else if(level == 0){
      if(!t.lowSeen){
        t.lowSeen = true;
        t.ctl = true;
        t.ctlStart = millis();
      }
    }else if(level == 2){
      t.lowSeen = false;
    }else{
      t.ctl = false;
      t.lowSeen = false;
    }

    strcpy(t.level, level == 0 ? "00" : level == 1 ? "11" : "22");
    t.hasData = true;
  }
}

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
  if(p[9] != '0') return;
  uint8_t i = p[5] - '1';
  inbox[i].level = p[6] - '0';
  inbox[i].textCtl = p[8] - '0';
  inbox[i].fresh = true;
  Serial.print("LoRa RX ");
  Serial.print(p);
  Serial.print("  RSSI ");
  Serial.println(LoRa.packetRssi());
}

void queuePackets(){
  unsigned long now = millis();
  for(uint8_t i = 0; i < MAX_NODES; i++){
    Tank &t = tanks[i];
    if(!t.hasData) continue;
    char key[4] = { t.level[0], t.level[1], t.ctl ? '1' : '0', '\0' };
    bool changed = strcmp(key, t.lastKey) != 0;
    if(!changed && now - t.lastQueued < SEND_INTERVAL_MS) continue;
    strcpy(t.lastKey, key);
    t.lastQueued = now;
    if(!t.pending) t.queuedAt = now;
    t.pending = true;
    if(changed) t.urgent = true;
    t.hasData = false;
  }
}

void startBurst(){
  if(burstNode >= 0) return;
  unsigned long now = millis();
  for(uint8_t pass = 0; pass < 2; pass++){
    for(uint8_t k = 0; k < MAX_NODES; k++){
      uint8_t i = (nextTurn + k) % MAX_NODES;
      Tank &t = tanks[i];
      if(!t.pending) continue;
      if(pass == 0 && !t.urgent) continue;
      if(now - lastLoraRx < QUIET_MS && now - t.queuedAt < MAX_WAIT_MS) continue;

      burstNode = (int8_t)i;
      burstStart = now;
      burstLeft = (uint8_t)random(BURST_MIN, BURST_MAX + 1);
      nextTxAt = now;
      t.pending = false;
      t.urgent = false;
      nextTurn = (i + 1) % MAX_NODES;
      Serial.printf("Burst start: node %d, %d packets\n", i + 1, burstLeft);
      return;
    }
  }
}

void serviceBurst(){
  if(burstNode < 0) return;
  unsigned long now = millis();
  if(burstLeft == 0 || now - burstStart >= BURST_MS){
    Serial.printf("Burst end: node %d\n", burstNode + 1);
    burstNode = -1;
    return;
  }
  if((long)(now - nextTxAt) < 0) return;

  Tank &t = tanks[burstNode];
  char out[11];
  snprintf(out, sizeof(out), "1022%02d%s%c1", burstNode + 1, t.level, t.ctl ? '1' : '0');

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
    Tank &t = tanks[i];
    if(t.ctl || t.pending || t.hasData || inbox[i].fresh || strcmp(t.level, "00") == 0) return;
  }
  Serial.println("Scheduled restart: no tank active");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  delay(500);
  randomSeed(ESP.getChipId() ^ micros());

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

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  WiFi.setSleepMode(WIFI_NONE_SLEEP);
  wifi_set_channel(ESPNOW_CHANNEL);

  if(esp_now_init() != 0){
    Serial.println("ESP-NOW init failed, restarting");
    delay(2000);
    ESP.restart();
  }
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  esp_now_register_recv_cb(onEspNow);

  Serial.println("Reflector 1 (ESP-NOW + LoRa -> LoRa) ready");
}

void loop(){
  checkScheduledRestart();
  receiveLora();
  processInbox();
  queuePackets();
  startBurst();
  serviceBurst();
  yield();
}