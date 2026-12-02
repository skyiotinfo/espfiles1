#include <LoRa.h>
#include <SPI.h>
#include <stdio.h>

#define ss 15
#define rst 16
#define dio0 2
#define networkid "1022"
#define deviceid "02"
static const uint8_t tx_data = 0;

// Long-range 433 MHz radio parameters (must match across nodes)
static const long LORA_FREQ = 433E6;
//static const long LORA_FREQ = 433920000;
static const int  LORA_SF   = 11;     // Spreading factor 7..12 (higher = longer range, slower airtime)
static const long LORA_BW   = 125E3;  // 125 kHz bandwidth improves receiver sensitivity
static const int  LORA_CR   = 8;      // Coding rate denominator 5..8 (4/8 error correction)
static const int  LORA_TX_PWR = 20;   // dBm (check local 433 MHz EIRP limits)
static const uint8_t LORA_SYNC = 0x12;

// Packet format: network ID + device ID + 2-digit sensor state + CTL_PIN state + tx_data
static const uint8_t NODE_ID_DIGITS = 2;
static const uint8_t PAYLOAD_LEN = 10;
static const unsigned long TX_INTERVAL_MS = 10000UL;
 
int counter = 10;
const int hsen = D1;
const int lsen = D2;
const int CTL_PIN = D9;
const int sled = LED_BUILTIN;
static const unsigned long RESTART_INTERVAL_MS = 6UL * 60UL * 60UL * 1000UL;   // ADDED: restart after 6 hours, when safe
static const unsigned long CTL_PIN_TIMEOUT_MS = 10UL * 60UL * 1000UL;

int value = 11;
int sensor_state=22; //00:low, 11:high, 22:middle
bool ctlPinActive = false;
bool sensor00Seen = false;
unsigned long ctlPinStartedAt = 0;
int hstate=2;
int lstate=2;
int volt_state=1;
int temp_count1=0;
int temp_count2=0;
int temp_count3=0;
int rnum = 3;
int rnum1 = 1;
 
void serviceCtlPin(){
  unsigned long now = millis();

  if(sensor_state == 11){
    if(ctlPinActive){
      Serial.println("CTL_PIN LOW: sensor_state is 11");
    }
    ctlPinActive = false;
    sensor00Seen = false;
  }else{
    if(sensor_state == 0 && !sensor00Seen){
      sensor00Seen = true;
      if(!ctlPinActive){
        ctlPinActive = true;
        ctlPinStartedAt = now;
        Serial.println("CTL_PIN HIGH: sensor_state is 00");
      }
    }else if(sensor_state != 0){
      sensor00Seen = false;
    }

    if(ctlPinActive && now - ctlPinStartedAt >= CTL_PIN_TIMEOUT_MS){
      ctlPinActive = false;
      Serial.println("CTL_PIN LOW: 10-minute timeout expired");
    }
  }

  digitalWrite(CTL_PIN, ctlPinActive ? HIGH : LOW);
}

void waitWithCtlPinService(unsigned long durationMs){
  unsigned long startedAt = millis();
  while(millis() - startedAt < durationMs){
    serviceCtlPin();
    delay(10);
  }
  serviceCtlPin();
}

// ADDED: restart only when the control pin is off and the tank is not low
// (restarting while LOW would switch the control pin on again and defeat the 10-minute limit)
void checkScheduledRestart(){
  if(millis() < RESTART_INTERVAL_MS) return;
  if(ctlPinActive || sensor_state == 0) return;
  Serial.println("Scheduled restart: control pin is off");
  delay(200);
  ESP.restart();
}

void setup() 
{
  Serial.begin(115200); 
  pinMode(D0, WAKEUP_PULLUP);
  pinMode(hsen, INPUT_PULLUP); 
  pinMode(lsen, INPUT_PULLUP);
  pinMode(CTL_PIN, OUTPUT);
  pinMode(sled, OUTPUT);
  digitalWrite(CTL_PIN,LOW);
  digitalWrite(sled,HIGH);
  while (!Serial);
  Serial.println("LoRa Sender");
  LoRa.setPins(ss, rst, dio0);    //setup LoRa transceiver module
  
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

  Serial.println("LoRa Initializing OK!");
}

void send_data(int rn){
  int i;
  for(i=0;i<=rn;i++){
    serviceCtlPin();

    char packet[PAYLOAD_LEN + 1];
    int length = snprintf(packet, sizeof(packet), "%s%s%02d%d%u",
                          networkid, deviceid, sensor_state,
                          digitalRead(CTL_PIN), tx_data);
    if(length != PAYLOAD_LEN){
      Serial.println("Unable to format 10-character LoRa packet");
      return;
    }

    if(!LoRa.beginPacket()){
      Serial.println("LoRa transmitter is busy");
      return;
    }
    LoRa.print(packet);
    if(!LoRa.endPacket()){
      Serial.println("LoRa packet transmission failed");
      return;
    }
    Serial.println(packet);
    delay(100);
  }
  Serial.println("");
}

void sensor_read(){
  if(digitalRead(hsen)==0 && digitalRead(lsen)==1){
    temp_count2=0; temp_count3=0;   // FIX: 3 readings must be in a row
    temp_count1=temp_count1+1;
    if(temp_count1>=3){
        sensor_state=11; //high
        temp_count1=0;
        temp_count2=0;
        temp_count3=0;
    }
  }
  else if(digitalRead(hsen)==1 && digitalRead(lsen)==0){
    temp_count1=0; temp_count3=0;   // FIX
    temp_count2=temp_count2+1;
    if(temp_count2>=3){
        sensor_state=00; //low
        temp_count2=0;
        temp_count1=0;
        temp_count3=0;
    }
  }
  else if(digitalRead(hsen)==1 && digitalRead(lsen)==1){
    temp_count1=0; temp_count2=0;   // FIX
    temp_count3=temp_count3+1;
    if(temp_count3>=3){
        sensor_state=22; //middle
        temp_count1=0;
        temp_count2=0;
        temp_count3=0;
    }
  }
  else{ temp_count1=0; temp_count2=0; temp_count3=0; }   // FIX: both sensors 0

}

void status_led(){
  digitalWrite(sled,LOW);
  delay(50);
  digitalWrite(sled,HIGH);
  delay(50);
}

void loop() 
{
  Serial.print("Sending packet: ");
  Serial.println(counter);
  rnum=random(4,10);
  sensor_read();
  send_data(rnum);
  waitWithCtlPinService(5000UL);
  checkScheduledRestart();   // ADDED
  counter++;
  if(counter>=200){
    counter=10;
  }
}