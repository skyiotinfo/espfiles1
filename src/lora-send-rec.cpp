#include <SPI.h>
#include <LoRa.h>

// ESP-12F to SX1278 pin mapping
#define LORA_NSS   15
#define LORA_RST   16
#define LORA_DIO0  2
#define RELAY_GPIO 9

// Long-range 433 MHz radio parameters (must match across nodes)
static const long LORA_FREQ = 433E6;
static const int  LORA_SF   = 11;     // Spreading factor 7..12 (higher = longer range, slower airtime)
static const long LORA_BW   = 125E3;  // 125 kHz bandwidth improves receiver sensitivity
static const int  LORA_CR   = 8;      // Coding rate denominator 5..8 (4/8 error correction)
static const int  LORA_TX_PWR = 20;   // dBm (check local 433 MHz EIRP limits)
static const uint8_t LORA_SYNC = 0x12;

// 10-digit message format: [2-digit Node ID][8-digit counter] = 10 digits total
static const uint8_t NODE_ID_DIGITS = 2;
static const uint8_t PAYLOAD_LEN = 10;
static const unsigned long TX_INTERVAL_MS = 10000UL;

unsigned long lastTxMillis = 0;
uint32_t msgCounter = 0;

String tx_data[10];
String rx_data[10];



String config_data() {
  
}

bool isAllDigits(const String& str) {
  if (str.length() != PAYLOAD_LEN) {
    return false;
  }
  for (size_t i = 0; i < str.length(); i++) {
    if (!isDigit(str.charAt(i))) {
      return false;
    }
  }
  return true;
}

void handleReceivedPacket(const String& rawPayload) {
  String cleaned = rawPayload;
  cleaned.trim();

  if (!isAllDigits(cleaned)) {
    Serial.print("Ignored invalid payload (expected 10 digits): ");
    Serial.println(cleaned);
    return;
  }

  String nodeIdStr = cleaned.substring(0, NODE_ID_DIGITS);
  String dataStr   = cleaned.substring(NODE_ID_DIGITS);
  int parsedNodeId = nodeIdStr.toInt();

  digitalWrite(RELAY_GPIO, HIGH);

  Serial.print("RX Valid | Raw: ");
  Serial.print(cleaned);
  Serial.print(" | Node ID: ");
  Serial.print(parsedNodeId);
  Serial.print(" | Data: ");
  Serial.print(dataStr);
  Serial.print(" | RSSI: ");
  Serial.print(LoRa.packetRssi());
  Serial.print(" dBm | SNR: ");
  Serial.print(LoRa.packetSnr());
  Serial.println(" | GPIO 9 -> HIGH");
}

void sendLoRaPacket() {
  String packet = "01"

  LoRa.beginPacket();
  LoRa.print(packet);
  LoRa.endPacket();  // Blocking TX; returns radio ready for RX

  Serial.print("TX Sent: ");
  Serial.println(packet);
}

void setup() {
  Serial.begin(115200);
  while (!Serial) {
    delay(10);
  }

  pinMode(RELAY_GPIO, OUTPUT);
  digitalWrite(RELAY_GPIO, LOW);

  LoRa.setPins(LORA_NSS, LORA_RST, LORA_DIO0);

  if (!LoRa.begin(LORA_FREQ)) {
    Serial.println("LoRa init failed. Check 3.3V power, SPI wiring, and NSS/RST/DIO0 pins.");
    while (true) {
      delay(1000);
    }
  }

  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setTxPower(LORA_TX_PWR, PA_OUTPUT_PA_BOOST_PIN);
  LoRa.setSyncWord(LORA_SYNC);
  LoRa.enableCrc();

  Serial.println("ESP-12F 433 MHz LoRa TX/RX ready.");
}

void loop() {
  unsigned long now = millis();

  // 1. Transmit 10-digit string every 10 seconds
  if (now - lastTxMillis >= TX_INTERVAL_MS) {
    lastTxMillis = now;
    sendLoRaPacket();
  }

  // 2. Continuously poll for incoming LoRa packets
  int packetSize = LoRa.parsePacket();
  if (packetSize > 0) {
    String incoming = "";
    incoming.reserve(packetSize);
    while (LoRa.available()) {
      incoming += static_cast<char>(LoRa.read());
    }
    handleReceivedPacket(incoming);
  }

  yield();
}