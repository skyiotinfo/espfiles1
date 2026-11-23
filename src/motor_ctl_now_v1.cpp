#include <EEPROM.h>
#include <Arduino.h>
#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C"
{
#include <espnow.h>
}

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
const int ot_status = D7;
const int ut_status = D6;
const int auto_status = D5;
const int input1 = D9;
int ot_sensorstatus = 1;
int ut_sensorstatus = 1;
int error_sensorstatus = 1;
int ot_sensorcount = 0;
int ut_sensorcount = 0;

int motor_status = 0;
int motor_status_manual = 0;
int motor_time = 0;
int empty_start = 0;
int value_count = 0;
int motor_duration = 3;
int motor_stoptime = 0;
long duration;
float distanceCm;
float distanceInch;
int tank_size, len;
float cap;
int cap1;
int count = 0;
int sound = 0;
int stop_button = 0;
int temp_cnt=0;
int motor_delay=20;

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
      if(digitalRead(buzzer) == 1 ){
        digitalWrite(buzzer, LOW);
        motor_status = 0;
        Serial.println("Tank Full..! Motor Stopped..!");
        motor_delay = 0;
      }
    }
    else if (rxPacket.sensor_state == 0)
    { 
      if(digitalRead(buzzer) == 0 ){
        digitalWrite(buzzer, HIGH);
        motor_status = 1;
        Serial.println("Tank Empty..! Motor Started..! ");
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

void tank_blinkall()
{
  digitalWrite(D6, HIGH);
  digitalWrite(D7, HIGH);
  delay(300);
  digitalWrite(D6, LOW);
  digitalWrite(D7, LOW);
  delay(300);
}

void setup()
{
  Serial.begin(115200); // Starts the serial communication
  EEPROM.begin(512);
  pinMode(input1, INPUT_PULLUP);
  pinMode(buzzer, OUTPUT);
  pinMode(ot_status, OUTPUT);
  pinMode(ut_status, OUTPUT);
  pinMode(ot_sensor, INPUT_PULLUP);
  pinMode(ut_sensor, INPUT_PULLUP);
  pinMode(auto_status, INPUT_PULLUP);
  digitalWrite(buzzer, LOW);

  delay(1000);
  memval1 = EEPROM.read(addr1);
  motor_duration = memval1;
  if (motor_duration < 1 || motor_duration > 12)
  {
    motor_duration = 3;
  }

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

  int temp_count = 0;

  while (digitalRead(input1) == 0)
  {
    temp_count = temp_count + 1;
    Serial.println(temp_count);
    if (temp_count >= 3)
    {
      Serial.println("Change...!");
      if (motor_duration < 12)
      {
        motor_duration = motor_duration + 1;
      }
      else
      {
        motor_duration = 1;
      }
      temp_count = 0;
      Serial.print("Motor Duration:");
      Serial.println(motor_duration);

      EEPROM.write(addr1, motor_duration);
      if (EEPROM.commit())
      {
        Serial.println("EEPROM successfully committed");
      }
      else
      {
        Serial.println("ERROR! EEPROM commit failed");
      }

      if (motor_duration < 1 || motor_duration > 12)
      {
        motor_duration = 3;
      }

      for (int i = 0; i < motor_duration; i++)
      {
        tank_blinkall();
      }
    }
    delay(1000);
  }

  if (motor_duration < 1 || motor_duration > 12)
  {
    motor_duration = 3;
  }

  digitalWrite(buzzer, LOW);
  // Set motor time duration*5
  motor_time = (motor_duration * 60) * 10;
  empty_start = 0;

  if (digitalRead(auto_status) == 0)
  {
    motor_status = 1;
    digitalWrite(buzzer, HIGH);
  }

  for (int i = 0; i < motor_duration; i++)
  {
    tank_blinkall();
  }
}

void loop()
{
  Serial.println("=========================================");
  Serial.print("Motor Status:");
  Serial.println(motor_status);
  Serial.print("Motor Duration:");
  Serial.println(motor_duration);

  Serial.print("Motor Time:");
  Serial.println(motor_time);
  Serial.print("Tank Status:");
  Serial.println(rxPacket.sensor_state);

  if (digitalRead(input1) == 0)
  {
    Serial.println("Button Clicked...!");
    if (motor_status_manual == 0)
    {
      digitalWrite(buzzer, HIGH);
      motor_status_manual = 1;
      motor_status = 1;
      delay(2000);
    }
    else
    {
      if (motor_status_manual == 1)
      {
        digitalWrite(buzzer, LOW);
        Serial.println("Motor is now stopped..!");
        motor_status_manual = 0;
        motor_status = 0;
        motor_time = (motor_duration * 60) * 10;
        delay(2000);
      }
    }
  }

  if (digitalRead(buzzer) == 1)
  {
    motor_time = motor_time - 1;
    Serial.println("Motor Running..!");
    if (motor_time <= 0 || error_sensorstatus == 0)
    {

      Serial.print("Sensor Count:");
      Serial.println(ot_sensorcount);
      Serial.println("Tank Full or Timed Out..!");
      ot_sensorcount = ot_sensorcount + 1;
      if (ot_sensorcount >= 2)
      {
        digitalWrite(buzzer, LOW);
        motor_status = 0;
        ot_sensorcount = 0;
        motor_time = (motor_duration * 60) * 10;
      }
      else
      {
        // ot_sensorcount=0;
      }
    }
    else
    {
      ot_sensorcount = 0;
    }
  }
  delay(1000);

  // Increment but not used in this code logic.
  count = count + 1;
  if(count >= 10000){
    count = 0;
  }

  temp_cnt = temp_cnt + 1;
  if(temp_cnt >= 30){
    Serial.flush();
    temp_cnt = 0;
  }
  // =============
}