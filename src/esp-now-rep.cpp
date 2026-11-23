#include <Arduino.h>
#include <ESP8266WiFi.h>
extern "C"
{
#include <espnow.h>
}

typedef struct __attribute__((packed))
{
  int node_id;
  int sensor_state;
  int mt_state;
  int packet_type;
  int timeout;
  int sender_node_id;
} ESP_PACKET;

uint8_t broadcastAddress[] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
ESP_PACKET rxPacket;

void OnDataRecv(uint8_t *mac, uint8_t *incomingData, uint8_t len)
{
  (void)mac;
  if (len != sizeof(rxPacket))
  {
    Serial.println("Ignored packet with unexpected size");
    return;
  }

  memcpy(&rxPacket, incomingData, sizeof(rxPacket));
  const int result = esp_now_send(
      broadcastAddress, reinterpret_cast<uint8_t *>(&rxPacket), sizeof(rxPacket));
  if (result != 0)
  {
    Serial.print("ESP-NOW rebroadcast failed: ");
    Serial.println(result);
    return;
  }

  Serial.print("Rebroadcast packet from node ");
  Serial.println(rxPacket.sender_node_id);
}

void setup()
{
  Serial.begin(115200);
  WiFi.mode(WIFI_STA);
  WiFi.setOutputPower(20.5);
  WiFi.setPhyMode(WIFI_PHY_MODE_11N);
  WiFi.setSleepMode(WIFI_NONE_SLEEP);

  if (esp_now_init() != 0)
  {
    Serial.println("ESP-NOW Init Failed");
    return;
  }

  esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
  if (esp_now_add_peer(broadcastAddress, ESP_NOW_ROLE_COMBO, 1, NULL, 0) != 0)
  {
    Serial.println("ESP-NOW broadcast peer setup failed");
    return;
  }

  esp_now_register_recv_cb(OnDataRecv);
}

void loop()
{
    delay(100);
}