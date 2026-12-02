#include <Arduino.h>
#include <ESP8266WiFi.h>
#include <WiFiClientSecure.h>
#include <ESP8266HTTPClient.h>
#include <ArduinoJson.h>


//  const char* WIFI_SSID = "VIBHASHREE HONDA2.4";
//  const char* WIFI_PASS = "VIBHA@123";

 const char* WIFI_SSID = "Airel_8600577773";
 const char* WIFI_PASS = "air10162";


const char* SUPABASE_HOST     = "nntytldbmnjraytdmasp.supabase.co";
const char* SUPABASE_ANON_KEY = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6Im5udHl0bGRibW5qcmF5dGRtYXNwIiwicm9sZSI6ImFub24iLCJpYXQiOjE3NjEyODc0MTIsImV4cCI6MjA3Njg2MzQxMn0.lcleFnldZ-6E2Qr0UWQqBcMGBHX3j2l_ldApX0gmnfc";
const char* SUPABASE_TABLE_PATH = "/rest/v1/wt_device_status";   // CHANGED: PATCH this table

const uint8_t LED         = D7;

#define LINK_BAUD   115200
#define DEBUG_BAUD  115200

String lineBuf;

unsigned long lastWifiAttemptMs = 0;

const unsigned long RESTART_INTERVAL_MS = 1UL * 60UL * 60UL * 1000UL;

bool safeToRestart();   // defined below, after the data arrays

void checkScheduledRestart() {
  if (millis() >= RESTART_INTERVAL_MS && safeToRestart()) {   // CHANGED: only when motor is not running
    Serial1.println(F("Scheduled restart: motor not running"));
    delay(200);
    ESP.restart();
  }
}

void connectWiFi() {
  digitalWrite(LED, LOW);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial1.print(F("Connecting to WiFi"));
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED) {
    delay(300);
    Serial1.print(F("."));
    if (millis() - start > 20000UL) {
      Serial1.println(F("\nWiFi timeout, retrying..."));
      WiFi.disconnect();
      digitalWrite(LED, LOW);
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      start = millis();
    }
  }

  digitalWrite(LED, HIGH);
  Serial1.print(F("\nWiFi connected, IP: "));
  Serial1.println(WiFi.localIP());
}

void wifiReconnectIfNeeded() {
  if (WiFi.status() == WL_CONNECTED) return;
  digitalWrite(LED, LOW);
  unsigned long now = millis();
  if (now - lastWifiAttemptMs < 30000UL) return;
  lastWifiAttemptMs = now;
  Serial1.println(F("[WIFI] Reconnecting (non-blocking)"));
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}


// CHANGED: PATCH (update) one existing row
bool patchRow(int rowId, const String &body) {
  if (WiFi.status() != WL_CONNECTED) return false;

  BearSSL::WiFiClientSecure client;
  client.setInsecure();
  client.setBufferSizes(1024, 1024);

  HTTPClient http;
  String url = String("https://") + SUPABASE_HOST + SUPABASE_TABLE_PATH
             + "?row_id=eq." + String(rowId) + "&select=row_id";

  if (!http.begin(client, url)) {
    Serial1.println(F("HTTPClient begin() failed"));
    return false;
  }

  http.addHeader("Content-Type", "application/json");
  http.addHeader("apikey", SUPABASE_ANON_KEY);
  http.addHeader("Authorization", String("Bearer ") + SUPABASE_ANON_KEY);
  http.addHeader("Prefer", "return=representation");   // returns the row that was updated

  int code = http.PATCH(body);
  String reply = (code > 0) ? http.getString() : String("");

  // OK only if a row was really updated (an empty [] means no row matched)
  bool ok = (code >= 200 && code < 300) && reply.indexOf("row_id") >= 0;
  if (ok) {
    Serial1.printf("PATCH row %d OK (HTTP %d)\n", rowId, code);
  } else {
    Serial1.printf("PATCH row %d FAILED (HTTP %d): %s\n", rowId, code, reply.c_str());
  }
  http.end();
  digitalWrite(LED, HIGH);
  return ok;
}

void setup() {
  Serial.setRxBufferSize(4096); // CHANGED: motor debug text shares this link
  Serial.begin(LINK_BAUD);
  Serial1.begin(DEBUG_BAUD);
  pinMode(LED, OUTPUT);
  digitalWrite(LED, LOW);
  Serial1.println(F("\nRelay Board (ESP8266) booting..."));
  connectWiFi();
  Serial1.println(F("Relay Board ready - waiting for data from monitor board...\n"));
}

// CHANGED: row 1 = motor, rows 2..9 = tank 1..8
const int ROWS = 9;
String latestData[ROWS];          // newest data from motor board
String savedData[ROWS];           // last data saved in Supabase
unsigned long failedAt[ROWS];     // 0 = no recent failure
const unsigned long RETRY_MS = 5000UL;
const unsigned long HEARTBEAT_MS = 60000UL;   // refresh motor row last_seen
unsigned long lastMotorLineMs = 0;
unsigned long lastMotorPatchMs = 0;

void storeLine(const String &line) {
  int jsonStart = line.indexOf('{');            // skip non-JSON text
  if (jsonStart < 0) return;
  String json = line.substring(jsonStart);

  StaticJsonDocument<768> doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial1.printf("Bad JSON from monitor board (%s): %s\n", err.c_str(), json.c_str());
    return;
  }
  const char* deviceId = doc["device_id"] | "";

  if (strcmp(deviceId, "motor-1") == 0) {
    if (!doc["motor_on"].is<bool>() || !doc["active_devices"].is<int>()) return;
    latestData[0] = String("{\"motor_on\":") + (doc["motor_on"].as<bool>() ? "true" : "false")
                  + ",\"active_devices\":" + String(doc["active_devices"].as<int>()) + "}";
    lastMotorLineMs = millis();
  } else if (strcmp(deviceId, "tank-pump-1") == 0) {
    const char* online = doc["online"] | "";
    const char* ctl    = doc["ctl"]    | "";
    const char* level  = doc["level"]  | "";
    if (strlen(online) != 8 || strlen(ctl) != 8 || strlen(level) != 16) return;

    for (int i = 0; i < 8; i++) {
      char code[3] = { level[2 * i], level[2 * i + 1], '\0' };
      latestData[i + 1] = String("{\"online\":") + (online[i] == '1' ? "true" : "false")
                        + ",\"level_code\":\"" + code
                        + "\",\"ctl_on\":" + (ctl[i] == '1' ? "true" : "false") + "}";
    }
  }
}

// PATCH only ONE changed row each time, motor first
void patchNextChange() {
  if (WiFi.status() != WL_CONNECTED) return;

  // heartbeat: only while the motor board is still sending
  if (savedData[0].length() > 0 && millis() - lastMotorPatchMs >= HEARTBEAT_MS &&
      millis() - lastMotorLineMs < 30000UL) {
    savedData[0] = "";
  }

  for (int i = 0; i < ROWS; i++) {
    if (latestData[i].length() == 0 || latestData[i] == savedData[i]) continue;
    if (failedAt[i] != 0 && millis() - failedAt[i] < RETRY_MS) continue;

    String body = latestData[i];
    if (patchRow(i + 1, body)) {
      savedData[i] = body;
      failedAt[i] = 0;
      if (i == 0) lastMotorPatchMs = millis();
    } else {
      failedAt[i] = millis();
    }
    return;                       // go back and read serial data
  }
}

// ADDED: no restart while the motor runs, or while changes are still waiting to be saved
bool safeToRestart() {
  bool motorFresh = millis() - lastMotorLineMs < 30000UL;
  if (motorFresh && latestData[0].indexOf("\"motor_on\":true") >= 0) return false;
  if (WiFi.status() == WL_CONNECTED) {
    for (int i = 0; i < ROWS; i++) {
      if (latestData[i].length() > 0 && latestData[i] != savedData[i]) return false;
    }
  }
  return true;
}

void loop() {
  wifiReconnectIfNeeded();
  checkScheduledRestart();

  while (Serial.available()) {
    char c = Serial.read();

    if (c == '\n') {
      lineBuf.trim();
      if (lineBuf.length() > 0) storeLine(lineBuf);
      lineBuf = "";
    } else if (c != '\r') {
      lineBuf += c;
      if (lineBuf.length() > 1000) {
        Serial1.println(F("Line buffer overflow, discarding."));
        lineBuf = "";
      }
    }
  }

  patchNextChange();   
}