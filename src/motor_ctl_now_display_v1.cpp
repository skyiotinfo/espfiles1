#include <EEPROM.h>
#include <Arduino.h>
#include <TM1637Display.h>
#include <ESP8266WiFi.h>
#include <espnow.h>


#define CLK D3
#define DIO D4

int addr1 = 0;
int addr2 = 1;
int value1 = 1;
int value2 = 2;
byte memval1;
byte memval2;

int mydevice_id = 0;
int sender_id = 1791;

const int ot_sensor = D1;
const int ut_sensor = D2;
const int buzzer = D8;
const int ot_status = D6;
const int ut_status = D5;
const int auto_status = D7;
const int input1 = D9;
int ot_sensorstatus=1;
int ut_sensorstatus=1;
int error_sensorstatus=1;
int ot_sensorcount=0;
int ut_sensorcount=0;

int motor_status=0;
int motor_status_manual=0;
int motor_time=0;
int empty_start=0;
int sensor_count=0;
int motor_duration=30;
int motor_stoptime=0;
int tank_size, len;
int count=0;
int sound=0;

const uint8_t seg_empty[] = {
  SEG_A | SEG_D | SEG_E | SEG_F | SEG_G,           
  SEG_D,   
  SEG_D,                           
  SEG_D           
  };

const uint8_t seg_full[] = {
  SEG_A | SEG_G | SEG_F | SEG_E,           
  SEG_A | SEG_G | SEG_F | SEG_E,   
  SEG_D,                           
  SEG_D           
  };

const uint8_t seg_mid[] = {
  SEG_A | SEG_B | SEG_E | SEG_F | SEG_G,
  SEG_A | SEG_B | SEG_E | SEG_F | SEG_G,
  0,
  0
};

TM1637Display display(CLK, DIO);
  uint8_t data[] = { 0xff, 0xff, 0xff, 0xff };
  uint8_t blank[] = { 0x00, 0x00, 0x00, 0x00 };
  uint8_t data_full[] = { 0x15, 0x15, 0x00, 0x00 };
  uint8_t data_empty[] = { 0x14, 0x00, 0x00, 0x00 };

//--------------------------------------------------
// Packet Structure
//--------------------------------------------------

typedef struct __attribute__((packed))
{
  int node_id;
  int sensor_state;
  int mt_state;
  int packet_type;
  int timeout;
  int sender_node_id; // <-- ADDED: To track who sent the current transmission over the air
} ESP_PACKET;

//--------------------------------------------------
// Configuration
//--------------------------------------------------

ESP_PACKET rxPacket;
ESP_PACKET myPacket;
uint8_t broadcastAddress[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

void config_device()
{
  myPacket.node_id = mydevice_id;
  myPacket.sensor_state = 2;
  myPacket.mt_state = 0;
  myPacket.packet_type = 0;
  myPacket.timeout = 10;
  myPacket.sender_node_id = mydevice_id;
}

void OnDataRecv(uint8_t *mac, uint8_t *incomingData, uint8_t len)
{
  if (len != sizeof(rxPacket))
  {
    Serial.println("Ignored packet with unexpected size");
    return;
  }

  memcpy(&rxPacket, incomingData, sizeof(rxPacket));

  if (rxPacket.sender_node_id == mydevice_id || rxPacket.packet_type != 0){return;}

  Serial.println();
  Serial.print("Node ");
  Serial.print(rxPacket.node_id);
  Serial.print(" report: sensor_state=");
  Serial.print(rxPacket.sensor_state);
  Serial.print(", mt_state=");
  Serial.print(rxPacket.mt_state);
  Serial.print(", timeout=");
  Serial.println(rxPacket.timeout);

  if (rxPacket.node_id == 1701)
  {
    Serial.println("Received from Node 1701");
    if (rxPacket.sensor_state == 1)
    {
      display.setSegments(seg_full);
      if(digitalRead(buzzer) == 1 ){
        sensor_count = sensor_count + 1;
        if(sensor_count>5){
          digitalWrite(buzzer, LOW);
          motor_status = 0;
          Serial.println("Tank Full..! Motor Stopped..!");
          sensor_count = 0;
          motor_time=(motor_duration)*60;
          display.clear();
          display.showNumberDec(0,false);
        }

      }
    }
    else if (rxPacket.sensor_state == 0)
    { 
      display.setSegments(seg_empty);
      if(digitalRead(buzzer) == 0 ){
        sensor_count = sensor_count + 1;
        if(sensor_count >40){
          digitalWrite(buzzer, HIGH);
          motor_status = 1;
          Serial.println("Tank Empty..! Motor Started..! ");
          sensor_count = 0;
        }
      }
    }
    else if (rxPacket.sensor_state == 2)
    {
      Serial.println("Water Level is Middle..!");
    }
    else if (rxPacket.sensor_state == 3)
    {
      Serial.println("Unknown or Invalid..!");
    }
  }
}

void setup() {
  Serial.begin(115200);
  EEPROM.begin(512);
  pinMode(input1, INPUT_PULLUP);  
  pinMode(buzzer, OUTPUT);
  pinMode(ot_status, OUTPUT);
  pinMode(ut_status, OUTPUT);
  pinMode(ot_sensor, INPUT_PULLUP);
  pinMode(ut_sensor, INPUT_PULLUP);
  digitalWrite(buzzer, LOW);
  motor_status=0;
  
  delay(1000);
  memval1=EEPROM.read(addr1);
  motor_duration=memval1;

  display.setBrightness(0x0f);
  display.setSegments(blank);
  
  int temp_count=100;
  if(digitalRead(input1)==0){
    while(temp_count>=1){
      if(digitalRead(input1)==0){
        if(motor_duration<=100){
          motor_duration=motor_duration+5;
          temp_count=temp_count+1;
        }else{
          motor_duration=0;
        } 
      }
      temp_count=temp_count-1;
      delay(200);
      Serial.print("Temp Count:");
      Serial.println(temp_count);
      Serial.print("Motor Duration:");
      Serial.println(motor_duration);

      EEPROM.write(addr1, motor_duration);
      if (EEPROM.commit()) {
      Serial.println("EEPROM successfully committed");
      display.showNumberDec(5, false, 1, 0);
      display.showNumberDec(motor_duration,false);
      } else {
      Serial.println("ERROR! EEPROM commit failed");
      }      
    }
  }  

  if(motor_duration<1 || motor_duration>100){
    motor_duration=30;
  }
   
  motor_time=motor_duration*60;
  empty_start=0;

  const uint8_t seg_duration[] = {
  SEG_A | SEG_B | SEG_E | SEG_F | SEG_G,           
  SEG_D,   
  SEG_D,                           
  SEG_D           
  };

  for(int i=0;i<8;i++){
    display.showNumberDec(motor_duration,false);
    delay(200);
    display.clear();
    delay(200);
  }
  display.showNumberDec(0,false);

  WiFi.mode(WIFI_STA);
  WiFi.setOutputPower(20.5);
  WiFi.setPhyMode(WIFI_PHY_MODE_11N);
  WiFi.setSleepMode(WIFI_MODEM_SLEEP);
  if (esp_now_init() != 0)
  {
    Serial.println("ESP-NOW Init Failed");
    return;
  }
  esp_now_set_self_role(ESP_NOW_ROLE_SLAVE);
  esp_now_register_recv_cb(OnDataRecv);
  esp_now_add_peer(broadcastAddress,
                   ESP_NOW_ROLE_CONTROLLER,
                   1,
                   NULL,
                   0);


}

void loop() {
  Serial.println("=========================================");
  Serial.print("Motor Status:");
  Serial.println(motor_status);
  Serial.print("Motor Duration:");
  Serial.println(motor_duration);
  ot_sensorstatus=digitalRead(ot_sensor);
  ut_sensorstatus=digitalRead(ut_sensor);
  Serial.print("Motor Time:");
  Serial.println(motor_time); 
  Serial.print("HighWater Tank Status:");
  Serial.println(ot_sensorstatus);
  Serial.print("LowWater Status:");
  Serial.println(ut_sensorstatus);

  if(digitalRead(input1)==0){
    Serial.println("Button Clicked...!");
    if(motor_status_manual==0){
      digitalWrite(buzzer,HIGH);
      motor_status_manual=1;
      motor_status=1;
      motor_time=motor_duration*60;
    }else{
      if(motor_status_manual==1){
        digitalWrite(buzzer,LOW);
        Serial.println("Motor is now stopped..!");
        motor_status_manual=0;
        motor_status=0;
        display.showNumberDec(0,false); 
        motor_time=(motor_duration)*60;
      }
    } 
  }
  
  
  if(digitalRead(buzzer)==1){
   motor_time=motor_time-1;
   Serial.println("Motor Running..!");
   display.showNumberDec(1, false, 1, 0);
   display.showNumberDec((motor_time/60)+1,false);  
   if(motor_time<=0 || error_sensorstatus==0){
    Serial.println("Tank Full or Timed Out..!");
    ot_sensorcount=ot_sensorcount+1;
      if(ot_sensorcount>=5){
        digitalWrite(buzzer, LOW);
        motor_status=0;
        ot_sensorcount=0;
        sensor_count=0;
        display.showNumberDec(0,false); 
        motor_time=(motor_duration)*60;
      }
   }
   
  }
  delay(1000);
  count=count+1;
  //if(count>=90){
  //  Serial.println("Sleep Start....!");
  //  ESP.deepSleep(30e6);
  //}
  
  
 }