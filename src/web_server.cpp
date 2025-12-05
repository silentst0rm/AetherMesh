#include "web_server.h"
#include "config_manager.h"
#include "wifi_manager.h"
#include "lora_manager.h"

#ifdef ENABLE_OLED
#include <Wire.h>
#endif

#define JSON_CAP 1024

// --- WebSocket ---
AsyncWebSocket ws("/ws");

// --- API: Статистика ---
void handleGetStats(AsyncWebServerRequest* req) {
  StaticJsonDocument<JSON_CAP> doc;
  doc["tx"]   = stats.txPackets;
  doc["rx"]   = stats.rxPackets;
  doc["crc"]  = stats.crcErrors;
  doc["ws"]   = ws.count();
  doc["node"] = String((uint32_t)ESP.getEfuseMac(), HEX);
  String out; serializeJson(doc, out);
  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
  response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
  req->send(response);
}

// --- API: Конфиг ---
void handleGetConfig(AsyncWebServerRequest* req) {
  StaticJsonDocument<JSON_CAP> doc;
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
    if (avatarFile && avatarFile.size() > 0 && avatarFile.size() < 1024*64) {  // Max 64KB
      String avatarData = avatarFile.readString();
      if (avatarData.length() > 0) {
        doc["avatar"] = avatarData.c_str();
      }
    }
    if (avatarFile) avatarFile.close();
  }

  String out; serializeJson(doc, out);
  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
  response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
  req->send(response);
}

// --- API: Установка конфига ---
void handleSetConfig(AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total) {
  static String body;
  body += String((const char*)data, len);
  if (index + len < total) return;

  StaticJsonDocument<JSON_CAP> doc;
  DeserializationError err = deserializeJson(doc, body);
  body = "";
  if (err) {
    AsyncWebServerResponse* errorResponse = req->beginResponse(400, "application/json", "{\"error\":\"bad json\"}");
    errorResponse->addHeader("Access-Control-Allow-Origin", "*");
    errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(errorResponse);
    return;
  }

  lcfg.freq     = doc["freq"] | lcfg.freq;
  lcfg.bw       = doc["bw"]   | lcfg.bw;
  lcfg.sf       = doc["sf"]   | lcfg.sf;
  lcfg.cr       = doc["cr"]   | lcfg.cr;
  lcfg.syncWord = doc["sync"] | lcfg.syncWord;
  lcfg.power    = doc["pwr"]  | lcfg.power;
  if (doc.containsKey("token")) lcfg.adminToken = String((const char*)doc["token"]);

  saveConfig();
  // Note: initRadio() should be called from main loop or after config change

  AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"ok\":true}");
  response->addHeader("Access-Control-Allow-Origin", "*");
  response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
  response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
  req->send(response);
}

// --- OTA загрузка ---
void handleOTAUpload(AsyncWebServerRequest* request, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
  if (!index) {
    Serial.printf("OTA start: %s\n", filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
      AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update begin failed");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      request->send(errorResponse);
      return;
    }
  }
  if (Update.write(data, len) != len) {
    Update.printError(Serial);
    AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update write failed");
    errorResponse->addHeader("Access-Control-Allow-Origin", "*");
    errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    request->send(errorResponse);
    return;
  }
  if (final) {
    if (Update.end(true)) {
      Serial.printf("OTA success: %u bytes\n", index + len);
      AsyncWebServerResponse* response = request->beginResponse(200, "text/plain", "OK");
      response->addHeader("Access-Control-Allow-Origin", "*");
      response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      request->send(response);
      delay(500);
      ESP.restart();
    } else {
      Update.printError(Serial);
      AsyncWebServerResponse* errorResponse = request->beginResponse(500, "text/plain", "Update end failed");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      request->send(errorResponse);
    }
  }
}

// --- Настройка веб-сервера ---
void setupWebServer() {
  // CORS preflight handler for all API routes
  server.on(".*", HTTP_OPTIONS, [](AsyncWebServerRequest* req) {
    AsyncWebServerResponse* response = req->beginResponse(200);
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);
  });

  // Static files
  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/index.html", "text/html");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    r->send(response);
  });
  server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/style.css", "text/css");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    r->send(response);
  });
  server.on("/app.js", HTTP_GET, [](AsyncWebServerRequest* r) {
    AsyncWebServerResponse* response = r->beginResponse(LittleFS, "/app.js", "text/javascript");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    r->send(response);
  });

  // API endpoints
  server.on("/api/stats", HTTP_GET, handleGetStats);
  server.on("/api/config", HTTP_GET, handleGetConfig);

#ifdef ENABLE_OLED
  // OLED diagnostics endpoint
  server.on("/api/oled", HTTP_GET, [](AsyncWebServerRequest* req) {
    StaticJsonDocument<256> doc;
    doc["initialized"] = false; // Will be set by OLED manager
    doc["i2c_sda"] = 17;
    doc["i2c_scl"] = 18;
    doc["address"] = 0x3C;

    // Test I2C connectivity
    Wire.beginTransmission(0x3C);
    byte error = Wire.endTransmission();
    doc["i2c_error"] = error;
    doc["i2c_connected"] = (error == 0);

    // Scan I2C bus for devices
    JsonArray devices = doc.createNestedArray("i2c_devices");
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
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);
  });
#endif

  // System information endpoint
  server.on("/api/system", HTTP_GET, [](AsyncWebServerRequest* req) {
    StaticJsonDocument<256> doc;

    // Memory information
    doc["freeHeap"] = ESP.getFreeHeap() / 1024;
    doc["totalHeap"] = ESP.getHeapSize() / 1024;

    // Uptime
    doc["uptime"] = millis() / 1000;

    // Temperature (if available)
    doc["temperature"] = temperatureRead();

    // Battery voltage
    float battery = analogRead(1) * 3.3 / 4095 * 2;
    if (battery > 2.5 && battery < 4.5) {
      doc["battery"] = battery;
    } else {
      doc["battery"] = nullptr; // null value for invalid readings
    }

    String out;
    serializeJson(doc, out);
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", out);
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);
  });

  // Device restart endpoint
  server.on("/api/restart", HTTP_POST, [](AsyncWebServerRequest* req) {
    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      req->send(errorResponse);
      return;
    }

    Serial.println("[SYSTEM] Restart command received");

    // Send response before restart
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"status\":\"restarting\"}");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);

    // Small delay to send response
    delay(100);

    // Restart ESP32
    ESP.restart();
  });

  // Clear all data endpoint
  server.on("/api/clear", HTTP_POST, [](AsyncWebServerRequest* req) {
    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      req->send(errorResponse);
      return;
    }

    Serial.println("[SYSTEM] Clear data command received");

    // Remove config file
    if (LittleFS.exists("/config.json")) {
      LittleFS.remove("/config.json");
      Serial.println("[SYSTEM] Config file removed");
    }

    // Reset LoRa config to defaults
    lcfg.freq = DEFAULT_LORA_FREQ;
    lcfg.bw = DEFAULT_LORA_BW;
    lcfg.sf = DEFAULT_LORA_SF;
    lcfg.cr = DEFAULT_LORA_CR;
    lcfg.syncWord = DEFAULT_LORA_SYNC_WORD;
    lcfg.power = DEFAULT_LORA_PWR;
    lcfg.adminToken = "";
    lcfg.deviceName = "";

    // Reset stats
    stats.txPackets = 0;
    stats.rxPackets = 0;
    stats.crcErrors = 0;
    stats.wsClients = 0;

    Serial.println("[SYSTEM] All data cleared, restarting...");

    // Send response before restart
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"status\":\"cleared\"}");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);

    // Small delay to send response
    delay(100);

    // Restart ESP32
    ESP.restart();
  });

  server.on("/api/config", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) {
        AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
        errorResponse->addHeader("Access-Control-Allow-Origin", "*");
        errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
        errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
        req->send(errorResponse);
        return;
      }
    },
    nullptr,
    handleSetConfig
  );

  // Endpoint to set profile (device name) - updates Wi-Fi SSID
  // Simple POST handler without body handler to avoid Safari issues
  server.on("/api/profile", HTTP_POST, [](AsyncWebServerRequest* req) {
    Serial.println("[PROFILE] POST /api/profile");

    if (!checkApiToken(req)) {
      AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      req->send(errorResponse);
      return;
    }

    // Handle multipart form data (for avatar upload)
    String newName = "";
    String avatarBase64 = "";

    // Check for multipart data first
    if (req->hasParam("name", true, true)) {  // multipart param
      newName = req->getParam("name", true, true)->value();
      Serial.printf("[PROFILE] Got name from multipart: '%s'\n", newName.c_str());
    } else if (req->hasParam("name", true)) {  // POST param
      newName = req->getParam("name", true)->value();
      Serial.printf("[PROFILE] Got name from POST: '%s'\n", newName.c_str());
    } else if (req->hasParam("name", false)) {  // URL param
      newName = req->getParam("name", false)->value();
      Serial.printf("[PROFILE] Got name from URL: '%s'\n", newName.c_str());
    }

    // Handle avatar upload
    if (req->hasParam("avatar", true, true)) {
      avatarBase64 = req->getParam("avatar", true, true)->value();
      Serial.printf("[PROFILE] Got avatar (%d bytes)\n", avatarBase64.length());
    }

    // Validate and sanitize device name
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

    // Save avatar if provided
    if (avatarBase64.length() > 0) {
      File avatarFile = LittleFS.open("/avatar.b64", "w");
      if (avatarFile) {
        avatarFile.print(avatarBase64);
        avatarFile.close();
        Serial.println("[PROFILE] Avatar saved to LittleFS");
      } else {
        Serial.println("[PROFILE] Failed to save avatar to LittleFS");
      }
    }

    Serial.printf("[PROFILE] Name set to: '%s'\n", safe.c_str());

    // Save config
    if (!saveConfig()) {
      Serial.println("[PROFILE] Save failed");
      AsyncWebServerResponse* errorResponse = req->beginResponse(500, "application/json", "{\"error\":\"save failed\"}");
      errorResponse->addHeader("Access-Control-Allow-Origin", "*");
      errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
      errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
      req->send(errorResponse);
      return;
    }
    Serial.println("[PROFILE] Config saved");

    // Set flag to update AP in main loop
    needUpdateAP = true;

    // Send response
    AsyncWebServerResponse* response = req->beginResponse(200, "application/json", "{\"ok\":true}");
    response->addHeader("Access-Control-Allow-Origin", "*");
    response->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
    response->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
    req->send(response);
    Serial.println("[PROFILE] Response sent\n");
  });

  server.on("/update", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) {
        AsyncWebServerResponse* errorResponse = req->beginResponse(403, "application/json", "{\"error\":\"Invalid token\"}");
        errorResponse->addHeader("Access-Control-Allow-Origin", "*");
        errorResponse->addHeader("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
        errorResponse->addHeader("Access-Control-Allow-Headers", "Content-Type, Authorization");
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
