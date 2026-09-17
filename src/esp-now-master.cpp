#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
}
#include <EEPROM.h>
#include <TM1637Display.h>



#define CLK D3
#define DIO D4  

const int buzzer = D7;  
const int input1 = D9;   

int addr1 = 0;
byte memval1;
int motor_duration = 30;   
int motor_time = 0;        
int motor_status = 0;

#define MAX_NODES 10
int latest_packet_data[MAX_NODES]    = {-1,-1,-1,-1,-1,-1,-1,-1,-1,-1}; 
int latest_packet_timeout[MAX_NODES] = {0,0,0,0,0,0,0,0,0,0};
int latest_packet_relay[MAX_NODES]   = {0,0,0,0,0,0,0,0,0,0};   

#define TANK_NODE_ID 1   // node_id of the tank sensor this Master acts on

// tank status: 0 full, 1 empty, 2 normal, 3 = communication lost
int sensor_status = 2;
int tcount1 = 0, tcount2 = 0, tcount3 = 0;
int temp_count1 = 0;

uint8_t broadcastAddress[] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

typedef struct __attribute__((packed))
{
    int device_id;
    int node_id;
    int state_1;
    int state_2;
    int packet_type;
    int timeout;
    int relay_count;   
} ESP_PACKET;

ESP_PACKET rxPacket;

TM1637Display display(CLK, DIO);
uint8_t blank[] = { 0x00, 0x00, 0x00, 0x00 };

const uint8_t seg_empty[] = {
  0x00,
  SEG_A | SEG_D | SEG_E | SEG_F | SEG_G,
  SEG_A | SEG_D | SEG_E | SEG_F | SEG_G,
  0x00
};
const uint8_t seg_full[] = {
  0x00,
  SEG_A | SEG_E | SEG_F | SEG_G,
  SEG_A | SEG_E | SEG_F | SEG_G,
  0x00
};
const uint8_t seg_nodata[] = {
  SEG_A | SEG_E | SEG_F | SEG_G,
  SEG_A | SEG_B | SEG_E | SEG_F | SEG_G,
  SEG_D | SEG_E | SEG_F,
  SEG_A | SEG_D | SEG_E | SEG_F | SEG_G
};

void motorOn()
{
    digitalWrite(buzzer, HIGH);
    motor_status = 1;

    if (latest_packet_relay[TANK_NODE_ID] == 0)
        Serial.println("Motor ON - triggered by data DIRECT from Node");
    else
        Serial.println("Motor ON - triggered by data VIA REFLECTOR (hops=" + String(latest_packet_relay[TANK_NODE_ID]) + ")");
}

void motorOff()
{
    digitalWrite(buzzer, LOW);
    motor_status = 0;
    display.showNumberDec(0, false);
}

void OnDataRecv(uint8_t *mac, uint8_t *incomingData, uint8_t len)
{
    memcpy(&rxPacket, incomingData, sizeof(rxPacket));

    if (rxPacket.packet_type == 0)
    {
        int nodeIndex = rxPacket.node_id;
        if (nodeIndex < 0 || nodeIndex >= MAX_NODES) return;

        latest_packet_data[nodeIndex]    = rxPacket.state_1;
        latest_packet_timeout[nodeIndex] = rxPacket.timeout;
        latest_packet_relay[nodeIndex]   = rxPacket.relay_count;   

        Serial.print("Sender Device ID:");
        Serial.print(rxPacket.device_id);
        Serial.print(" Node ID:");
        Serial.print(rxPacket.node_id);
        Serial.print(" State1:");
        Serial.print(rxPacket.state_1);
        Serial.print(" State2:");
        Serial.println(rxPacket.state_2);
    }
}

void setup()
{
    Serial.begin(115200);
    EEPROM.begin(512);
    pinMode(input1, INPUT_PULLUP);
    pinMode(buzzer, OUTPUT);
    digitalWrite(buzzer, LOW);
    motor_status = 0;
    delay(1000);

    memval1 = EEPROM.read(addr1);
    motor_duration = memval1;

    display.setBrightness(0x0f);
    display.setSegments(blank);

    int temp_count = 100;
    if (digitalRead(input1) == 0)
    {
        while (temp_count >= 1)
        {
            if (digitalRead(input1) == 0)
            {
                if (motor_duration <= 180) { motor_duration += 5; temp_count++; }
                else motor_duration = 0;
            }
            temp_count--;
            delay(200);
            Serial.print("Temp Count:");
            Serial.println(temp_count);
            Serial.print("Motor Duration:");
            Serial.println(motor_duration);

            EEPROM.write(addr1, motor_duration);
            if (EEPROM.commit())
            {
                Serial.println("EEPROM successfully committed");
                display.showNumberDec(5, false, 1, 0);
                display.showNumberDec(motor_duration, false);
            }
            else
            {
                Serial.println("ERROR! EEPROM commit failed");
            }
        }
    }

    if (motor_duration < 1 || motor_duration > 180) motor_duration = 30;
    motor_time = motor_duration * 60;

    for (int i = 0; i < 8; i++)
    {
        display.showNumberDec(motor_duration, false);
        delay(200);
        display.clear();
        delay(200);
    }
    display.showNumberDec(0, false);

    WiFi.mode(WIFI_STA);
    if (esp_now_init() != 0)
    {
        Serial.println("ESP-NOW Init Failed");
        return;
    }
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(OnDataRecv);
    esp_now_add_peer(broadcastAddress, ESP_NOW_ROLE_COMBO, 1, NULL, 0);

    Serial.println("ESP-NOW Master (Motor Controller) Ready");
}

void loop()
{
    for (int i = 0; i < MAX_NODES; i++)
    {
        if (latest_packet_timeout[i] >= 0)
        {
            latest_packet_timeout[i] = latest_packet_timeout[i] - 1;
        }
        else
        {
            latest_packet_data[i] = -1; 
        }
    }

    int tankState = latest_packet_data[TANK_NODE_ID];

    if (tankState == 0)
    {
        tcount1++; tcount2 = 0; tcount3 = 0;
        display.clear();
        display.setSegments(seg_full);
        if (tcount1 >= 4)
        {
            motorOff();
            motor_time = motor_duration * 60;
            tcount1 = 0;
            sensor_status = 0;
        }
    }
    else if (tankState == 1)
    {
        tcount2++; tcount1 = 0; tcount3 = 0;
        display.clear();
        display.setSegments(seg_empty);
        if (tcount2 >= 4)
        {
            motorOn();
            tcount2 = 0;
            sensor_status = 1;
        }
    }
    else if (tankState == 2)
    {
        tcount3++; tcount1 = 0; tcount2 = 0;
        if (tcount3 >= 2)
        {
            Serial.println("Tank Normal.........");
            tcount3 = 0;
            sensor_status = 2;
        }
    }
    else
    {
        tcount1 = tcount2 = tcount3 = 0;
        if (motor_status == 1)
        {
            Serial.println("Communication Lost! Stopping motor for safety.");
        }
        motorOff();
        display.clear();
        display.setSegments(seg_nodata);
        sensor_status = 3;
    }

    Serial.println("=========================================");
    Serial.print("Motor Status: ");
    Serial.println(motor_status);
    Serial.print("Motor Duration: ");
    Serial.println(motor_duration);
    Serial.print("Motor Time: ");
    Serial.println(motor_time);
    Serial.print("Tank Status: ");
    Serial.println(sensor_status);

    if (digitalRead(input1) == 0)
    {
        if (digitalRead(buzzer) == 0)
        {
            motorOn();
            motor_time = motor_duration * 60;
        }
        else
        {
            motorOff();
        }
    }

    if (digitalRead(buzzer) == 1)
    {
        motor_time -= 1;
        display.showNumberDec(1, false, 1, 0);
        display.showNumberDec((motor_time / 60) + 1, false);

        if (motor_time <= 0 || sensor_status == 0 || sensor_status == 3)
        {
            temp_count1++;
            if (temp_count1 >= 5)
            {
                display.clear();
                motorOff();
                temp_count1 = 0;
                motor_time = motor_duration * 60;
            }
        }
        else
        {
            temp_count1 = 0;
        }
        delay(500);
    }

    delay(500);
}