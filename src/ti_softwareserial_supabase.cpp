#include <Arduino.h>
#include <ArduinoJson.h>
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <SoftwareSerial.h>

#define SERIAL_RX_PIN   D1
#define SERIAL_TX_PIN   D2
#define SERIAL_BAUD     9600

#define DEVICE_ID1   110015   
#define DEVICE_ID2   110016   
#define DEVICE_ID3   110017   

#define POLL_INTERVAL_MS        3000UL   
#define HEARTBEAT_INTERVAL_MS  10000UL   
#define HEARTBEAT_VALUE            10    

#define TOKEN_REFRESH_BEFORE_S   120
#define CMD_ACK_TIMEOUT_MS      1200UL   
#define CMD_MAX_RETRIES            3
#define MOTOR_STA_STALE_MS     15000UL 

const char WIFI_SSID[]      = "Airtel_nila_7773_EXT";
const char WIFI_PASS[]      = "air11105";
const char USER_EMAIL[]     = "9630852741@gmail.com";
const char USER_PASS[]      = "123456";
const char SUPABASE_URL[]   = "https://fkgfdgwpqqfxhnyuwtwe.supabase.co";
const char SUPABASE_KEY[]   = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9."
                               "eyJpc3MiOiJzdXBhYmFzZSIsInJlZiI6ImZrZ2ZkZ3dwcXFmeGhueXV3dHdlIiwicm9sZSI6ImFub24iLCJpYXQiOjE3NjAzMzQzNzQsImV4cCI6MjA3NTkxMDM3NH0."
                               "Dn805WO5wyPa25yD5fYYcCzB4TgDbnTCb4zBuCiczZU";

SoftwareSerial linkSerial(SERIAL_RX_PIN, SERIAL_TX_PIN); 
String rxLine;
bool   rxOverflow = false;
#define LINE_MAX_LEN 64

enum CmdPhase { PH_IDLE, PH_WAITING_ACK };

struct RelayChannel {
  uint32_t deviceId;
  int      pinId;          
  String   url;             

  bool     confirmed;
  bool     confirmedKnown;
  CmdPhase phase;
  unsigned long seq;
  unsigned long lastSentMs;
  uint8_t  retries;
  bool     pendingCloudUpdate;   

  String   lastKnownLastChange;  
  unsigned long lastPollMs;
  unsigned long lastHeartbeatMs;
  uint32_t heartBeatCount;
};

RelayChannel relays[3] = {
  { DEVICE_ID1, 1, "", false, false, PH_IDLE, 0, 0, 0, false, "", 0, 0, 0 },
  { DEVICE_ID2, 2, "", false, false, PH_IDLE, 0, 0, 0, false, "", 0, 0, 0 },
  { DEVICE_ID3, 3, "", false, false, PH_IDLE, 0, 0, 0, false, "", 0, 0, 0 },
};

unsigned long globalSeq = 1;
unsigned long lastStaMs = 0;
bool          motorBoardOnline = false;

String        USER_TOKEN      = "";
bool          login_status    = false;
unsigned long tokenExpiresAt  = 0;

unsigned long lastWifiAttemptMs = 0;

void buildUrls() {
  for (int i = 0; i < 3; i++) {
    relays[i].url = String(SUPABASE_URL) +
                    "/rest/v1/pump_motor?device_id=eq." + String(relays[i].deviceId);
  }
}

bool httpPatch(const String &url, const String &body) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cl;
  cl.setInsecure();
  HTTPClient https;
  https.setTimeout(4000);
  if (!https.begin(cl, url)) return false;
  https.addHeader(F("apikey"),        SUPABASE_KEY);
  https.addHeader(F("Authorization"), "Bearer " + USER_TOKEN);
  https.addHeader(F("Content-Type"),  F("application/json"));
  https.addHeader(F("Prefer"),        F("return=minimal"));
  int code = https.sendRequest("PATCH", body);
  https.end();
  Serial.printf("[HTTP] PATCH %d  body=%s\n", code, body.c_str());
  return (code >= 200 && code < 300);
}

bool httpGet(const String &url, String &out) {
  if (WiFi.status() != WL_CONNECTED) return false;
  WiFiClientSecure cl;
  cl.setInsecure();
  HTTPClient https;
  https.setTimeout(4000);
  if (!https.begin(cl, url)) return false;
  https.addHeader(F("apikey"),        SUPABASE_KEY);
  https.addHeader(F("Authorization"), "Bearer " + USER_TOKEN);
  https.addHeader(F("Content-Type"),  F("application/json"));
  int code = https.GET();
  if (code == 200) out = https.getString();
  https.end();
  Serial.printf("[HTTP] GET %d\n", code);
  return (code == 200);
}

void net_login() {
  if (WiFi.status() != WL_CONNECTED) return;
  String authUrl = String(SUPABASE_URL) + "/auth/v1/token?grant_type=password";
  WiFiClientSecure cl;
  cl.setInsecure();
  HTTPClient https;
  https.setTimeout(8000);
  if (!https.begin(cl, authUrl.c_str())) return;
  https.addHeader(F("apikey"),       SUPABASE_KEY);
  https.addHeader(F("Content-Type"), F("application/json"));
  String body = "{\"email\":\"" + String(USER_EMAIL) +
                "\",\"password\":\"" + String(USER_PASS) + "\"}";
  int code = https.POST(body);
  Serial.printf("[AUTH] Login HTTP %d\n", code);
  if (code == 200) {
    String respBody = https.getString();
    Serial.printf("[AUTH] Raw response length: %u bytes, free heap: %u\n",
                  respBody.length(), ESP.getFreeHeap());

    StaticJsonDocument<64> filter;   
    filter["access_token"] = true;
    filter["expires_in"]   = true;

 
    DynamicJsonDocument doc(4096);
    DeserializationError err = deserializeJson(
        doc, respBody, DeserializationOption::Filter(filter));

    if (err) {
      Serial.printf("[AUTH] JSON parse error: %s (response was %u bytes)\n",
                    err.c_str(), respBody.length());
      login_status = false;
    } else if (!doc["access_token"].is<const char *>()) {
      Serial.println(F("[AUTH] access_token missing from response"));
      login_status = false;
    } else {
      USER_TOKEN     = doc["access_token"].as<String>();
      unsigned long expiresIn = doc["expires_in"] | 3600UL;
      tokenExpiresAt = millis() + ((expiresIn - TOKEN_REFRESH_BEFORE_S) * 1000UL);
      login_status   = true;
      Serial.printf("[AUTH] OK - token expires in %lu s\n", expiresIn);
    }
  } else {
    login_status = false;
    Serial.println(F("[AUTH] Login failed"));
  }
  https.end();
}

void checkTokenRefresh() {
  if (!login_status) return;
  if (millis() >= tokenExpiresAt) {
    Serial.println(F("[AUTH] Token expiring - re-logging in"));
    login_status = false;
    net_login();
  }
}

void net_wifiReconnectIfNeeded() {
  if (WiFi.status() == WL_CONNECTED) return;
  unsigned long now = millis();
  if (now - lastWifiAttemptMs < 30000) return;
  lastWifiAttemptMs = now;
  Serial.println(F("[WIFI] Reconnecting (non-blocking)"));
  WiFi.disconnect();
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

uint8_t xorChecksum(const String &s) {
  uint8_t c = 0;
  for (size_t i = 0; i < s.length(); i++) c ^= (uint8_t)s[i];
  return c;
}

void sendFrame(const String &payload) {
  char cks[3];
  snprintf(cks, sizeof(cks), "%02X", xorChecksum(payload));
  linkSerial.print(payload);
  linkSerial.print('*');
  linkSerial.print(cks);
  linkSerial.print('\n');
}

void sendSetCommand(RelayChannel &ch, bool desired) {
  String p = "SET,";
  p += ch.pinId; p += ",";
  p += (desired ? "1" : "0"); p += ",";
  p += ch.seq;
  sendFrame(p);
  ch.lastSentMs = millis();
  Serial.printf("[LINK] -> SET pin_id=%d state=%d seq=%lu (retry %u)\n",
                ch.pinId, desired, ch.seq, ch.retries);
}

RelayChannel *channelForPinId(int pinId) {
  for (int i = 0; i < 3; i++) if (relays[i].pinId == pinId) return &relays[i];
  return nullptr;
}

bool pendingDesired[3] = { false, false, false };

void onAckReceived(int pinId, bool state, unsigned long seq) {
  RelayChannel *ch = channelForPinId(pinId);
  if (!ch) return;
  if (ch->phase != PH_WAITING_ACK || seq != ch->seq) {
    Serial.println(F("[LINK] Stale/unmatched ACK ignored"));
    return;
  }
  ch->phase = PH_IDLE;
  ch->retries = 0;
  if (!ch->confirmedKnown || ch->confirmed != state) {
    ch->confirmed = state;
    ch->confirmedKnown = true;
    ch->pendingCloudUpdate = true;
  }
  Serial.printf("[LINK] <- ACK pin_id=%d state=%d seq=%lu\n", pinId, state, seq);
}

void onStatusReceived(bool d1, bool d2, bool d3) {
  bool states[3] = { d1, d2, d3 };
  for (int i = 0; i < 3; i++) {
    RelayChannel &ch = relays[i];
    if (!ch.confirmedKnown || ch.confirmed != states[i]) {
      ch.confirmed = states[i];
      ch.confirmedKnown = true;
      ch.pendingCloudUpdate = true;
    }
  }
  lastStaMs = millis();
  if (!motorBoardOnline) {
    motorBoardOnline = true;
    Serial.println(F("[LINK] Motor board is ONLINE"));
  }
}

bool parseLine(const String &line) {
  int starIdx = line.lastIndexOf('*');
  if (starIdx < 0 || starIdx + 3 > (int)line.length()) return false;

  String payload = line.substring(0, starIdx);
  String cksumHex = line.substring(starIdx + 1);
  cksumHex.trim();
  uint8_t expected = (uint8_t)strtoul(cksumHex.c_str(), nullptr, 16);
  if (xorChecksum(payload) != expected) {
    Serial.println(F("[LINK] Checksum mismatch - dropping frame"));
    return false;
  }

  if (payload.startsWith("ACK,")) {
    int p1 = payload.indexOf(',', 4);
    int p2 = (p1 > 0) ? payload.indexOf(',', p1 + 1) : -1;
    if (p1 < 0 || p2 < 0) return false;
    int pinId = payload.substring(4, p1).toInt();
    int st    = payload.substring(p1 + 1, p2).toInt();
    unsigned long seq = payload.substring(p2 + 1).toInt();
    onAckReceived(pinId, st == 1, seq);
    return true;
  }

  if (payload.startsWith("STA,")) {
    int idx = 4;
    int commas[3];
    int found = 0;
    for (int i = idx; i < (int)payload.length() && found < 3; i++) {
      if (payload[i] == ',') commas[found++] = i;
    }
    if (found < 3) return false;
    bool d1 = payload.substring(idx, commas[0]).toInt() == 1;
    bool d2 = payload.substring(commas[0] + 1, commas[1]).toInt() == 1;
    bool d3 = payload.substring(commas[1] + 1, commas[2]).toInt() == 1;
    onStatusReceived(d1, d2, d3);
    return true;
  }

  return false;
}

void pollLinkSerial() {
  while (linkSerial.available()) {
    char c = (char)linkSerial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      if (!rxOverflow && rxLine.length() > 0) parseLine(rxLine);
      rxLine = "";
      rxOverflow = false;
      continue;
    }
    if (rxLine.length() >= LINE_MAX_LEN - 1) { rxOverflow = true; continue; }
    rxLine += c;
  }

  if (motorBoardOnline && (millis() - lastStaMs > MOTOR_STA_STALE_MS)) {
    motorBoardOnline = false;
    Serial.println(F("[LINK] Motor board appears OFFLINE (no status frames)"));
  }
}

void serviceCommandStateMachine() {
  unsigned long now = millis();
  for (int i = 0; i < 3; i++) {
    RelayChannel &ch = relays[i];
    if (ch.phase != PH_WAITING_ACK) continue;
    if (now - ch.lastSentMs < CMD_ACK_TIMEOUT_MS) continue;

    if (ch.retries < CMD_MAX_RETRIES) {
      ch.retries++;
      sendSetCommand(ch, pendingDesired[i]);
    } else {
      Serial.printf("[LINK] pin_id=%d gave up after %u retries - motor board unreachable\n",
                    ch.pinId, ch.retries);
      ch.phase = PH_IDLE;
      ch.retries = 0;
    }
  }
}

void net_pollChannel(RelayChannel &ch, int idx) {
  if (!login_status || WiFi.status() != WL_CONNECTED) return;

  String lightUrl = ch.url + "&select=last_change";
  String lresp;
  if (!httpGet(lightUrl, lresp)) return;

  StaticJsonDocument<256> ldoc;
  DeserializationError lerr = deserializeJson(ldoc, lresp);
  if (lerr) {
    Serial.printf("[NET] light-poll JSON error: %s\n", lerr.c_str());
    return;
  }
  const char *lastChange = ldoc[0]["last_change"] | "";
  String newVal = String(lastChange);
  bool changed = (strlen(lastChange) == 0) || (newVal != ch.lastKnownLastChange);
  if (!changed) return;
  ch.lastKnownLastChange = newVal;


  String dataUrl = ch.url + "&select=state,ack";
  String resp;
  if (!httpGet(dataUrl, resp)) return;

  StaticJsonDocument<128> doc;
  DeserializationError err = deserializeJson(doc, resp);
  if (err) {
    Serial.printf("[NET] full-fetch JSON error: %s (response was %u bytes)\n",
                  err.c_str(), resp.length());
    return;
  }
  if (!doc[0].is<JsonObject>()) return;

  int state = doc[0]["state"] | 0;
  int ack   = doc[0]["ack"]   | 0;

  if (ack == 1 && ch.phase == PH_IDLE) {
    bool desired = (state == 1);
    pendingDesired[idx] = desired;
    ch.seq     = globalSeq++;
    ch.retries = 0;
    ch.phase   = PH_WAITING_ACK;
    sendSetCommand(ch, desired);
  }
}

void net_pushConfirmed(RelayChannel &ch) {
  if (!login_status || WiFi.status() != WL_CONNECTED) return;
  if (!ch.pendingCloudUpdate) return;

  String body = "{\"device_state\":" + String(ch.confirmed ? 1 : 0) +
                ",\"state\":"        + String(ch.confirmed ? 1 : 0) +
                ",\"ack\":0}";
  if (httpPatch(ch.url, body)) {
    ch.pendingCloudUpdate = false;
  }
}

void net_pushHeartbeat(RelayChannel &ch) {
  if (!login_status || WiFi.status() != WL_CONNECTED) return;

  String body = "{\"heart_beat_count\":" + String(HEARTBEAT_VALUE) + "}";
  httpPatch(ch.url, body);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n=== Supabase Board (3-device bridge) ==="));

  buildUrls();

  linkSerial.begin(SERIAL_BAUD);
  rxLine.reserve(LINE_MAX_LEN);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print(F("[WIFI] Connecting"));
  unsigned long t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) {
    delay(400);
    Serial.print(F("."));
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\n[WIFI] Connected - IP: %s\n", WiFi.localIP().toString().c_str());
    net_login();
  } else {
    Serial.println(F("\n[WIFI] Failed - will retry in loop"));
  }

  unsigned long now = millis();
  for (int i = 0; i < 3; i++) {
    relays[i].lastPollMs      = now - (i * (POLL_INTERVAL_MS / 3));
    relays[i].lastHeartbeatMs = now;
  }

  Serial.println(F("[BOOT] Setup done"));
}

void loop() {
  pollLinkSerial();
  serviceCommandStateMachine();

  net_wifiReconnectIfNeeded();

  if (WiFi.status() == WL_CONNECTED) {
    if (!login_status) net_login();
    else checkTokenRefresh();
  }

  unsigned long now = millis();

  for (int i = 0; i < 3; i++) {
    RelayChannel &ch = relays[i];

    if (login_status && (now - ch.lastPollMs >= POLL_INTERVAL_MS)) {
      ch.lastPollMs = now;
      net_pollChannel(ch, i);
    }

    net_pushConfirmed(ch);

    if (login_status && (now - ch.lastHeartbeatMs >= HEARTBEAT_INTERVAL_MS)) {
      ch.lastHeartbeatMs = now;
      net_pushHeartbeat(ch);
    }
  }

  delay(20); 
}
