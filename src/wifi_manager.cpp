#include "wifi_manager.h"
#include "config_manager.h"

// --- Сеть ---
AsyncWebServer server(80);

// --- Состояние ---
volatile bool needUpdateAP = false;

// --- Проверка API токена ---
bool checkApiToken(AsyncWebServerRequest* req) {
  if (!lcfg.adminToken.length()) return true;

  if (req->hasHeader("X-API-Token")) {
    return req->header("X-API-Token") == lcfg.adminToken;
  }

  if (req->hasParam("token")) {
    return req->getParam("token")->value() == lcfg.adminToken;
  }

  return false;
}

// --- Обновление имени AP ---
void updateAPName() {
  String apName = "Aether";

  if (lcfg.deviceName.length() > 0) {
    // Очистка имени от недопустимых символов
    String clean = "";
    for (char c : lcfg.deviceName) {
      if (isalnum(c) || c == '-' || c == '_') {
        clean += c;
      } else if (c == ' ') {
        clean += '-';
      }
    }
    if (clean.length() == 0) clean = "node" + String(ESP.getEfuseMac(), HEX);

    apName = "Aether-" + clean;
  } else {
    // Используем NodeID если имя не установлено
    apName = "Aether-" + String((uint32_t)ESP.getEfuseMac(), HEX);
  }

  Serial.printf("[AP] Updating AP name to: %s\n", apName.c_str());

  // Disconnect all clients (but keep AP running)
  Serial.println("[AP] Step 1: Disconnecting all clients...");
  WiFi.softAPdisconnect(false);  // false = keep AP on
  delay(100);

  // Reconfigure AP with new SSID
  Serial.printf("[AP] Step 2: Reconfiguring AP with new SSID '%s'\n", apName.c_str());
  bool ok = WiFi.softAP(apName.c_str(), "12345678", 1, false);

  if (!ok) {
    Serial.println("[AP] ✗ softAP() failed! Retrying with default channel...");
    delay(200);
    ok = WiFi.softAP(apName.c_str(), "12345678");
  }

  delay(300);

  // Verify SSID changed
  String actual = WiFi.softAPSSID();
  Serial.printf("[AP] Step 3: Verification - Requested: '%s', Actual: '%s'\n", apName.c_str(), actual.c_str());

  if (actual == apName) {
    Serial.printf("[AP] ✓ SUCCESS! SSID='%s', IP=%s, Clients=%d\n",
                  apName.c_str(),
                  WiFi.softAPIP().toString().c_str(),
                  WiFi.softAPgetStationNum());
  } else {
    Serial.printf("[AP] ✗ FAILED! Got SSID: '%s'\n", actual.c_str());
  }
}

// --- Инициализация WiFi ---
void initWiFi() {
  WiFi.mode(WIFI_AP);
  // start AP using configured deviceName (if present) or fallback to NodeID
  updateAPName();
  Serial.print("IP: "); Serial.println(WiFi.softAPIP());
}
