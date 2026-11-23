#include <LoRa.h>
#include <SPI.h>
//#include <ESP8266WiFi.h>

#define ss 15
#define rst 16
#define dio0 2
#define networkid "1022"
#define deviceid "01"
 
int counter = 10;
const int hsen = D1;
const int lsen = D2;
const int hpin = D9 ;
const int sled = LED_BUILTIN;
int value = 11;
int water_state=0; //0:low, 1:high, 2:middle
int hstate=2;
int lstate=2;
int volt_state=1;
int temp_count1=0;
int temp_count2=0;
int temp_count3=0;
int rnum = 3;
int rnum1 = 1;
 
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

void send_data(int rn){
  int i;
  for(i=0;i<=(rnum);i++){
    LoRa.beginPacket();   //Send LoRa packet to receiver
    LoRa.print(networkid);
    LoRa.print(deviceid);
    LoRa.print(hstate);
    LoRa.print(lstate);
    LoRa.endPacket(); 
    Serial.print(networkid);
    Serial.print(deviceid);
    Serial.print(hstate);
    Serial.print(lstate);
    Serial.print(".");
    delay(100);
  }
  Serial.println("");
}

void sensor_read(){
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
  Serial.print("Sending packet: ");
  Serial.println(counter);
  rnum=random(4,10);
  sensor_read();

  send_data(rnum);
  digitalWrite(sled,LOW);
  delay(50);
  digitalWrite(sled,HIGH);
  delay(50);
  delay(5000);

  counter++;
  if(counter>=200){
    counter=10;
  }
}