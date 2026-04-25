#include "web_server.h"
#include "config_manager.h"
#include "wifi_manager.h"
#include "lora_manager.h"
#include "oled_manager.h"

#ifdef ENABLE_OLED
#include <Wire.h>
#endif

// --- WebSocket ---
AsyncWebSocket ws("/ws");

// --- CORS helper ---
static void addCorsHeaders(AsyncWebServerResponse* response) {
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
  response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization, X-API-Token");
}

// --- API: Статистика ---
void handleGetStats(AsyncWebServerRequest* req) {
  JsonDocument doc;
  doc["tx"]   = stats.txPackets;
  doc["rx"]   = stats.rxPackets;
  doc["crc"]  = stats.crcErrors;
  doc["ws"]   = ws.count();
  doc["node"] = String((uint32_t)ESP.getEfuseMac(), HEX);
  String out; serializeJson(doc, out);
  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
  addCorsHeaders(response);
  req->send(response);
}

// --- API: Конфиг ---
void handleGetConfig(AsyncWebServerRequest* req) {
  JsonDocument doc;
  doc["freq"] = lcfg.freq;
  doc["bw"]   = lcfg.bw;
  doc["sf"]   = lcfg.sf;
  doc["cr"]   = lcfg.cr;
  doc["sync"] = lcfg.syncWord;
  doc["pwr"]  = lcfg.power;
  if (lcfg.adminToken.length()) doc["token"] = lcfg.adminToken.c_str();
  if (lcfg.deviceName.length()) doc["name"] = lcfg.deviceName.c_str();

  // Load avatar from LittleFS if exists
  if (LittleFS.exists("/avatar.b64")) {
    File avatarFile = LittleFS.open("/avatar.b64", "r");
    if (avatarFile && avatarFile.size() > 0 && avatarFile.size() < 1024*64) {
      String avatarData = avatarFile.readString();
      if (avatarData.length() > 0) {
        doc["avatar"] = avatarData.c_str();
      }
    }
    if (avatarFile) avatarFile.close();
  }

  String out; serializeJson(doc, out);
  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
  addCorsHeaders(response);
  req->send(response);
}

// --- API: Установка конфига ---
void handleSetConfig(AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total) {
  static String body;
  if (index == 0) body = "";
  body += String((const char*)data, len);
  if (index + len < total) return;

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, body);
  body = "";
  if (err) {
    AsyncWebServerResponse* errorResponse = req->beginResponse(400, "application/json", "{\"error\":\"bad json\"}");
    addCorsHeaders(errorResponse);
    req->send(errorResponse);
    return;
  }

  lcfg.freq     = doc["freq"] | lcfg.freq;
  lcfg.bw       = doc["bw"]   | lcfg.bw;
  lcfg.sf       = doc["sf"]   | lcfg.sf;
  lcfg.cr       = doc["cr"]   | lcfg.cr;
  lcfg.syncWord = doc["sync"] | lcfg.syncWord;
  lcfg.power    = doc["pwr"]  | lcfg.power;
  if (doc["token"].is<const char*>()) lcfg.adminToken = String((const char*)doc["token"]);
  if (doc["name"].is<const char*>()) {
    lcfg.deviceName = String((const char*)doc["name"]);
    needUpdateAP = true;
  }

  saveConfig();

  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"ok\":true}");
  addCorsHeaders(response);
  req->send(response);
}

// --- OTA загрузка ---
void handleOTAUpload(AsyncWebServerRequest* request, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
  if (!index) {
    Serial.printf("OTA start: %s\n", filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
      AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update begin failed");
      addCorsHeaders(errorResponse);
      request->send(errorResponse);
      return;
    }
  }
  if (Update.write(data, len) != len) {
    Update.printError(Serial);
    AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update write failed");
    addCorsHeaders(errorResponse);
    request->send(errorResponse);
    return;
  }
  if (final) {
    if (Update.end(true)) {
      Serial.printf("OTA success: %u bytes\n", index + len);
      AsyncWebServerResponse* response = request->beginResponse(200, "text/plain", "OK");
      addCorsHeaders(response);
      request->send(response);
      delay(500);
      ESP.restart();
    } else {
      Update.printError(Serial);
      AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update end failed");
      addCorsHeaders(errorResponse);
      request->send(errorResponse);
    }
  }
}

// --- Настройка веб-сервера ---
void setupWebServer() {
  // CORS preflight handler for all API routes
  server.on(".*", HTTP_OPTIONS, [](AsyncWebServerRequest* req) {
    AsyncWebServerResponse* response = req->beginResponse(200);
    addCorsHeaders(response);
    req->send(response);
  });

  // Static files
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/index.html", "text/html");
    addCorsHeaders(response);
    r->send(response);
  });
  server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/style.css", "text/css");
    addCorsHeaders(response);
    r->send(response);
  });
  server.on("/app.js", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/app.js", "text/javascript");
    addCorsHeaders(response);
    r->send(response);
  });

  // API endpoints
  server.on("/api/stats", HTTP_GET, handleGetStats);
  server.on("/api/config", HTTP_GET, handleGetConfig);

#ifdef ENABLE_OLED
  // OLED diagnostics endpoint
  server.on("/api/oled", HTTP_GET, [](AsyncWebServerRequest* req) {
    JsonDocument doc;
    doc["initialized"] = oledInitialized;
    doc["i2c_sda"] = 17;
    doc["i2c_scl"] = 18;
    doc["address"] = 0x3C;

    Wire.beginTransmission(0x3C);
    byte error = Wire.endTransmission();
    doc["i2c_error"] = error;
    doc["i2c_connected"] = (error == 0);

    JsonArray devices = doc["i2c_devices"].to<JsonArray>();
    for (byte addr = 1; addr < 127; addr++) {
      Wire.beginTransmission(addr);
      error = Wire.endTransmission();
      if (error == 0) {
        devices.add(addr);
      }
    }

    String out;
    serializeJson(doc, out);
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
    addCorsHeaders(response);
    req->send(response);
  });
#endif

  // System information endpoint
  server.on("/api/system", HTTP_GET, [](AsyncWebServerRequest* req) {
    JsonDocument doc;

    doc["freeHeap"] = ESP.getFreeHeap() / 1024;
    doc["totalHeap"] = ESP.getHeapSize() / 1024;
    doc["uptime"] = millis() / 1000;
    doc["temperature"] = temperatureRead();

    float battery = analogRead(1) * 3.3 / 4095 * 2;
    if (battery > 2.5 && battery < 4.5) {
      doc["battery"] = battery;
    } else {
      doc["battery"] = nullptr;
    }

    String out;
    serializeJson(doc, out);
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
    addCorsHeaders(response);
    req->send(response);
  });

  // Device restart endpoint
  server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest* req) {
    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      addCorsHeaders(errorResponse);
      req->send(errorResponse);
      return;
    }

    Serial.println("[SYSTEM] Restart command received");
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"status\":\"restarting\"}");
    addCorsHeaders(response);
    req->send(response);
    delay(100);
    ESP.restart();
  });

  // Clear all data endpoint
  server.on("/api/clear", HTTP_POST, [](AsyncWebServerRequest* req) {
    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      addCorsHeaders(errorResponse);
      req->send(errorResponse);
      return;
    }

    Serial.println("[SYSTEM] Clear data command received");

    if (LittleFS.exists("/config.json")) {
      LittleFS.remove("/config.json");
    }
    if (LittleFS.exists("/avatar.b64")) {
      LittleFS.remove("/avatar.b64");
    }

    lcfg.freq = DEFAULT_LORA_FREQ;
    lcfg.bw = DEFAULT_LORA_BW;
    lcfg.sf = DEFAULT_LORA_SF;
    lcfg.cr = DEFAULT_LORA_CR;
    lcfg.syncWord = DEFAULT_LORA_SYNC_WORD;
    lcfg.power = DEFAULT_LORA_PWR;
    lcfg.adminToken = "";
    lcfg.deviceName = "";

    stats.txPackets = 0;
    stats.rxPackets = 0;
    stats.crcErrors = 0;
    stats.wsClients = 0;

    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"status\":\"cleared\"}");
    addCorsHeaders(response);
    req->send(response);
    delay(100);
    ESP.restart();
  });

  server.on("/api/config", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) {
        AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
        addCorsHeaders(errorResponse);
        req->send(errorResponse);
        return;
      }
    },
    nullptr,
    handleSetConfig
  );

  // Endpoint to set profile (device name) - updates Wi-Fi SSID
  server.on("/api/profile", HTTP_POST, [](AsyncWebServerRequest* req) {
    Serial.println("[PROFILE] POST /api/profile");

    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      addCorsHeaders(errorResponse);
      req->send(errorResponse);
      return;
    }

    String newName = "";
    String avatarBase64 = "";

    if (req->hasParam("name", true, true)) {
      newName = req->getParam("name", true, true)->value();
    } else if (req->hasParam("name", true)) {
      newName = req->getParam("name", true)->value();
    } else if (req->hasParam("name", false)) {
      newName = req->getParam("name", false)->value();
    }

    if (req->hasParam("avatar", true, true)) {
      avatarBase64 = req->getParam("avatar", true, true)->value();
    }

    String safe = "";
    for (char c : newName) {
      if (isalnum(c) || c == '-' || c == '_') {
        safe += c;
      } else if (c == ' ') {
        safe += '-';
      }
    }
    if (safe.length() == 0) safe = "node" + String((uint32_t)ESP.getEfuseMac(), HEX);

    lcfg.deviceName = safe;

    if (avatarBase64.length() > 0) {
      File avatarFile = LittleFS.open("/avatar.b64", "w");
      if (avatarFile) {
        avatarFile.print(avatarBase64);
        avatarFile.close();
      }
    }

    if (!saveConfig()) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(500, "application/json", "{\"error\":\"save failed\"}");
      addCorsHeaders(errorResponse);
      req->send(errorResponse);
      return;
    }

    needUpdateAP = true;

    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"ok\":true}");
    addCorsHeaders(response);
    req->send(response);
  });

  server.on("/update", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) {
        AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
        addCorsHeaders(errorResponse);
        req->send(errorResponse);
        return;
      }
    },
    handleOTAUpload,
    nullptr
  );

  // WebSocket event handler
  ws.onEvent([](AsyncWebSocket* server, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data, size_t len) {
    if (type == WS_EVT_CONNECT) {
      Serial.printf("[WS] Client #%u connected\n", client->id());
      stats.wsClients = server->count();
    } else if (type == WS_EVT_DISCONNECT) {
      Serial.printf("[WS] Client #%u disconnected\n", client->id());
      stats.wsClients = server->count();
    }
  });

  server.addHandler(&ws);
  server.begin();
}
