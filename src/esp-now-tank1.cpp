#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C" {
#include <espnow.h>
}

#define NETWORK_ID   2010
#define DEVICE_ID    1
#define NODE_ID      1        

const int hsen = D1;  
const int lsen = D2;   
const int spin = LED_BUILTIN;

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

ESP_PACKET txPacket;

// Same meaning as before:
//   0 = Water High  (tank FULL)
//   1 = Water Low   (tank EMPTY)
//   2 = Normal      (in between)
int vstate1 = 2;
int vstate2 = 2;
int counter = 1;

#define PACKET_TIMEOUT     10   // trust window given to the Master, in packets
#define EMPTY_CONFIRM_SEC  15   // low sensor must stay tripped this long -> confirmed EMPTY
#define FULL_CONFIRM_SEC    5   // high sensor must stay tripped this long -> confirmed FULL

void config_device()
{
    txPacket.device_id   = DEVICE_ID;
    txPacket.node_id     = NODE_ID;
    txPacket.state_1     = vstate1;
    txPacket.state_2     = vstate2;
    txPacket.packet_type = 0;      // 0 = status/data broadcast
    txPacket.timeout     = PACKET_TIMEOUT;
    txPacket.relay_count = 0;      
}

void sendPacket()
{
    txPacket.state_1 = vstate1;
    txPacket.state_2 = vstate2;
    txPacket.timeout = PACKET_TIMEOUT;
    txPacket.relay_count = 0;   

    esp_now_send(broadcastAddress, (uint8_t *)&txPacket, sizeof(txPacket));

    Serial.print("Broadcast -> NetworkID:");
    Serial.print(NETWORK_ID);
    Serial.print(" DeviceID:");
    Serial.print(txPacket.device_id);
    Serial.print(" NodeID:");
    Serial.print(txPacket.node_id);
    Serial.print(" State1:");
    Serial.print(txPacket.state_1);
    Serial.print(" State2:");
    Serial.println(txPacket.state_2);
}


bool confirmCondition(int pin, int seconds)
{
    for (int i = 0; i <= seconds; i++)
    {
        if (digitalRead(pin) != 0)
        {
            Serial.println("Condition dropped mid-check -> false trigger, ignoring.");
            return false;
        }

        sendPacket(); 

        digitalWrite(spin, LOW);
        delay(500);
        digitalWrite(spin, HIGH);
        delay(500);
    }
    return true;
}

void setup()
{
    Serial.begin(115200);
    pinMode(hsen, INPUT_PULLUP);
    pinMode(lsen, INPUT_PULLUP);
    pinMode(spin, OUTPUT);

    WiFi.mode(WIFI_STA);

    if (esp_now_init() != 0)
    {
        Serial.println("ESP-NOW Init Failed");
        return;
    }

    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_add_peer(broadcastAddress, ESP_NOW_ROLE_COMBO, 1, NULL, 0);

    config_device();
    Serial.println("ESP-NOW Sender (Tank Node) Ready");
}

void loop()
{
    Serial.print("Cycle: ");
    Serial.println(counter);
    counter++;
    if (counter >= 200) counter = 1;

    if (digitalRead(lsen) == 0 && vstate1 != 1)
    {
        Serial.println("Low sensor tripped - validating EMPTY for ~15s...");
        if (confirmCondition(lsen, EMPTY_CONFIRM_SEC))
        {
            vstate1 = 1; vstate2 = 1;
            Serial.println("EMPTY confirmed.");
        }
    }
    else if (digitalRead(hsen) == 0 && vstate1 != 0)
    {
        Serial.println("High sensor tripped - validating FULL for ~5s...");
        if (confirmCondition(hsen, FULL_CONFIRM_SEC))
        {
            vstate1 = 0; vstate2 = 0;
            Serial.println("FULL confirmed.");
        }
    }
    else if (digitalRead(lsen) != 0 && digitalRead(hsen) != 0)
    {
        vstate1 = 2; vstate2 = 2;
    }

    sendPacket();

    digitalWrite(spin, LOW);
    delay(500);
    digitalWrite(spin, HIGH);
    delay(2000);
}