#include "supabase_client.h"

#include <ArduinoJson.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266WiFi.h>
#include <WiFiClientSecureBearSSL.h>

#include "app_config.h"
#include "secrets.h"
#include "time_service.h"
#include "tls_cert.h"

namespace {

BearSSL::X509List trustAnchor(SUPABASE_ROOT_CA);

void configureSecureClient(BearSSL::WiFiClientSecure &client) {
  client.setTrustAnchors(&trustAnchor);
  client.setTimeout(Config::HTTP_CONNECT_TIMEOUT_MS);
}

bool validStartTime(const char *value, uint8_t &hour, uint8_t &minute) {
  if (value == nullptr || strlen(value) < 5 || value[2] != ':' ||
      !isDigit(value[0]) || !isDigit(value[1]) ||
      !isDigit(value[3]) || !isDigit(value[4])) {
    return false;
  }

  hour = static_cast<uint8_t>((value[0] - '0') * 10 + value[1] - '0');
  minute = static_cast<uint8_t>((value[3] - '0') * 10 + value[4] - '0');
  return hour <= 23 && minute <= 59;
}

}  // namespace

void SupabaseClient::begin() {
  const String base(Secrets::SUPABASE_URL);
  deviceUrl_ = base + "/rest/v1/device?device_id=eq." +
               String(Config::DEVICE_ID) + "&select=state_1,state_2";
  schedulesUrl_ = base + "/rest/v1/device_seq?device_id=eq." +
                  String(Config::DEVICE_ID) +
                  "&select=seq_id,duration,start_offset_sec,sch_enable,"
                  "sch(start,duration)&order=seq_id";
  commandRpcUrl_ = base + "/rest/v1/rpc/set_device_command";
  reportRpcUrl_ = base + "/rest/v1/rpc/report_device_state";

  WiFi.mode(WIFI_STA);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(Secrets::WIFI_SSID, Secrets::WIFI_PASSWORD);
  lastWifiAttemptMs_ = millis();
}

bool SupabaseClient::service(bool tlsClockReady) {
  const uint32_t nowMs = millis();

  if (WiFi.status() != WL_CONNECTED) {
    reachable_ = false;
    authenticated_ = false;
    if (nowMs - lastWifiAttemptMs_ >= Config::WIFI_RETRY_INTERVAL_MS) {
      lastWifiAttemptMs_ = nowMs;
      Serial.println(F("[WIFI] Starting reconnect"));
      WiFi.disconnect();
      WiFi.begin(Secrets::WIFI_SSID, Secrets::WIFI_PASSWORD);
    }
    return false;
  }

  if (!tlsClockReady) {
    return false;
  }

  if (lastReachabilityCheckMs_ == 0 ||
      nowMs - lastReachabilityCheckMs_ >=
          Config::INTERNET_CHECK_INTERVAL_MS) {
    lastReachabilityCheckMs_ = nowMs;
    reachable_ = checkReachability();
    return true;
  }

  if (!reachable_) {
    return false;
  }

  if (tokenNeedsRefresh()) {
    authenticated_ = false;
  }

  if (!authenticated_ &&
      (lastLoginAttemptMs_ == 0 ||
       nowMs - lastLoginAttemptMs_ >= Config::LOGIN_RETRY_INTERVAL_MS)) {
    lastLoginAttemptMs_ = nowMs;
    login();
    return true;
  }
  return false;
}

bool SupabaseClient::wifiConnected() const {
  return WiFi.status() == WL_CONNECTED;
}

bool SupabaseClient::ready() const {
  return wifiConnected() && reachable_ && authenticated_;
}

bool SupabaseClient::pollCommand(int &state1, int &state2) {
  String response;
  if (!get(deviceUrl_, response)) {
    return false;
  }

  JsonDocument document;
  const DeserializationError error = deserializeJson(document, response);
  if (error || !document.is<JsonArray>() || document.size() != 1) {
    Serial.println(F("[CLOUD] Device row missing or invalid"));
    return false;
  }

  const int parsedState1 = document[0]["state_1"] | -1;
  const int parsedState2 = document[0]["state_2"] | -1;
  if ((parsedState1 != 0 && parsedState1 != 1) ||
      (parsedState2 != 0 && parsedState2 != 1)) {
    Serial.println(F("[CLOUD] Invalid command state"));
    return false;
  }

  state1 = parsedState1;
  state2 = parsedState2;
  return true;
}

bool SupabaseClient::fetchSchedules(const TimeService &timeService,
                                    ScheduleEntry *entries,
                                    uint8_t &count) {
  count = 0;
  String response;
  if (!get(schedulesUrl_, response)) {
    return false;
  }

  JsonDocument document;
  const DeserializationError error = deserializeJson(document, response);
  if (error || !document.is<JsonArray>()) {
    Serial.println(F("[CLOUD] Schedule JSON invalid"));
    return false;
  }

  const uint32_t currentTime = timeService.now();
  for (JsonObject row : document.as<JsonArray>()) {
    if (count >= Config::MAX_SCHEDULES) {
      break;
    }

    JsonObject schedule = row["sch"];
    if (schedule.isNull()) {
      continue;
    }

    uint8_t hour = 0;
    uint8_t minute = 0;
    if (!validStartTime(schedule["start"] | nullptr, hour, minute)) {
      Serial.println(F("[CLOUD] Ignoring invalid schedule start"));
      continue;
    }

    const int64_t durationMinutes =
        row["duration"] | (schedule["duration"] | 0);
    const int64_t offsetSeconds = row["start_offset_sec"] | 0;
    if (durationMinutes <= 0 || durationMinutes > 24 * 60 ||
        offsetSeconds < -86400 || offsetSeconds > 86400) {
      Serial.println(F("[CLOUD] Ignoring invalid schedule duration/offset"));
      continue;
    }

    uint32_t startUnix = timeService.dailyTime(
        hour, minute, static_cast<int32_t>(offsetSeconds));
    const uint64_t durationSeconds =
        static_cast<uint64_t>(durationMinutes) * 60ULL;

    // Keep a schedule that began yesterday active after midnight.
    if (startUnix > currentTime && startUnix >= 86400UL) {
      const uint32_t previousStart = startUnix - 86400UL;
      if (static_cast<uint64_t>(previousStart) + durationSeconds >
          currentTime) {
        startUnix = previousStart;
      }
    }

    const uint64_t stopUnix =
        static_cast<uint64_t>(startUnix) + durationSeconds;
    ScheduleEntry &entry = entries[count];
    entry.sequenceId = row["seq_id"] | -1;
    entry.startUnix = startUnix;
    entry.stopUnix =
        stopUnix <= UINT32_MAX ? static_cast<uint32_t>(stopUnix) : 0;
    entry.enabled = row["sch_enable"] | false;
    entry.valid = entry.sequenceId >= 0 &&
                  entry.startUnix > 1000000000UL &&
                  entry.stopUnix > entry.startUnix;
    ++count;
  }

  return true;
}

bool SupabaseClient::setDeviceCommand(int state1, int state2) {
  JsonDocument document;
  document["p_device_id"] = Config::DEVICE_ID;
  document["p_state_1"] = state1;
  document["p_state_2"] = state2;
  String body;
  serializeJson(document, body);
  return post(commandRpcUrl_, body);
}

bool SupabaseClient::reportDeviceState(bool motorOn,
                                       const String &lastError) {
  JsonDocument document;
  document["p_device_id"] = Config::DEVICE_ID;
  document["p_device_state"] = motorOn ? 1 : 0;
  document["p_online"] = 10;
  document["p_firmware_version"] = Config::FIRMWARE_VERSION;
  document["p_mac_address"] = WiFi.macAddress();
  if (lastError.isEmpty()) {
    document["p_last_error"] = nullptr;
  } else {
    document["p_last_error"] = lastError;
  }

  String body;
  serializeJson(document, body);
  return post(reportRpcUrl_, body);
}

bool SupabaseClient::checkReachability() {
  BearSSL::WiFiClientSecure client;
  configureSecureClient(client);
  HTTPClient http;
  http.setTimeout(Config::HTTP_RESPONSE_TIMEOUT_MS);

  const String url =
      String(Secrets::SUPABASE_URL) + "/auth/v1/health";
  if (!http.begin(client, url)) {
    return false;
  }
  http.addHeader(F("apikey"), Secrets::SUPABASE_ANON_KEY);
  const int code = http.GET();
  http.end();
  Serial.printf("[CLOUD] Reachability HTTP %d\n", code);
  return code >= 200 && code < 500;
}

bool SupabaseClient::login() {
  BearSSL::WiFiClientSecure client;
  configureSecureClient(client);
  HTTPClient http;
  http.setTimeout(Config::HTTP_RESPONSE_TIMEOUT_MS);

  const String url =
      String(Secrets::SUPABASE_URL) +
      "/auth/v1/token?grant_type=password";
  if (!http.begin(client, url)) {
    return false;
  }
  http.addHeader(F("apikey"), Secrets::SUPABASE_ANON_KEY);
  http.addHeader(F("Content-Type"), F("application/json"));

  JsonDocument request;
  request["email"] = Secrets::DEVICE_EMAIL;
  request["password"] = Secrets::DEVICE_PASSWORD;
  String body;
  serializeJson(request, body);

  const int code = http.POST(body);
  if (code == 200) {
    JsonDocument filter;
    filter["access_token"] = true;
    filter["expires_in"] = true;
    JsonDocument response;
    const DeserializationError error = deserializeJson(
        response, http.getStream(), DeserializationOption::Filter(filter));
    if (!error && response["access_token"].is<const char *>()) {
      accessToken_ = response["access_token"].as<String>();
      const uint32_t expiresSeconds = response["expires_in"] | 3600UL;
      const uint32_t usableSeconds =
          expiresSeconds > Config::TOKEN_REFRESH_BEFORE_SECONDS
              ? expiresSeconds - Config::TOKEN_REFRESH_BEFORE_SECONDS
              : (expiresSeconds >= 2 ? expiresSeconds / 2 : 1);
      tokenIssuedMs_ = millis();
      tokenLifetimeMs_ = usableSeconds * 1000UL;
      authenticated_ = true;
      Serial.println(F("[AUTH] Login successful"));
    } else {
      authenticated_ = false;
      Serial.printf("[AUTH] Invalid response: %s\n", error.c_str());
    }
  } else {
    authenticated_ = false;
    Serial.printf("[AUTH] Login HTTP %d\n", code);
  }
  http.end();
  return authenticated_;
}

bool SupabaseClient::get(const String &url, String &response) {
  if (!ready()) {
    return false;
  }

  BearSSL::WiFiClientSecure client;
  configureSecureClient(client);
  HTTPClient http;
  http.setTimeout(Config::HTTP_RESPONSE_TIMEOUT_MS);
  if (!http.begin(client, url)) {
    return false;
  }
  http.addHeader(F("apikey"), Secrets::SUPABASE_ANON_KEY);
  http.addHeader(F("Authorization"), "Bearer " + accessToken_);
  const int code = http.GET();
  if (code == 200) {
    response = http.getString();
  }
  handleHttpStatus(code);
  http.end();
  return code == 200;
}

bool SupabaseClient::post(const String &url, const String &body) {
  if (!ready()) {
    return false;
  }

  BearSSL::WiFiClientSecure client;
  configureSecureClient(client);
  HTTPClient http;
  http.setTimeout(Config::HTTP_RESPONSE_TIMEOUT_MS);
  if (!http.begin(client, url)) {
    return false;
  }
  http.addHeader(F("apikey"), Secrets::SUPABASE_ANON_KEY);
  http.addHeader(F("Authorization"), "Bearer " + accessToken_);
  http.addHeader(F("Content-Type"), F("application/json"));
  http.addHeader(F("Prefer"), F("return=minimal"));
  const int code = http.POST(body);
  handleHttpStatus(code);
  http.end();
  return code >= 200 && code < 300;
}

void SupabaseClient::handleHttpStatus(int statusCode) {
  if (statusCode == HTTP_CODE_UNAUTHORIZED ||
      statusCode == HTTP_CODE_FORBIDDEN) {
    authenticated_ = false;
  }
  if (statusCode < 0) {
    reachable_ = false;
  }
}

bool SupabaseClient::tokenNeedsRefresh() const {
  return authenticated_ && tokenLifetimeMs_ > 0 &&
         millis() - tokenIssuedMs_ >= tokenLifetimeMs_;
}
