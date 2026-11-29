#include <Arduino.h>
#include <LoRa.h>
#include <SPI.h>
#include <stdio.h>
#include <string.h>

#define ss D8
#define rst D0
#define dio0 D4
#define networkid "1022"
#define controllerid "00"
#define senderid "01"

const size_t maxCommandLength = 11;
char pendingCommand[maxCommandLength + 1] = {};
char serialCommand[maxCommandLength + 1] = {};
size_t serialCommandLength = 0;
bool commandPending = false;
bool discardingSerialCommand = false;

void readSerialCommand(){
  while(Serial.available()){
    char ch = static_cast<char>(Serial.read());
    if(ch == '\r'){
      continue;
    }
    if(ch == '\n'){
      if(!discardingSerialCommand && serialCommandLength > 0){
        serialCommand[serialCommandLength] = '\0';
        memcpy(pendingCommand, serialCommand, serialCommandLength + 1);
        commandPending = true;
        Serial.print("Queued command: ");
        Serial.println(pendingCommand);
      }
      serialCommandLength = 0;
      discardingSerialCommand = false;
      continue;
    }
    if(discardingSerialCommand){
      continue;
    }
    if(ch == ',' || ch < '!' || ch > '~' || serialCommandLength >= maxCommandLength){
      serialCommandLength = 0;
      discardingSerialCommand = true;
      Serial.println("Command rejected; enter 1-11 characters without commas.");
      continue;
    }
    serialCommand[serialCommandLength++] = ch;
  }
}

bool readSensorPacket(int packetSize, int &sequence, int &state){
  const size_t packetCapacity = 64;
  char packet[packetCapacity];
  size_t length = 0;
  bool tooLarge = packetSize >= packetCapacity;

  while(LoRa.available()){
    int value = LoRa.read();
    if(!tooLarge && length < packetCapacity - 1){
      packet[length++] = static_cast<char>(value);
    }
  }
  if(tooLarge){
    Serial.println("Ignoring oversized LoRa packet");
    return false;
  }
  if(length != static_cast<size_t>(packetSize)){
    Serial.println("Ignoring incomplete LoRa packet");
    return false;
  }
  packet[length] = '\0';

  int version = 0;
  int parsedSequence = -1;
  int parsedState = -1;
  int parsedLength = 0;
  char packetNetwork[5] = {};
  char source[3] = {};
  char destination[3] = {};
  char type = '\0';
  int fields = sscanf(packet, "%d,%4[^,],%2[^,],%2[^,],%c,%d,%d%n",
                      &version, packetNetwork, source, destination,
                      &type, &parsedSequence, &parsedState, &parsedLength);

  bool valid = fields == 7 &&
               parsedLength == static_cast<int>(length) &&
               version == 1 &&
               strcmp(packetNetwork, networkid) == 0 &&
               strcmp(source, senderid) == 0 &&
               strcmp(destination, controllerid) == 0 &&
               type == 'S' &&
               parsedSequence >= 0 &&
               parsedSequence <= 65535 &&
               parsedState >= 0 &&
               parsedState <= 2;
  if(!valid){
    Serial.print("Ignoring invalid or unrelated packet: ");
    Serial.println(packet);
    return false;
  }

  sequence = parsedSequence;
  state = parsedState;
  Serial.print("Received sensor frame: ");
  Serial.println(packet);
  Serial.print("Water state: ");
  Serial.println(state);
  Serial.print("RSSI: ");
  Serial.println(LoRa.packetRssi());
  return true;
}

bool sendResponse(int sequence){
  char packet[48];
  char type = commandPending ? 'C' : 'A';
  const char *value = commandPending ? pendingCommand : "OK";
  int length = snprintf(packet, sizeof(packet), "1,%s,%s,%s,%c,%d,%s",
                        networkid, controllerid, senderid, type, sequence, value);
  if(length < 0 || static_cast<size_t>(length) >= sizeof(packet)){
    Serial.println("Unable to format LoRa response");
    return false;
  }

  if(!LoRa.beginPacket()){
    Serial.println("LoRa transmitter is busy");
    return false;
  }
  LoRa.print(packet);
  if(!LoRa.endPacket()){
    Serial.println("LoRa response transmission failed");
    return false;
  }

  Serial.print("Sent: ");
  Serial.println(packet);
  if(commandPending){
    commandPending = false;
    pendingCommand[0] = '\0';
  }
  return true;
}

void setup(){
  Serial.begin(115200);
  delay(1000);
  Serial.println();
  Serial.println("LoRa controller ready. Type 1:<seconds> (1-3600) and press Enter to queue a command.");
  LoRa.setPins(ss, rst, dio0);
  while(!LoRa.begin(433920000)){
    Serial.println("Waiting for LoRa radio...");
    delay(500);
  }
  LoRa.setSyncWord(0xA2);
  LoRa.setTxPower(20);
  LoRa.setSpreadingFactor(12);
  LoRa.setSignalBandwidth(20.8E3);
  Serial.println("LoRa initialized");
}

void loop(){
  readSerialCommand();

  int packetSize = LoRa.parsePacket();
  if(packetSize > 0){
    int sequence = 0;
    int state = 0;
    if(readSensorPacket(packetSize, sequence, state)){
      sendResponse(sequence);
    }
  }

  delay(1);
}
