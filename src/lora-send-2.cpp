#include <Arduino.h>
#include <LoRa.h>
#include <SPI.h>
#include <stdio.h>
#include <string.h>
//#include <ESP8266WiFi.h>

#define ss 15
#define rst 16
#define dio0 2
#define networkid "1022"
#define deviceid "01"
#define controllerid "00"
 
uint16_t sequenceNumber = 0;
const int hsen = D1;
const int lsen = D2;
const int hpin = D9;
const int sled = LED_BUILTIN;

int water_state=0; //0:low, 1:high, 2:middle
int hstate=2;
int lstate=2;
int temp_count1=0;
int temp_count2=0;
int temp_count3=0;
bool timedOverrideActive = false;
unsigned long timedOverrideStartedAt = 0;
unsigned long timedOverrideDurationMs = 0;

const unsigned long maxOverrideDurationSeconds = 3600;

void updateTimedOverride(){
  if(timedOverrideActive &&
     millis() - timedOverrideStartedAt >= timedOverrideDurationMs){
    digitalWrite(hpin, LOW);
    timedOverrideActive = false;
    Serial.println("Timed hpin override expired; hpin LOW");
  }
}

bool applyCommand(const char *value){
  if(value[0] != '1' || value[1] != ':'){
    Serial.println("Command rejected; expected 1:<seconds> (1-3600)");
    return false;
  }

  const char *durationText = value + 2;
  if(*durationText == '\0'){
    Serial.println("Command rejected; duration must be 1-3600 seconds");
    return false;
  }

  unsigned long durationSeconds = 0;
  for(const char *digit = durationText; *digit != '\0'; ++digit){
    if(*digit < '0' || *digit > '9'){
      Serial.println("Command rejected; duration must contain digits only");
      return false;
    }
    durationSeconds = durationSeconds * 10 + static_cast<unsigned long>(*digit - '0');
    if(durationSeconds > maxOverrideDurationSeconds){
      Serial.println("Command rejected; duration must be 1-3600 seconds");
      return false;
    }
  }

  if(durationSeconds == 0){
    Serial.println("Command rejected; duration must be 1-3600 seconds");
    return false;
  }

  timedOverrideStartedAt = millis();
  timedOverrideDurationMs = durationSeconds * 1000UL;
  timedOverrideActive = true;
  digitalWrite(hpin, HIGH);
  Serial.print("hpin D9 HIGH for ");
  Serial.print(durationSeconds);
  Serial.println(" seconds");
  return true;
}

void waitWithOverrideService(unsigned long durationMs){
  unsigned long startedAt = millis();
  while(millis() - startedAt < durationMs){
    updateTimedOverride();
    delay(1);
  }
  updateTimedOverride();
}
 
void setup() 
{
  Serial.begin(115200); 
  pinMode(D0, WAKEUP_PULLUP);
  pinMode(hsen, INPUT_PULLUP); 
  pinMode(lsen, INPUT_PULLUP);
  pinMode(hpin, OUTPUT);
  pinMode(sled, OUTPUT);
  digitalWrite(hpin,LOW);
  digitalWrite(sled,HIGH);
  while (!Serial);
  Serial.println("LoRa Sender");
  LoRa.setPins(ss, rst, dio0);    //setup LoRa transceiver module
  while (!LoRa.begin(433920000))     //433E6 - Asia, 866E6 - Europe, 915E6 - North America
  {
    Serial.println(".");
    delay(500);
  }
  LoRa.setSyncWord(0xA2);
  LoRa.setTxPower(20);
  LoRa.setSpreadingFactor(12);
  LoRa.setSignalBandwidth(20.8E3);
  Serial.println("LoRa Initializing OK!");
}

bool send_data(){
  char packet[48];
  int length = snprintf(packet, sizeof(packet), "1,%s,%s,%s,S,%u,%d",
                        networkid, deviceid, controllerid,
                        static_cast<unsigned int>(sequenceNumber), water_state);
  if(length < 0 || length >= sizeof(packet)){
    Serial.println("Unable to format LoRa packet");
    return false;
  }

  if(!LoRa.beginPacket()){
    Serial.println("LoRa transmitter is busy");
    return false;
  }
  LoRa.print(packet);
  if(!LoRa.endPacket()){
    Serial.println("LoRa packet transmission failed");
    return false;
  }

  Serial.print("Sent: ");
  Serial.println(packet);
  return true;
}

bool receive_response(unsigned long timeoutMs){
  const size_t packetCapacity = 64;
  char packet[packetCapacity];
  unsigned long startedAt = millis();

  LoRa.receive();
  while(millis() - startedAt < timeoutMs){
    updateTimedOverride();
    int packetSize = LoRa.parsePacket();
    if(packetSize > 0){
      size_t length = 0;
      bool tooLarge = packetSize >= packetCapacity;
      while(LoRa.available()){
        int value = LoRa.read();
        if(!tooLarge && length < packetCapacity - 1){
          packet[length++] = static_cast<char>(value);
        }
      }

      if(tooLarge){
        Serial.println("Ignoring oversized LoRa response");
        LoRa.receive();
        continue;
      }
      packet[length] = '\0';

      int version = 0;
      int responseSequence = -1;
      int parsedLength = 0;
      char responseNetwork[5] = {};
      char source[3] = {};
      char destination[3] = {};
      char type = '\0';
      char value[12] = {};
      int fields = sscanf(packet, "%d,%4[^,],%2[^,],%2[^,],%c,%d,%11s%n",
                          &version, responseNetwork, source, destination,
                          &type, &responseSequence, value, &parsedLength);

      bool valid = fields == 7 &&
                   parsedLength == static_cast<int>(length) &&
                   version == 1 &&
                   strcmp(responseNetwork, networkid) == 0 &&
                   strcmp(source, controllerid) == 0 &&
                   strcmp(destination, deviceid) == 0 &&
                   responseSequence == sequenceNumber &&
                   (type == 'A' || type == 'C');
      if(valid){
        Serial.print(type == 'A' ? "Received ACK: " : "Received command: ");
        Serial.println(value);
        if(type == 'C'){
          applyCommand(value);
        }
        return true;
      }

      Serial.print("Ignoring invalid or unrelated response: ");
      Serial.println(packet);
      LoRa.receive();
    }
    delay(1);
  }

  Serial.println("No matching LoRa response");
  return false;
}

void sensor_read(){
  if(timedOverrideActive){
    return;
  }

  if(digitalRead(hsen)==0 && digitalRead(lsen)==1){
    temp_count1=temp_count1+1;
    if(temp_count1>=3){
        water_state=1; //high
        hstate=1;
        lstate=1;
        temp_count1=0;
        temp_count2=0;
        temp_count3=0;
    }
  }
  else if(digitalRead(hsen)==1 && digitalRead(lsen)==0){
    temp_count2=temp_count2+1;
    if(temp_count2>=3){
        water_state=0; //low
        hstate=0;
        lstate=0;
        temp_count2=0;
        temp_count1=0;
        temp_count3=0;
    }
  }
  else if(digitalRead(hsen)==1 && digitalRead(lsen)==1){
    temp_count3=temp_count3+1;
    if(temp_count3>=3){
        water_state=2; //middle
        hstate=2;
        lstate=2;
        temp_count1=0;
        temp_count2=0;
        temp_count3=0;
    }
  }
}

void loop() 
{
  updateTimedOverride();
  sensor_read();

  if(send_data()){
    receive_response(1500);
    sequenceNumber++;
  }
  digitalWrite(sled,LOW);
  waitWithOverrideService(50);
  digitalWrite(sled,HIGH);
  waitWithOverrideService(5050);
}