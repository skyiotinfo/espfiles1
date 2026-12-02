#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <espnow.h>
extern "C" {
  #include "user_interface.h"
}

#define REFLECTOR "B"   // only used in the serial log; same code runs on A and B


// No MAC addresses: everything is broadcast.
uint8_t broadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// Loop protection: each forwarded packet carries 1 extra byte = hop count.
// Original packets from slaves/motor have 2 bytes (hop 0). A relay only
// forwards if hops < MAX_HOPS, so A<->B can never ping-pong.
const uint8_t MAX_HOPS = 2;   // 2 relays in the chain (B and A)

// Both relays only handle nodes 3 and 4 (the ones that need the extra hop).
const uint8_t NODE_ID_MIN = 3;
const uint8_t NODE_ID_MAX = 4;

// Duplicate suppression: when the two relays (and the slave / motor) hear each other, the
// same message used to be re-broadcast again and again (up to 4 extra copies). Now a relay
// forwards a given signal only ONCE within DEDUP_WINDOW_MS.
// 125 ms: long enough to drop the echo between the two relays (a few ms to ~100 ms), shorter
// than the 200 ms gap between the repeated copies sent by the slaves / motor board, so those
// repeats are still forwarded.
const unsigned long DEDUP_WINDOW_MS = 125UL;
const uint8_t       SEEN_SLOTS      = 8;
struct SeenEntry { uint16_t code; unsigned long at; bool used; };
SeenEntry seenTable[SEEN_SLOTS];
uint8_t   seenNext = 0;

bool alreadyForwarded(uint16_t code) {
  unsigned long now = millis();
  for (uint8_t i = 0; i < SEEN_SLOTS; i++) {
    if (seenTable[i].used && seenTable[i].code == code &&
        (now - seenTable[i].at) < DEDUP_WINDOW_MS) return true;
  }
  return false;
}

void markForwarded(uint16_t code) {
  seenTable[seenNext] = { code, millis(), true };
  seenNext = (seenNext + 1) % SEEN_SLOTS;
}

volatile uint16_t rxQueue[16];
volatile uint8_t  rxHopsQ[16];
volatile uint8_t  rxHead = 0;
volatile bool     rxAvailable = false;

unsigned long forwardedToMotor = 0;
unsigned long forwardedToSlave = 0;


void forward(uint16_t code, uint8_t hops);
void handleIncoming(uint16_t code, uint8_t hops);
void printStatus();


void forward(uint16_t code, uint8_t hops) {
  uint8_t pkt[3];
  memcpy(pkt, &code, 2);
  pkt[2] = hops + 1;
  esp_now_send(broadcastMac, pkt, sizeof(pkt));
}

void handleIncoming(uint16_t code, uint8_t hops) {
  uint8_t header = code / 1000;
  uint8_t id     = (code / 100) % 10;

  if (hops >= MAX_HOPS) return;                       // already relayed enough
  if (id < NODE_ID_MIN || id > NODE_ID_MAX) return;   // not our nodes

  if (header != 2 && header != 3) return;
  if (alreadyForwarded(code)) return;   // already relayed this one a moment ago
  markForwarded(code);

  if (header == 2) {
    forward(code, hops);
    forwardedToMotor++;
    Serial.printf("🔁 Slave -> Motor : forwarding signal %04d (hop %d)\n", code, hops + 1);
  } else if (header == 3) {
    forward(code, hops);
    forwardedToSlave++;
    Serial.printf("🔁 Motor -> Node %d : forwarding signal %04d (hop %d)\n", id, code, hops + 1);
  }
}


void onReceive(uint8_t *mac, uint8_t *data, uint8_t len) {
  if (len < 2 || rxHead >= 16) return;
  uint16_t signal = 0;
  memcpy(&signal, data, sizeof(uint16_t));
  rxHopsQ[rxHead]   = (len >= 3) ? data[2] : 0;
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
    handleIncoming(rxQueue[i], rxHopsQ[i]);
  }
  rxAvailable = false;
}

void printStatus() {
  static unsigned long last = 0;
  if (millis() - last < 10000) return;
  last = millis();

  Serial.println(F("\n──────────────────────────────────────"));
  Serial.printf("🔁 Relay [%s] stats — to motor: %lu | to slaves: %lu (nodes %d-%d)\n",
                REFLECTOR, forwardedToMotor, forwardedToSlave, NODE_ID_MIN, NODE_ID_MAX);
  Serial.println(F("──────────────────────────────────────\n"));
}


void setup() {
  Serial.begin(115200);
  Serial.printf("\n🌱 Relay Node [%s] booting...\n", REFLECTOR);

  WiFi.mode(WIFI_STA);
  wifi_set_channel(1); 

  if (esp_now_init() != 0) {
    Serial.println(F("❌ ESP-NOW init failed"));
    return;
  }


#ifdef ESP_NOW_ROLE_COMBO
  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
#else
  esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
#endif

  esp_now_register_send_cb(onSent);
  esp_now_register_recv_cb(onReceive);

  esp_now_add_peer(broadcastMac, ESP_NOW_ROLE_COMBO, 1, NULL, 0);

  Serial.println(F("✅ Relay Node ready\n"));
}

void loop() {
  handleQueued();
  printStatus();
  delay(50);
}
