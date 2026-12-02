#include <Arduino.h>
#include <LoRa.h>
#include <SPI.h>
#include <string.h>
#include <Wire.h>                 // ADDED: LCD
#include <LiquidCrystal_I2C.h>    // ADDED: LCD

#define ss 15
#define rst 16
#define dio0 -1                   // CHANGED: GPIO2 is now LCD SDA
const int MOTOR_PIN = D2;
static const size_t PACKET_LENGTH = 10;
static const uint8_t MAX_NODES = 8;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;   // ADDED: restart after 6 hours, when motor is off
static const uint8_t NODE_TIMEOUT_SECONDS = 20;   // CHANGED: for repeater (was 10)

static const long LORA_FREQ = 433E6;
static const int LORA_SF = 11;
static const long LORA_BW = 125E3;
static const int LORA_CR = 8;
static const uint8_t LORA_SYNC = 0x12;

struct NodeStatus {
  bool seen;
  uint8_t sensorState;
  bool controlState;
  uint8_t timeoutSeconds;
  unsigned long lastSeenMillis;
};

NodeStatus nodes[MAX_NODES] = {};
uint8_t ACTIVE_DEVICE = 0;
unsigned long lastDisplayTick = 0;

// ADDED: LCD and serial link
LiquidCrystal_I2C lcd(0x27, 16, 2);
static const unsigned long SEND_INTERVAL_MS = 10000UL;
char lastLcdLine[17] = "";
String lastStateKey = "";
unsigned long lastSendMillis = 0;

void updateDisplay(){
  char v[MAX_NODES];
  for(uint8_t i = 0; i < MAX_NODES; ++i){
    bool online = nodes[i].seen && nodes[i].timeoutSeconds > 0;
    v[i] = !online ? '-' : (nodes[i].sensorState == 22 ? '2' : (nodes[i].controlState ? '1' : '0'));   // CHANGED: middle level shows 2
  }
  char line[17];
  snprintf(line, sizeof(line), "%c %c %c %c%c %c%c %c %c",
           v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7],
           digitalRead(MOTOR_PIN) ? 'R' : 'S');
  if(strcmp(line, lastLcdLine) != 0){     // write only on change (no flicker)
    strcpy(lastLcdLine, line);
    lcd.setCursor(0, 1);
    lcd.print(line);
  }
}

// Sends two JSON lines on every state change, and again every 10 seconds
void sendSerialData(){
  String online = "", ctl = "", level = "";
  for(uint8_t i = 0; i < MAX_NODES; ++i){
    bool on = nodes[i].seen && nodes[i].timeoutSeconds > 0;
    online += on ? '1' : '0';
    ctl += (on && nodes[i].controlState) ? '1' : '0';
    if(!nodes[i].seen)                  level += "--";   // never heard
    else if(nodes[i].sensorState == 0)  level += "00";
    else                                level += String(nodes[i].sensorState);
  }
  bool motorOn = digitalRead(MOTOR_PIN) == HIGH;
  String key = online + ctl + level + (motorOn ? "1" : "0");
  if(key == lastStateKey && millis() - lastSendMillis < SEND_INTERVAL_MS) return;
  lastStateKey = key;
  lastSendMillis = millis();

  Serial.println(String("{\"device_id\":\"motor-1\",\"motor_on\":") +
                 (motorOn ? "true" : "false") +
                 ",\"active_devices\":" + String(ACTIVE_DEVICE) + "}");
  Serial.println(String("{\"device_id\":\"tank-pump-1\",\"online\":\"") + online +
                 "\",\"ctl\":\"" + ctl + "\",\"level\":\"" + level + "\"}");
}

void updateMotor(){
  ACTIVE_DEVICE = 0;
  for(uint8_t i = 0; i < MAX_NODES; ++i){
    if(nodes[i].seen &&
       nodes[i].timeoutSeconds > 0 &&
       nodes[i].controlState){
      ++ACTIVE_DEVICE;
    }
  }
  digitalWrite(MOTOR_PIN, ACTIVE_DEVICE > 0 ? HIGH : LOW);
}

void printNodeTable(){
  Serial.println("Node  State  CTL_PIN  Timeout(s)");
  for(uint8_t i = 0; i < MAX_NODES; ++i){
    Serial.print("  ");
    if(i + 1 < 10){
      Serial.print('0');
    }
    Serial.print(i + 1);
    Serial.print("    ");
    if(nodes[i].seen){
      uint8_t tens = nodes[i].sensorState / 10;
      uint8_t ones = nodes[i].sensorState % 10;
      Serial.print(static_cast<char>('0' + tens));
      Serial.print(static_cast<char>('0' + ones));
    }else{
      Serial.print("--");
    }
    Serial.print("    ");
    if(nodes[i].seen){
      Serial.print(nodes[i].controlState ? "HIGH" : "LOW");
    }else{
      Serial.print("--");
    }
    Serial.print("       ");
    Serial.println(nodes[i].timeoutSeconds);
  }
  Serial.print("ACTIVE_DEVICE: ");
  Serial.println(ACTIVE_DEVICE);
  Serial.print("MOTOR_PIN: ");
  Serial.println(ACTIVE_DEVICE > 0 ? "HIGH" : "LOW");
}

void serviceTimeouts(){
  unsigned long now = millis();
  bool timeoutChanged = false;
  for(uint8_t i = 0; i < MAX_NODES; ++i){
    if(nodes[i].seen){
      unsigned long elapsed = now - nodes[i].lastSeenMillis;
      uint8_t remaining = elapsed >= NODE_TIMEOUT_SECONDS * 1000UL
          ? 0
          : static_cast<uint8_t>(
                (NODE_TIMEOUT_SECONDS * 1000UL - elapsed + 999UL) / 1000UL);
      if(nodes[i].timeoutSeconds != remaining){
        nodes[i].timeoutSeconds = remaining;
        timeoutChanged = true;
      }
    }
  }

  if(timeoutChanged){
    updateMotor();
  }

  if(now - lastDisplayTick >= 1000UL){
    lastDisplayTick = now;
    printNodeTable();
  }
}

void receiveNodePacket(int packetSize){
  char packet[PACKET_LENGTH + 1] = {};
  size_t length = 0;
  bool tooLong = false;

  while(LoRa.available()){
    int value = LoRa.read();
    if(length < PACKET_LENGTH){
      packet[length++] = static_cast<char>(value);
    }else{
      tooLong = true;
    }
  }

  if(packetSize != PACKET_LENGTH || length != PACKET_LENGTH || tooLong){
    Serial.print("Ignoring packet with wrong length: ");
    Serial.println(packetSize);
    return;
  }

  bool validHeader = strncmp(packet, "1022", 4) == 0;
  bool validNodeId = packet[4] >= '0' && packet[4] <= '9' &&
                     packet[5] >= '0' && packet[5] <= '9';
  bool validSensorState =
      (packet[6] == '0' && packet[7] == '0') ||
      (packet[6] == '1' && packet[7] == '1') ||
      (packet[6] == '2' && packet[7] == '2');
  bool validControlState = packet[8] == '0' || packet[8] == '1';
  bool validTxData = packet[9] >= '0' && packet[9] <= '9';
  if(!validHeader || !validNodeId || !validSensorState ||
     !validControlState || !validTxData){
    Serial.print("Ignoring invalid packet: ");
    Serial.println(packet);
    return;
  }

  uint8_t nodeId = static_cast<uint8_t>((packet[4] - '0') * 10 +
                                        (packet[5] - '0'));
  if(nodeId == 0 || nodeId > MAX_NODES){
    Serial.print("Ignoring unsupported node ID: ");
    Serial.println(nodeId);
    return;
  }

  NodeStatus &node = nodes[nodeId - 1];
  node.seen = true;
  node.sensorState = static_cast<uint8_t>((packet[6] - '0') * 10 +
                                           (packet[7] - '0'));
  node.controlState = packet[8] == '1';
  node.timeoutSeconds = NODE_TIMEOUT_SECONDS;
  node.lastSeenMillis = millis();
  updateMotor();

  Serial.print("Received node ");
  Serial.print(nodeId);
  Serial.print(", sensor_state=");
  Serial.print(packet[6]);
  Serial.println(packet[7]);
  Serial.print("RSSI: ");
  Serial.println(LoRa.packetRssi());
  printNodeTable();
}

// ADDED: restart only while the motor is NOT running
void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  if(digitalRead(MOTOR_PIN) == HIGH || ACTIVE_DEVICE > 0) return;   // motor running: wait
  Serial.println("Scheduled restart: motor is off");
  delay(200);
  ESP.restart();
}

void setup(){
  Serial.begin(115200);
  delay(1000);
  LoRa.setPins(ss, rst, dio0);
  pinMode(MOTOR_PIN, OUTPUT);
  digitalWrite(MOTOR_PIN, LOW);
  lastDisplayTick = millis();

  Wire.begin(2, 0);            // ADDED: SDA = GPIO2 (D4), SCL = GPIO0 (D3)
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("SkyIoT Control");
  lcd.setCursor(0, 1);
  lcd.print("LoRa starting");

  while(!LoRa.begin(LORA_FREQ)){
    Serial.println("Waiting for LoRa radio...");
    delay(500);
  }

  LoRa.setSpreadingFactor(LORA_SF);
  LoRa.setSignalBandwidth(LORA_BW);
  LoRa.setCodingRate4(LORA_CR);
  LoRa.setSyncWord(LORA_SYNC);
  LoRa.enableCrc();

  Serial.println("LoRa receiver ready");

  lcd.clear();                 // ADDED
  lcd.setCursor(0, 0);
  lcd.print("C O M Bb Hh V MT");
}

void loop(){
  serviceTimeouts();
  checkScheduledRestart();   // ADDED
  updateDisplay();      // ADDED
  sendSerialData();     // ADDED

  int packetSize = LoRa.parsePacket();
  if(packetSize <= 0){
    return;
  }

  receiveNodePacket(packetSize);
}