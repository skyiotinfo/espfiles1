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
#define dio0 -1          // not used

// LoRa settings: must be the same as the motor board
static const long LORA_FREQ = 433E6;
static const int LORA_SF = 11;
static const long LORA_BW = 125E3;
static const int LORA_CR = 8;
static const uint8_t LORA_SYNC = 0x12;
static const int LORA_TX_PWR = 20;               // check local 433 MHz limits

static const uint8_t ESPNOW_CHANNEL = 1;         // same channel as tank
static const int MAX_NODES = 8;
static const uint8_t COPIES = 2;                 // LoRa copies each time
static const unsigned long COPY_GAP_MS = 300UL;
static const unsigned long SEND_INTERVAL_MS = 10000UL;  // when nothing changes
static const unsigned long QUIET_MS = 2000UL;      // let a LoRa tank finish its burst
static const unsigned long MAX_WAIT_MS = 15000UL;  // send anyway after this
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;   // ADDED: restart after 6 hours, when idle
static const unsigned long CTL_TIMEOUT_MS = 10UL * 60UL * 1000UL;

// Must be exactly the same as in the tank code
typedef struct __attribute__((packed))
{
    int node_id;
    int sensor_state;     // 0 = low, 1 = high, 2 = middle, 3 = unknown
    int mt_state;
    int packet_type;
    int timeout;
    int sender_node_id;
} ESP_PACKET;

// Written by the ESP-NOW receive function
struct Inbox {
  volatile bool fresh;
  volatile uint8_t level;    // 0, 1, 2, 3
  volatile int8_t textCtl;   // 0/1 from text packet, -1 = decide here
};
Inbox inbox[MAX_NODES];

struct Tank {
  bool hasData;              // new data not yet sent by LoRa
  bool ctl;
  bool local;                // control decided here (structure packets only)
  bool lowSeen;
  unsigned long ctlStart;
  char level[3];
  char lastKey[4];           // level + CTL last queued
  unsigned long lastQueued;
  unsigned long queuedAt;
  uint8_t copiesLeft;
};
Tank tanks[MAX_NODES];
unsigned long lastSent = 0;
unsigned long lastLoraRx = 0;

// ---------- ESP-NOW receive: only store the data here ----------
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
    if(t[8] != t[9] || (t[8] != '0' && t[8] != '1')) return;   // valve 00 or 11
    if(t[10] != '0' || t[11] != '0') return;                   // not a repeated packet
    id = t[5] - '0';
    level = t[6] - '0';
    ctl = t[8] - '0';
  }else if(len == 10 || (len == 11 && data[10] == '\0')){
    const char *t = (const char *)data;
    if(strncmp(t, "1022", 4) != 0 || t[4] != '0') return;
    if(t[6] != t[7] || t[6] < '0' || t[6] > '2') return;
    if((t[8] != '0' && t[8] != '1') || t[9] < '0' || t[9] > '9') return;
    id = t[5] - '0';
    level = t[6] - '0';       // "00"->0, "11"->1, "22"->2
    ctl = t[8] - '0';
  }else{
    return;
  }
  if(id < 1 || id > MAX_NODES) return;

  inbox[id - 1].level = level;
  inbox[id - 1].textCtl = ctl;
  inbox[id - 1].fresh = true;
}

// Same motor-control rule as your LoRa tank code
void processInbox(){
  for(int i = 0; i < MAX_NODES; i++){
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

    if(textCtl >= 0){                 // text packet already has CTL
      if(textCtl && !t.ctl) t.ctlStart = millis();
      t.ctl = textCtl;
    }else if(level == 1){             // HIGH -> OFF
      t.ctl = false;
      t.lowSeen = false;
    }else if(level == 0){             // LOW -> ON (once)
      if(!t.lowSeen){
        t.lowSeen = true;
        t.ctl = true;
        t.ctlStart = millis();
      }
    }else if(level == 2){             // MIDDLE -> keep CTL
      t.lowSeen = false;
    }else{                            // UNKNOWN (sensor fault) -> OFF
      t.ctl = false;
      t.lowSeen = false;
    }

    // motor board accepts only 00, 11, 22: unknown is sent as 22 with CTL 0
    strcpy(t.level, level == 0 ? "00" : level == 1 ? "11" : "22");
    t.hasData = true;
  }
}

// LoRa tank packets: 10 characters, last digit 0 = not yet repeated
void receiveLora(){
  int size = LoRa.parsePacket();
  if(size <= 0) return;
  char p[11] = {};
  int n = 0;
  while(LoRa.available()){
    char c = (char)LoRa.read();
    if(n < 10) p[n++] = c;
  }
  if(size != 10 || n != 10) return;
  if(strncmp(p, "1022", 4) != 0 || p[4] != '0') return;
  if(p[5] < '1' || p[5] > '0' + MAX_NODES) return;
  if(p[6] != p[7] || p[6] < '0' || p[6] > '2') return;
  if(p[8] != '0' && p[8] != '1') return;
  if(p[9] != '0') return;                         // already repeated
  int i = p[5] - '1';
  inbox[i].level = p[6] - '0';
  inbox[i].textCtl = p[8] - '0';
  inbox[i].fresh = true;
  lastLoraRx = millis();
  Serial.print("LoRa RX ");
  Serial.print(p);
  Serial.print("  RSSI ");
  Serial.println(LoRa.packetRssi());
}

// Queue at once on a change, otherwise every SEND_INTERVAL_MS.
// Nothing is queued if the tank stops sending.
void queuePackets(){
  for(int i = 0; i < MAX_NODES; i++){
    Tank &t = tanks[i];
    if(!t.hasData) continue;
    char key[4] = { t.level[0], t.level[1], t.ctl ? '1' : '0', '\0' };
    bool changed = strcmp(key, t.lastKey) != 0;
    if(!changed && millis() - t.lastQueued < SEND_INTERVAL_MS) continue;
    strcpy(t.lastKey, key);
    t.lastQueued = millis();
    t.copiesLeft = COPIES;
    t.queuedAt = millis();
    t.hasData = false;
  }
}

void sendPending(){
  if(millis() - lastSent < COPY_GAP_MS) return;

  static int next = 0;                           // take tanks in turn
  for(int k = 0; k < MAX_NODES; k++){
    int i = (next + k) % MAX_NODES;
    Tank &t = tanks[i];
    if(t.copiesLeft == 0) continue;
    if(millis() - lastLoraRx < QUIET_MS && millis() - t.queuedAt < MAX_WAIT_MS) continue;

    // build now, so an expired timeout is never sent as ON
    char out[11];
    snprintf(out, sizeof(out), "1022%02d%s%c1", i + 1, t.level, t.ctl ? '1' : '0');

    if(!LoRa.beginPacket()) return;
    LoRa.print(out);
    if(LoRa.endPacket()){
      t.copiesLeft--;
      Serial.print("LoRa TX ");
      Serial.println(out);
    }
    lastSent = millis();
    next = (i + 1) % MAX_NODES;
    return;
  }
}

// ADDED: restart only when no tank is asking for the motor, none is low, and nothing is waiting to be sent
void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  for(int i = 0; i < MAX_NODES; i++){
    Tank &t = tanks[i];
    if(t.ctl || t.copiesLeft || t.hasData || inbox[i].fresh || strcmp(t.level, "00") == 0) return;
  }
  Serial.println("Scheduled restart: no tank active");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  delay(500);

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
  WiFi.disconnect();                       // do not join any saved Wi-Fi
  WiFi.setSleepMode(WIFI_NONE_SLEEP);      // stay awake to receive
  wifi_set_channel(ESPNOW_CHANNEL);

  if(esp_now_init() != 0){
    Serial.println("ESP-NOW init failed, restarting");
    delay(2000);
    ESP.restart();
  }
  esp_now_set_self_role(ESP_NOW_ROLE_SLAVE);
  esp_now_register_recv_cb(onEspNow);

  Serial.println("ESP-NOW to LoRa reflector ready");
}

void loop(){
  checkScheduledRestart();   // ADDED
  receiveLora();
  processInbox();
  queuePackets();
  sendPending();
  yield();
}