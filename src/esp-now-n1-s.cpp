#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
}
 
int mydevice_id = 1701;
#define VPIN LED_BUILTIN
#define hsen D1
#define lsen D2
int water_state = 0;
int temp_count1 = 0;
int temp_count2 = 0;
int temp_count3 = 0;
 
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
 
ESP_PACKET txPacket;
ESP_PACKET rxPacket;
ESP_PACKET myPacket;
uint8_t broadcastAddress[] = {0xff,0xff,0xff,0xff,0xff,0xff};

void sensor_read(){
    myPacket.timeout = random(10, 20);
    if(digitalRead(hsen)==0 && digitalRead(lsen)==1){
        Serial.println("11 - High Water Level Detected");
        temp_count1=temp_count1+1;
        if(temp_count1>=3){
            water_state=1; //high
            myPacket.sensor_state=1;
            temp_count1=0;
            temp_count2=0;
            temp_count3=0;
        }
    }
    else if(digitalRead(hsen)==1 && digitalRead(lsen)==0){
        Serial.println("00 - Low Water Level Detected");
        temp_count2=temp_count2+1;
        if(temp_count2>=3){
            water_state=0; //low
            myPacket.sensor_state=0;
            temp_count1=0;
            temp_count2=0;
            temp_count3=0;
        }
    }
    else if(digitalRead(hsen)==1 && digitalRead(lsen)==1){
        Serial.println("22 - Middle Water Level Detected");
        temp_count3=temp_count3+1;
        if(temp_count3>=2){
            water_state=2; //middle
            myPacket.sensor_state=2;
            temp_count1=0;
            temp_count2=0;
            temp_count3=0;
        }
    }
    else{
        Serial.println("33 - Unknown Water Level Detected");
        temp_count1=0;
        temp_count2=0;
        temp_count3=0;
        myPacket.sensor_state=3;
    }
}

void config_device()
{
    myPacket.node_id = mydevice_id;
    myPacket.sensor_state = 2;
    myPacket.mt_state = 0;
    myPacket.packet_type = 0;
    myPacket.timeout = 10;
    myPacket.sender_node_id = mydevice_id;
 
    txPacket.node_id = 0;
    txPacket.sensor_state = 2;
    txPacket.mt_state = 0;
    txPacket.packet_type = 0;
    txPacket.timeout = 0;
    txPacket.sender_node_id = 0;
}
 
void sendmyPacket()
{
    myPacket.sender_node_id = mydevice_id;
    esp_now_send(broadcastAddress, (uint8_t *)&myPacket, sizeof(myPacket));
    Serial.println("Packet Sent to Broadcast Address");
    Serial.print("Sender Device ID: ");
    Serial.print(myPacket.sender_node_id);
    Serial.print(" ____ ");
    Serial.print("Sensor State: ");
    Serial.print(myPacket.sensor_state);
    Serial.print(" ____ ");
    Serial.print("Node ID: ");
    Serial.print(myPacket.node_id);
    Serial.print("Random: ");
    Serial.print(myPacket.timeout);
    Serial.print(" ____ ");
    Serial.print("Valve State: ");
    Serial.println(myPacket.mt_state);
}
 
void setup()
{
    Serial.begin(115200);
    pinMode(VPIN, OUTPUT);
    pinMode(hsen, INPUT_PULLUP);
    pinMode(lsen, INPUT_PULLUP);
    digitalWrite(VPIN, LOW);
    WiFi.mode(WIFI_STA);
    WiFi.setOutputPower(20.5);
    WiFi.setPhyMode(WIFI_PHY_MODE_11N);
    WiFi.setSleepMode(WIFI_MODEM_SLEEP);
    if (esp_now_init() != 0)
    {
        Serial.println("ESP-NOW Init Failed");
        return;
    }
    esp_now_set_self_role(ESP_NOW_ROLE_CONTROLLER);
    esp_now_add_peer(broadcastAddress,
                     ESP_NOW_ROLE_SLAVE,
                     1,
                     NULL,
                     0);
 
    config_device();
}
 
void loop()
{
    sensor_read();
        for(int i=0;i<10;i++){
            sendmyPacket();
            delay(200);
        }
    delay(5000);
    digitalWrite(VPIN, digitalRead(VPIN) ? LOW : HIGH);
    
}