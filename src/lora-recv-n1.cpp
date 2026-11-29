#include <Arduino.h>
#include <LoRa.h>
#include <SPI.h>
#include <string.h>

#define ss 15
#define rst 16
#define dio0 2
const int MOTOR_PIN = D1;

static const long LORA_FREQ = 433E6;
static const int LORA_SF = 11;
static const long LORA_BW = 125E3;
static const int LORA_CR = 8;
static const uint8_t LORA_SYNC = 0x12;

void setup(){
  Serial.begin(115200);
  delay(1000);
  LoRa.setPins(ss, rst, dio0);
  pinMode(MOTOR_PIN, OUTPUT);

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
}

void loop(){
  int packetSize = LoRa.parsePacket();
  if(packetSize <= 0){
    return;
  }

  char packet[9] = {};
  size_t length = 0;
  bool tooLong = false;
  while(LoRa.available()){
    int value = LoRa.read();
    if(length < 8){
      packet[length++] = static_cast<char>(value);
    }else{
      tooLong = true;
    }
  }

  if(packetSize != 8 || length != 8 || tooLong){
    Serial.print("Ignoring packet with wrong length: ");
    Serial.println(packetSize);
    return;
  }

  bool validHeader = strncmp(packet, "102201", 6) == 0;
  bool validState =
      (packet[6] == '0' && packet[7] == '0') ||
      (packet[6] == '1' && packet[7] == '1') ||
      (packet[6] == '2' && packet[7] == '2');
  if(!validHeader || !validState){
    Serial.print("Ignoring invalid packet: ");
    Serial.println(packet);
    return;
  }

  Serial.print("Received: ");
  Serial.print(packet);
  Serial.print("  State: ");
  Serial.print(packet[6]);
  Serial.println(packet[7]);
  Serial.print("RSSI: ");
  Serial.println(LoRa.packetRssi());
}
