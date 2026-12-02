#include <SoftwareSerial.h>
#define RELAY_ACTIVE_HIGH   1        

#define PIN_D1   D6
#define PIN_D2   D7
#define PIN_D7   D8

#define SERIAL_RX_PIN  D1
#define SERIAL_TX_PIN  D2
#define SERIAL_BAUD    9600

#define STATUS_INTERVAL_MS     3000UL
#define WATCHDOG_TIMEOUT_MS    60000UL   
#define LINE_MAX_LEN           64

SoftwareSerial linkSerial(SERIAL_RX_PIN, SERIAL_TX_PIN); // RX, TX

struct RelayCh {
  uint8_t pin;
  bool    state;      
};

RelayCh relays[3] = {
  { PIN_D1, false },
  { PIN_D2, false },
  { PIN_D7, false },
};

uint16_t heartbeatCounter   = 0;
unsigned long lastStatusMs  = 0;
unsigned long lastRxMs      = 0;

String   rxLine;
bool     rxOverflow = false;


void relayWrite(RelayCh &ch, bool on) {
  ch.state = on;
#if RELAY_ACTIVE_HIGH
  digitalWrite(ch.pin, on ? HIGH : LOW);
#else
  digitalWrite(ch.pin, on ? LOW : HIGH);
#endif
}

int relayIndexForPinId(int pinId) {
  if (pinId >= 1 && pinId <= 3) return pinId - 1;
  return -1;
}

uint8_t xorChecksum(const String &s) {
  uint8_t c = 0;
  for (size_t i = 0; i < s.length(); i++) c ^= (uint8_t)s[i];
  return c;
}

void sendFrame(const String &payload) {
  char cks[3];
  snprintf(cks, sizeof(cks), "%02X", xorChecksum(payload));
  linkSerial.print(payload);
  linkSerial.print('*');
  linkSerial.print(cks);
  linkSerial.print('\n');
}

void sendAck(int pinId, bool state, unsigned long seq) {
  String p = "ACK,";
  p += pinId; p += ",";
  p += (state ? "1" : "0"); p += ",";
  p += seq;
  sendFrame(p);
}

void sendStatus() {
  String p = "STA,";
  p += (relays[0].state ? "1" : "0"); p += ",";
  p += (relays[1].state ? "1" : "0"); p += ",";
  p += (relays[2].state ? "1" : "0"); p += ",";
  p += heartbeatCounter;
  sendFrame(p);
  heartbeatCounter++;
}

bool handleLine(const String &line) {
  int starIdx = line.lastIndexOf('*');
  if (starIdx < 0 || starIdx + 3 > (int)line.length()) return false;

  String payload  = line.substring(0, starIdx);
  String cksumHex  = line.substring(starIdx + 1);
  cksumHex.trim();

  uint8_t expected = (uint8_t)strtoul(cksumHex.c_str(), nullptr, 16);
  if (xorChecksum(payload) != expected) {
    Serial.println(F("[LINK] Checksum mismatch - dropping frame"));
    return false;
  }

  if (!payload.startsWith("SET,")) return false;

  int p1 = payload.indexOf(',', 4);
  int p2 = (p1 > 0) ? payload.indexOf(',', p1 + 1) : -1;
  if (p1 < 0 || p2 < 0) return false;

  int pinId       = payload.substring(4, p1).toInt();
  int stateVal    = payload.substring(p1 + 1, p2).toInt();
  unsigned long seq = payload.substring(p2 + 1).toInt();

  int idx = relayIndexForPinId(pinId);
  if (idx < 0) {
    Serial.printf("[LINK] Unknown pin_id %d\n", pinId);
    return false;
  }

  bool desired = (stateVal == 1);
  relayWrite(relays[idx], desired);
  Serial.printf("[RELAY] pin_id=%d -> %s (seq=%lu)\n", pinId, desired ? "ON" : "OFF", seq);

  sendAck(pinId, desired, seq);
  return true;
}

void allRelaysOff(const char *reason) {
  for (int i = 0; i < 3; i++) relayWrite(relays[i], false);
  Serial.print(F("[SAFETY] All relays OFF - "));
  Serial.println(reason);
}


void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n=== Motor Board (relay slave) ==="));

  pinMode(PIN_D1, OUTPUT);
  pinMode(PIN_D2, OUTPUT);
  pinMode(PIN_D7, OUTPUT);
  for (int i = 0; i < 3; i++) relayWrite(relays[i], false); 

  linkSerial.begin(SERIAL_BAUD);
  rxLine.reserve(LINE_MAX_LEN);

  lastRxMs = millis();
  Serial.println(F("[BOOT] Ready, waiting for link commands"));
}

void loop() {
  while (linkSerial.available()) {
    char c = (char)linkSerial.read();

    if (c == '\r') continue;

    if (c == '\n') {
      if (!rxOverflow && rxLine.length() > 0) {
        if (handleLine(rxLine)) {
          lastRxMs = millis();
        }
      }
      rxLine = "";
      rxOverflow = false;
      continue;
    }

    if (rxLine.length() >= LINE_MAX_LEN - 1) {
      rxOverflow = true;   
      continue;
    }
    rxLine += c;
  }

  unsigned long now = millis();
  if (now - lastStatusMs >= STATUS_INTERVAL_MS) {
    lastStatusMs = now;
    sendStatus();
  }

  if (now - lastRxMs >= WATCHDOG_TIMEOUT_MS) {
    if (relays[0].state || relays[1].state || relays[2].state) {
      allRelaysOff("no valid command from master board");
    }
    lastRxMs = now; 
  }
}
