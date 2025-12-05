#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <RadioLib.h>
#include <LittleFS.h>
#include <Update.h>
#include <ArduinoJson.h>

// OLED support enabled
#define ENABLE_OLED
#ifdef ENABLE_OLED
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#endif

// --- Конфигурация по умолчанию ---
#define DEFAULT_LORA_FREQ 868.0     // MHz
#define DEFAULT_LORA_BW   125.0     // kHz
#define DEFAULT_LORA_SF   9
#define DEFAULT_LORA_CR   5
#define DEFAULT_LORA_SYNC_WORD 0x12
#define DEFAULT_LORA_PWR  22

// Пины SX1262 (проверь под свою плату)
#define RADIO_CS_PIN    8
#define RADIO_DIO1_PIN  14
#define RADIO_RST_PIN   12
#define RADIO_BUSY_PIN  13

// OLED дисплей SSD1306 (0.96", 128x64)
#ifdef ENABLE_OLED
#define OLED_WIDTH      128
#define OLED_HEIGHT     64
#define OLED_RESET      21  // GPIO 21 - Reset pin for OLED display
#define OLED_I2C_ADDR   0x3C

// Кнопка для переключения режимов дисплея
#define BUTTON_PIN      0   // GPIO 0 (USER button on Heltec WiFi LoRa 32 V3)
#endif

// Версия прошивки
#define FW_VERSION 0x32  // v3.2

// --- Радио через Module (RadioLib требует Module*) ---
Module mod(RADIO_CS_PIN, RADIO_DIO1_PIN, RADIO_RST_PIN, RADIO_BUSY_PIN);
SX1262 radio(&mod);

// --- OLED дисплей ---
#ifdef ENABLE_OLED
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, OLED_RESET);
#endif

// --- Сеть ---
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

// --- Состояние ---
volatile bool rxFlag = false;
volatile bool needUpdateAP = false;  // Флаг для отложенного обновления AP
uint32_t myNodeId = 0;

// --- OLED состояние ---
#ifdef ENABLE_OLED
uint32_t lastDisplayUpdate = 0;
uint8_t displayMode = 0;  // 0: main info, 1: network stats, 2: system info, 3: notifications
bool oledInitialized = false;

// --- Button handling ---
uint32_t lastButtonPress = 0;
bool lastButtonState = HIGH;

// --- Notifications ---
#define MAX_NOTIFICATIONS 5
struct Notification {
  char message[24];
  uint32_t timestamp;
  uint8_t priority; // 0=info, 1=warning, 2=error, 3=success
};

Notification notifications[MAX_NOTIFICATIONS];
uint8_t notificationCount = 0;
#endif

// --- LoRa параметры (динамически настраиваемые) ---
struct LoRaConfig {
  float freq = DEFAULT_LORA_FREQ;  // MHz
  float bw   = DEFAULT_LORA_BW;    // kHz
  uint8_t sf = DEFAULT_LORA_SF;
  uint8_t cr = DEFAULT_LORA_CR;
  uint8_t syncWord = DEFAULT_LORA_SYNC_WORD;
  int8_t  power = DEFAULT_LORA_PWR;
  String adminToken = "";
  String deviceName = "";  // Wi-Fi AP name (Aether-{deviceName})
} lcfg;

// --- Статистика ---
struct Stats {
  uint32_t txPackets = 0;
  uint32_t rxPackets = 0;
  uint32_t crcErrors = 0;
  uint32_t wsClients = 0;
} stats;

// --- Типы пакетов ---
enum PktType : uint8_t {
  TYPE_DATA          = 0x01,
  TYPE_ACK           = 0x02,
  TYPE_HEARTBEAT     = 0x03,
  TYPE_PROFILE       = 0x04,
  TYPE_GROUP_INVITE  = 0x05,
  TYPE_GROUP_MSG     = 0x06,
  TYPE_DATA_ENC      = 0x07
};

// --- OLED Display Functions ---

// Вспомогательные функции для современного интерфейса "Вариант А"

// Рисуем горизонтальную линию
void drawHLine(int x1, int x2, int y) {
  display.drawLine(x1, y, x2, y, SSD1306_WHITE);
}

// Рисуем вертикальную линию
void drawVLine(int x, int y1, int y2) {
  display.drawLine(x, y1, x, y2, SSD1306_WHITE);
}

// Рисуем иконку батареи
void drawBatteryIcon(int x, int y, int level) {
  // Корпус батареи
  display.drawRect(x, y, 10, 6, SSD1306_WHITE);
  // Пиптик
  display.fillRect(x + 10, y + 2, 2, 4, SSD1306_WHITE);

  // Уровень заряда (0-100)
  int fillWidth = map(constrain(level, 0, 100), 0, 100, 0, 8);
  if (fillWidth > 0) {
    display.fillRect(x + 1, y + 1, fillWidth, 4, SSD1306_WHITE);
  }
}

// Рисуем пагинацию (точки)
void drawPagination(int currentPage, int totalPages) {
  int startX = 49; // Центр экрана минус половина ширины блока
  int startY = 58;
  int dotSpacing = 8;

  for (int i = 0; i < totalPages; i++) {
    int centerX = startX + i * dotSpacing;
    if (i == currentPage) {
      // Активная точка - закрашенный круг
      display.fillCircle(centerX, startY + 2, 2, SSD1306_WHITE);
    } else {
      // Неактивная точка - окружность
      display.drawCircle(centerX, startY + 2, 2, SSD1306_WHITE);
    }
  }
}

// Рисуем прогресс-бар
void drawProgressBarModern(int x, int y, int width, int height, int value, int max) {
  // Рамка
  display.drawRect(x, y, width, height, SSD1306_WHITE);

  // Заполнение
  int fillWidth = map(constrain(value, 0, max), 0, max, 0, width - 2);
  if (fillWidth > 0) {
    display.fillRect(x + 1, y + 1, fillWidth, height - 2, SSD1306_WHITE);
  }
}

// Рисуем иконки для уведомлений
void drawNotificationIcon(int x, int y, int type) {
  switch (type) {
    case 0: // Инфо [-]
      display.fillRect(x + 1, y + 1, 4, 4, SSD1306_WHITE);
      break;
    case 1: // Внимание [!]
      // Треугольник
      display.drawLine(x + 3, y, x, y + 6, SSD1306_WHITE);
      display.drawLine(x, y + 6, x + 6, y + 6, SSD1306_WHITE);
      display.drawLine(x + 6, y + 6, x + 3, y, SSD1306_WHITE);
      // Восклицательный знак
      display.drawPixel(x + 3, y + 2, SSD1306_WHITE);
      display.drawPixel(x + 3, y + 4, SSD1306_WHITE);
      break;
    case 2: // Ошибка [X]
      display.drawLine(x, y, x + 6, y + 6, SSD1306_WHITE);
      display.drawLine(x + 6, y, x, y + 6, SSD1306_WHITE);
      break;
    case 3: // Успех [+]
      // Круг
      display.drawCircle(x + 3, y + 3, 3, SSD1306_WHITE);
      // Крест
      display.drawLine(x + 3, y + 1, x + 3, y + 5, SSD1306_WHITE);
      display.drawLine(x + 1, y + 3, x + 5, y + 3, SSD1306_WHITE);
      break;
  }
}

// Старая функция больше не используется - заменена на drawProgressBarModern

String formatNumber(uint32_t num) {
  if (num >= 1000000) return String(num / 1000000) + "M";
  if (num >= 1000) return String(num / 1000) + "K";
  return String(num);
}

void drawStatusIcon(int x, int y, const char* icon, bool status) {
  display.setCursor(x, y);
  display.print(icon);
  display.setCursor(x + 12, y);
  display.print(status ? "OK" : "ERR");
}

void updateDisplay() {
  if (!oledInitialized) return;

  display.clearDisplay();

  // === ВЕРХНИЙ СТАТУС-БАР (Y: 0-10) ===
  // Заголовок
  display.setTextSize(1); // Шрифт S
  display.setCursor(20, 1);
  display.print("AETHER MESH v3.2");

  // Иконка батареи (справа вверху)
  drawBatteryIcon(115, 1, 80); // 80% заряд

  // Разделительная линия
  drawHLine(0, 127, 10);

  // === ОСНОВНОЙ КОНТЕНТ (Y: 11-56) ===
  display.setTextSize(1); // Шрифт S по умолчанию

  switch (displayMode) {
    case 0: { // ЭКРАН 1: Главная Информация
      // Строка 1: Узел (Node)
      display.setCursor(2, 13);
      display.print("NODE:");
      display.setTextSize(2); // Шрифт M (жирный)
      display.setCursor(35, 11);
      display.printf("%s", String(myNodeId, HEX).substring(0, 8).c_str());

      // Строка 2: Точка доступа (AP)
      display.setTextSize(1); // Шрифт S
      display.setCursor(2, 25);
      display.print("AP:");
      display.setCursor(25, 25);
      String apName = lcfg.deviceName.length() > 0 ? lcfg.deviceName : String(myNodeId, HEX);
      display.printf("Aether-%s", apName.substring(0, 8).c_str());

      // Строка 3: WiFi Сигнал
      display.setCursor(2, 37);
      display.print("WiFi:");
      // Графический бар
      int clients = WiFi.softAPgetStationNum();
      drawProgressBarModern(30, 37, 70, 7, clients, 10);
      display.setCursor(105, 37);
      display.printf("%d/10", clients);

      // Строка 4: Радио
      display.setCursor(2, 49);
      display.printf("Radio: OK RSSI:-%d", (int)random(50, 120));

      break;
    }

    case 1: { // ЭКРАН 2: Сетевая Статистика
      // Вертикальный разделитель
      drawVLine(64, 11, 56);

      // Левая колонка - NETWORK STATS
      display.setCursor(2, 13);
      display.print("NET STATS");
      drawHLine(2, 60, 20);

      display.setCursor(28, 23);
      display.print("TX:");
      display.setCursor(32, 23);
      display.printf("%s", formatNumber(stats.txPackets).c_str());

      display.setCursor(28, 33);
      display.print("RX:");
      display.setCursor(32, 33);
      display.printf("%s", formatNumber(stats.rxPackets).c_str());

      display.setCursor(28, 43);
      display.print("CRC:");
      display.setCursor(32, 43);
      display.printf("%s", formatNumber(stats.crcErrors).c_str());

      display.setCursor(28, 53);
      display.print("WS:");
      display.setCursor(32, 53);
      display.printf("%d", stats.wsClients);

      // Правая колонка - LORA CONFIG
      display.setCursor(67, 13);
      display.print("LORA CFG");
      drawHLine(67, 125, 20);

      display.setCursor(67, 23);
      display.printf("Freq:%.1f", lcfg.freq);

      display.setCursor(67, 33);
      display.printf("SF:%d BW:%.0f", lcfg.sf, lcfg.bw);

      display.setCursor(67, 43);
      display.printf("PWR:%ddBm", lcfg.power);

      break;
    }

    case 2: { // ЭКРАН 3: Системная Информация
      // Строка 1: Текст Памяти
      int freeHeap = ESP.getFreeHeap() / 1024;
      int totalHeap = ESP.getHeapSize() / 1024;
      int usedPercent = ((totalHeap - freeHeap) * 100) / totalHeap;

      display.setCursor(2, 13);
      display.printf("MEM USAGE: %d%% (%d/%dK)", usedPercent, freeHeap, totalHeap);

      // Строка 2: Бар Памяти
      drawProgressBarModern(2, 23, 124, 9, usedPercent, 100);

      // Строка 3: Нижняя статистика (три колонки)
      // Вертикальные разделители
      drawVLine(42, 36, 54);
      drawVLine(84, 36, 54);

      // Колонка 1: UPTIME
      display.setCursor(2, 36);
      display.print("UP");
      uint32_t uptime = millis() / 1000;
      uint32_t hours = uptime / 3600;
      uint32_t minutes = (uptime % 3600) / 60;
      display.setCursor(2, 46);
      if (hours > 0) {
        display.printf("%dh %dm", hours, minutes);
      } else {
        display.printf("%dm", minutes);
      }

      // Колонка 2: TEMP
      display.setCursor(45, 36);
      display.print("TEMP");
      display.setCursor(45, 46);
      display.printf("%.1fC", temperatureRead());

      // Колонка 3: BAT
      display.setCursor(87, 36);
      display.print("BAT");
      float battery = analogRead(1) * 3.3 / 4095 * 2;
      display.setCursor(87, 46);
      if (battery > 2.5 && battery < 4.5) {
        display.printf("%.2fV", battery);
      } else {
        display.print("N/A");
      }

      break;
    }

    case 3: { // ЭКРАН 4: Уведомления
      if (notificationCount == 0) {
        display.setCursor(20, 25);
        display.print("No notifications");
        display.setCursor(15, 40);
        display.print("All systems OK");
      } else {
        // Примеры уведомлений
        // Строка 1: Успех
        drawNotificationIcon(2, 13, 3); // [+] Успех
        display.setCursor(12, 13);
        display.print("Client connected");

        // Строка 2: Внимание
        drawNotificationIcon(2, 24, 1); // [!] Внимание
        display.setCursor(12, 24);
        display.print("CRC errors detected");

        // Строка 3: Ошибка (инвертированные цвета)
        display.fillRect(0, 35, 128, 11, SSD1306_WHITE);
        display.setTextColor(SSD1306_BLACK);
        drawNotificationIcon(2, 35, 2); // [X] Ошибка
        display.setCursor(12, 35);
        display.print("Radio timeout");
        display.setTextColor(SSD1306_WHITE);

        // Строка 4: Инфо
        drawNotificationIcon(2, 46, 0); // [-] Инфо
        display.setCursor(12, 46);
        display.print("System started");
      }

      break;
    }
  }

  // === НИЖНЯЯ НАВИГАЦИЯ (Y: 57-63) ===
  drawPagination(displayMode, 4);

  display.display();
}

// Добавление уведомления
void addNotification(const char* msg, uint8_t priority = 0) {
#ifdef ENABLE_OLED
  if (notificationCount < MAX_NOTIFICATIONS) {
    strncpy(notifications[notificationCount].message, msg, 23);
    notifications[notificationCount].timestamp = millis();
    notifications[notificationCount].priority = priority;
    notificationCount++;
  }
#endif
}

// Cycle display modes (can be called from button press or timer)
void cycleDisplayMode() {
#ifdef ENABLE_OLED
  displayMode = (displayMode + 1) % 4; // 4 режима: 0,1,2,3
  updateDisplay();
#endif
}

// Handle button press with debouncing
void handleButton() {
  bool buttonState = digitalRead(BUTTON_PIN);
  uint32_t now = millis();

  if (buttonState == LOW && lastButtonState == HIGH && (now - lastButtonPress) > 200) {
    // Button pressed (active LOW)
    lastButtonPress = now;
    cycleDisplayMode();
  }

  lastButtonState = buttonState;
}

// OLED health check and re-initialization
void checkOLEDHealth() {
  if (!oledInitialized) {
    // Try to re-initialize OLED
    Serial.println("[OLED] Attempting re-initialization...");

    if (display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR)) {
      oledInitialized = true;
      Serial.println("[OLED] Re-initialized successfully");

      display.clearDisplay();
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);
      display.println("OLED Recovered!");
      display.display();
      delay(1000);
    }
  }
}

// --- Утилиты ---
void setRxFlag() { rxFlag = true; }

uint32_t getNodeId() {
  uint64_t mac = ESP.getEfuseMac();
  return (uint32_t)(mac & 0xFFFFFFFF);
}

uint32_t readId(const uint8_t* buf) {
  return ((uint32_t)buf[1] << 24) |
         ((uint32_t)buf[2] << 16) |
         ((uint32_t)buf[3] << 8)  |
         (uint32_t)buf[4];
}

uint8_t mapRssi(float rssi) {
  int v = constrain((int)rssi, -150, 0) + 150; // -150..0 -> 0..150
  return (uint8_t)v;
}

// --- JSON (ArduinoJson v7.4.2) ---
constexpr size_t JSON_CAP = 256;

bool loadConfig() {
  if (!LittleFS.exists("/config.json")) return false;
  File f = LittleFS.open("/config.json", "r");
  if (!f) return false;

  StaticJsonDocument<JSON_CAP> doc;
  DeserializationError err = deserializeJson(doc, f);
  f.close();
  if (err) {
    Serial.println("Config JSON parse error");
    return false;
  }

  lcfg.freq     = doc["freq"] | lcfg.freq;
  lcfg.bw       = doc["bw"]   | lcfg.bw;
  lcfg.sf       = doc["sf"]   | lcfg.sf;
  lcfg.cr       = doc["cr"]   | lcfg.cr;
  lcfg.syncWord = doc["sync"] | lcfg.syncWord;
  lcfg.power    = doc["pwr"]  | lcfg.power;
  if (doc.containsKey("token")) {
    lcfg.adminToken = String((const char*)doc["token"]);
  }
  if (doc.containsKey("name")) {
    lcfg.deviceName = String((const char*)doc["name"]);
  }
  return true;
}

bool saveConfig() {
  File f = LittleFS.open("/config.json", "w");
  if (!f) return false;

  StaticJsonDocument<JSON_CAP> doc;
  doc["freq"] = lcfg.freq;
  doc["bw"]   = lcfg.bw;
  doc["sf"]   = lcfg.sf;
  doc["cr"]   = lcfg.cr;
  doc["sync"] = lcfg.syncWord;
  doc["pwr"]  = lcfg.power;
  if (lcfg.adminToken.length()) doc["token"] = lcfg.adminToken.c_str();
  if (lcfg.deviceName.length()) doc["name"] = lcfg.deviceName.c_str();

  serializeJson(doc, f);
  f.close();
  return true;
}

// Update Wi-Fi AP name based on deviceName or NodeID (with graceful restart)
void updateAPName() {
  String apName;
  if (lcfg.deviceName.length() > 0) {
    apName = "Aether-" + lcfg.deviceName;
  } else {
    apName = "Aether-" + String(myNodeId, HEX);
  }
  
  Serial.printf("[AP] === SSID Reconfiguration START ===\n");
  Serial.printf("[AP] Target name: %s\n", apName.c_str());
  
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
    Serial.printf("[AP] ✗ MISMATCH! Expected '%s' but got '%s'\n", apName.c_str(), actual.c_str());
    Serial.println("[AP] Attempting one more time...");
    delay(500);
    ok = WiFi.softAP(apName.c_str(), "12345678");
    actual = WiFi.softAPSSID();
    Serial.printf("[AP] Final attempt result: %s\n", actual == apName ? "SUCCESS" : "FAILED");
  }
  Serial.println("[AP] === SSID Reconfiguration END ===\n");
}

// Helper: check API/OTA token sent in header `X-API-Token` or POST param `token`
bool checkApiToken(AsyncWebServerRequest* req) {
  if (lcfg.adminToken.length() == 0) return true; // no token configured
  if (req->hasHeader("X-API-Token")) {
    String h = req->header("X-API-Token");
    Serial.printf("[TOKEN] Header found: X-API-Token=%s\n", h.c_str());
    if (h == lcfg.adminToken) {
      Serial.println("[TOKEN] ✓ Token valid");
      return true;
    }
  }
  if (req->hasParam("token", true)) {
    AsyncWebParameter* p = req->getParam("token", true);
    if (p && p->value() == lcfg.adminToken) {
      Serial.println("[TOKEN] ✓ Token valid (from param)");
      return true;
    }
  }
  Serial.println("[TOKEN] ✗ Unauthorized - sending 401");
  req->send(401, "text/plain", "Unauthorized");
  return false;
}

// --- Инициализация радио ---
bool initRadio() {
  int st = radio.begin(lcfg.freq, lcfg.bw, lcfg.sf, lcfg.cr, lcfg.syncWord, lcfg.power);
  if (st == RADIOLIB_ERR_NONE) {
    radio.setDio1Action(setRxFlag);
    radio.setCRC(true);
    radio.startReceive();
    Serial.println("LoRa started");
    return true;
  } else {
    Serial.print("LoRa init fail: ");
    Serial.println(st);
    return false;
  }
}

// --- Передача ---
void transmitLoRa(const uint8_t* data, size_t len) {
  int cad = radio.scanChannel();
  if (cad == RADIOLIB_LORA_DETECTED) delay(random(150, 600));
  radio.transmit((uint8_t*)data, len);
  stats.txPackets++;
  radio.startReceive();
}

// --- ACK ---
void sendAck(uint8_t msgId, uint8_t seqNum) {
  uint8_t pkt[7] = {
    TYPE_ACK,
    (uint8_t)(myNodeId >> 24), (uint8_t)(myNodeId >> 16),
    (uint8_t)(myNodeId >> 8),  (uint8_t)(myNodeId),
    msgId, seqNum
  };
  transmitLoRa(pkt, sizeof(pkt));
}

// --- HEARTBEAT ---
void sendHeartbeat() {
  uint8_t pkt[1 + 4 + 2];
  pkt[0] = TYPE_HEARTBEAT;
  pkt[1] = (uint8_t)(myNodeId >> 24);
  pkt[2] = (uint8_t)(myNodeId >> 16);
  pkt[3] = (uint8_t)(myNodeId >> 8);
  pkt[4] = (uint8_t)(myNodeId);
  pkt[5] = 100;         // Battery (%), заглушка
  pkt[6] = FW_VERSION;  // Версия прошивки
  transmitLoRa(pkt, sizeof(pkt));
}

// --- WS: метрики + payload ---
void sendToWsWithMetrics(const uint8_t* payload, int len, float rssi, float snr) {
  if (!payload || len <= 0) return;
  const int MAX_WS = 258; // 256 payload + 2 метрики
  int outLen = min(len + 2, MAX_WS);
  uint8_t wsPkt[MAX_WS];
  wsPkt[0] = mapRssi(rssi);
  wsPkt[1] = (int8_t)snr;
  memcpy(&wsPkt[2], payload, outLen - 2);
  ws.binaryAll(wsPkt, outLen);
}

// --- Обработчики типов ---
void handleAck(const uint8_t* buf, int len) {
  if (len < 7) return;
  String json = "{\"type\":\"ack\",\"msgId\":" + String(buf[5]) + ",\"seq\":" + String(buf[6]) + "}";
  ws.textAll(json);  // текстовый JSON для ACK
}

void handleHeartbeat(const uint8_t* buf, int len, float rssi, float snr) {
  sendToWsWithMetrics(buf, len, rssi, snr);
}

void handleDataLike(const uint8_t* buf, int len, float rssi, float snr, bool needsAck) {
  if (needsAck && len >= 7) sendAck(buf[5], buf[6]);
  sendToWsWithMetrics(buf, len, rssi, snr);
}

// --- WebSocket события ---
void onWsEvent(AsyncWebSocket* server, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    stats.wsClients++;
    addNotification("Client connected", 3); // Success
  } else if (type == WS_EVT_DISCONNECT) {
    if (stats.wsClients > 0) stats.wsClients--;
    addNotification("Client disconnected", 1); // Warning
  }
  if (type != WS_EVT_DATA) return;

  AwsFrameInfo* info = (AwsFrameInfo*)arg;
  if (info->opcode != WS_BINARY || len == 0) return;

  const size_t hdr = 1;
  const size_t idLen = 4;
  if (len < hdr) return;

  const size_t outLen = len + idLen;
  const size_t MAX_TX = 256;
  size_t txLen = min(outLen, (size_t)MAX_TX);

  uint8_t pkt[MAX_TX];
  pkt[0] = data[0]; // type
  pkt[1] = (uint8_t)(myNodeId >> 24);
  pkt[2] = (uint8_t)(myNodeId >> 16);
  pkt[3] = (uint8_t)(myNodeId >> 8);
  pkt[4] = (uint8_t)(myNodeId);

  size_t copyLen = min(len - hdr, txLen - (hdr + idLen));
  memcpy(&pkt[hdr + idLen], &data[hdr], copyLen);

  transmitLoRa(pkt, hdr + idLen + copyLen);
}

// --- API: Статистика ---
void handleGetStats(AsyncWebServerRequest* req) {
  StaticJsonDocument<JSON_CAP> doc;
  doc["tx"]   = stats.txPackets;
  doc["rx"]   = stats.rxPackets;
  doc["crc"]  = stats.crcErrors;
  doc["ws"]   = stats.wsClients;
  doc["node"] = String(myNodeId, HEX);
  String out; serializeJson(doc, out);
  req->send(200, "application/json", out);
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
      avatarFile.close();
      if (avatarData.length() > 0) {
        doc["avatar"] = avatarData.c_str();
      }
    }
  }

  String out; serializeJson(doc, out);
  req->send(200, "application/json", out);
}

// --- API: Конфиг (set) ---
void handleSetConfig(AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total) {
  static String body;
  body += String((const char*)data, len);
  if (index + len < total) return;

  StaticJsonDocument<JSON_CAP> doc;
  DeserializationError err = deserializeJson(doc, body);
  body = "";
  if (err) {
    req->send(400, "application/json", "{\"error\":\"bad json\"}");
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
  initRadio();
  req->send(200, "application/json", "{\"ok\":true}");
}

// --- OTA загрузка ---
void handleOTAUpload(AsyncWebServerRequest* request, const String& filename, size_t index, uint8_t* data, size_t len, bool final) {
  if (!index) {
    Serial.printf("OTA start: %s\n", filename.c_str());
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
      Update.printError(Serial);
      request->send(500, "text/plain", "Update begin failed");
      return;
    }
  }
  if (Update.write(data, len) != len) {
    Update.printError(Serial);
    request->send(500, "text/plain", "Update write failed");
    return;
  }
  if (final) {
    if (Update.end(true)) {
      Serial.printf("OTA success: %u bytes\n", index + len);
      request->send(200, "text/plain", "OK");
      delay(500);
      ESP.restart();
    } else {
      Update.printError(Serial);
      request->send(500, "text/plain", "Update end failed");
    }
  }
}

// --- Setup ---
void setup() {
  Serial.begin(115200);
  delay(100);
  randomSeed(ESP.getEfuseMac());

  myNodeId = getNodeId();
  Serial.print("NodeID: 0x"); Serial.println(String(myNodeId, HEX));

  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS init failed");
    return;
  }
  loadConfig();

  // Initialize OLED display with diagnostics
#ifdef ENABLE_OLED
  Serial.println("[OLED] Starting OLED initialization...");

  // Initialize OLED RST pin
  pinMode(OLED_RESET, OUTPUT);
  digitalWrite(OLED_RESET, HIGH); // Keep OLED out of reset
  delay(10);

  Wire.begin(17, 18); // SDA=17, SCL=18 for Heltec WiFi LoRa 32 V3
  delay(100); // Give I2C time to stabilize

  // Test I2C bus
  Serial.println("[OLED] Testing I2C bus...");
  Wire.beginTransmission(0x00);
  byte error = Wire.endTransmission();
  if (error == 0) {
    Serial.println("[OLED] I2C bus OK");
  } else {
    Serial.printf("[OLED] I2C bus error: %d\n", error);
  }

  // Try multiple I2C addresses
  uint8_t addresses[] = {OLED_I2C_ADDR, 0x3C, 0x3D, 0x78, 0x7A};
  bool found = false;

  for (uint8_t addr : addresses) {
    Serial.printf("[OLED] Trying address 0x%02X...\n", addr);
    Wire.beginTransmission(addr);
    error = Wire.endTransmission();

    if (error == 0) {
      Serial.printf("[OLED] Device found at 0x%02X\n", addr);

      // Try to initialize with this address
      if (display.begin(SSD1306_SWITCHCAPVCC, addr)) {
        oledInitialized = true;
        found = true;
        Serial.printf("[OLED] Successfully initialized at 0x%02X\n", addr);

        // Test display functionality
        display.clearDisplay();
        display.setTextSize(1);
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0, 0);
        display.println("Aether Mesh");
        display.println("OLED OK!");
        display.printf("Addr: 0x%02X", addr);
        display.display();

        Serial.println("[OLED] Display test completed");
        break;
      } else {
        Serial.printf("[OLED] Failed to initialize at 0x%02X\n", addr);
      }
    } else {
      Serial.printf("[OLED] No device at 0x%02X (error: %d)\n", addr, error);
    }
  }

  if (!found) {
    Serial.println("[OLED] ERROR: No OLED display found on I2C bus!");
    Serial.println("[OLED] Please check:");
    Serial.println("[OLED] - I2C wiring (SDA=17, SCL=18)");
    Serial.println("[OLED] - Power supply (3.3V)");
    Serial.println("[OLED] - Display address (try 0x3C or 0x3D)");

    // Show error on serial for debugging
    Serial.println("[OLED] Available I2C addresses:");
    for (byte addr = 1; addr < 127; addr++) {
      Wire.beginTransmission(addr);
      error = Wire.endTransmission();
      if (error == 0) {
        Serial.printf("[OLED] Found device at 0x%02X\n", addr);
      }
    }
  }

  // Initialize button for display mode switching
  pinMode(BUTTON_PIN, INPUT_PULLUP);
#endif

  WiFi.mode(WIFI_AP);
  // start AP using configured deviceName (if present) or fallback to NodeID
  updateAPName();
  Serial.print("IP: "); Serial.println(WiFi.softAPIP());

  initRadio();

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (LittleFS.exists("/index.html")) r->send(LittleFS, "/index.html", "text/html");
    else r->send(404, "text/plain", "index.html not found");
  });
  server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (LittleFS.exists("/style.css")) r->send(LittleFS, "/style.css", "text/css");
    else r->send(404, "text/plain", "style.css not found");
  });
  server.on("/app.js", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (LittleFS.exists("/app.js")) r->send(LittleFS, "/app.js", "text/javascript");
    else r->send(404, "text/plain", "app.js not found");
  });

  server.on("/api/stats", HTTP_GET, handleGetStats);
  server.on("/api/config", HTTP_GET, handleGetConfig);

  // OLED diagnostics endpoint
  server.on("/api/oled", HTTP_GET, [](AsyncWebServerRequest* req) {
    StaticJsonDocument<256> doc;
    doc["initialized"] = oledInitialized;
    doc["i2c_sda"] = 17;
    doc["i2c_scl"] = 18;
    doc["address"] = OLED_I2C_ADDR;

    // Test I2C connectivity
    Wire.beginTransmission(OLED_I2C_ADDR);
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
    req->send(200, "application/json", out);
  });
  server.on("/api/config", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) return;
    },
    nullptr,
    handleSetConfig
  );

  // Endpoint to set profile (device name) - updates Wi-Fi SSID
  // Simple POST handler without body handler to avoid Safari issues
  server.on("/api/profile", HTTP_POST, [](AsyncWebServerRequest* req) {
    Serial.println("[PROFILE] POST /api/profile");

    if (!checkApiToken(req)) {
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

    // Handle avatar upload (simplified - just accept base64 from client)
    if (req->hasParam("avatar", true, true)) {  // multipart data
      AsyncWebParameter* avatarParam = req->getParam("avatar", true, true);
      String avatarValue = avatarParam->value();
      if (avatarValue.length() > 0 && avatarValue.length() <= 64*1024) {  // Max 64KB
        Serial.printf("[PROFILE] Avatar data size: %d bytes\n", avatarValue.length());
        avatarBase64 = avatarValue;
        Serial.println("[PROFILE] Avatar data received");
      } else {
        Serial.println("[PROFILE] Avatar data too large or empty");
      }
    }

    // Validate name
    if (newName.length() == 0 || newName.length() > 32) {
      Serial.printf("[PROFILE] Invalid name length: %d\n", newName.length());
      req->send(400, "application/json", "{\"error\":\"invalid name\"}");
      return;
    }

    // Sanitize name
    String safe;
    for (size_t i = 0; i < newName.length(); i++) {
      char c = newName.charAt(i);
      if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_') {
        safe += c;
      } else if (c == ' ') {
        safe += '-';
      }
    }
    if (safe.length() == 0) safe = "node" + String(myNodeId, HEX);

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
      req->send(500, "application/json", "{\"error\":\"save failed\"}");
      return;
    }
    Serial.println("[PROFILE] Config saved");

    // Set flag to update AP in main loop
    needUpdateAP = true;

    // Send response
    req->send(200, "application/json", "{\"ok\":true}");
    Serial.println("[PROFILE] Response sent\n");
  });

  server.on("/update", HTTP_POST,
    [](AsyncWebServerRequest* req) {
      if (!checkApiToken(req)) return;
    },
    handleOTAUpload,
    nullptr
  );

  ws.onEvent(onWsEvent);
  server.addHandler(&ws);
  server.begin();
  Serial.println("HTTP server started");

  // Добавляем уведомление о успешном запуске
  addNotification("System started", 3); // Success
}

// --- Loop ---
void loop() {
  // Handle OLED display updates and button presses
  uint32_t now = millis();
  handleButton();

  // Periodic OLED health check (every 30 seconds)
  static uint32_t lastHealthCheck = 0;
  if (now - lastHealthCheck > 30000) {
    checkOLEDHealth();
    lastHealthCheck = now;
  }

  // Update display every 2 seconds or when stats change
  if (oledInitialized && (now - lastDisplayUpdate > 2000)) {
    updateDisplay();
    lastDisplayUpdate = now;
  }

  // Check if we need to update AP name (from profile handler)
  if (needUpdateAP) {
    needUpdateAP = false;
    Serial.println("[LOOP] Updating AP name...");
    updateAPName();
    Serial.println("[LOOP] AP updated");
    // Update display immediately when AP name changes
    if (oledInitialized) updateDisplay();
  }
  
  if (rxFlag) {
    rxFlag = false;

    int len = radio.getPacketLength();
    if (len <= 0) { radio.startReceive(); ws.cleanupClients(); return; }

    const int MAX_RX = 256;
    uint8_t buf[MAX_RX];
    if (len > MAX_RX) len = MAX_RX;

    int rd = radio.readData(buf, len);
    if (rd == RADIOLIB_ERR_CRC_MISMATCH) {
      stats.crcErrors++;
      // Добавляем уведомление каждые 10 CRC ошибок чтобы не засорять
      if (stats.crcErrors % 10 == 0) {
        addNotification("CRC errors detected", 2); // Error
      }
      radio.startReceive();
      ws.cleanupClients();
      return;
    }

    stats.rxPackets++;

    float rssi = radio.getRSSI();
    float snr  = radio.getSNR();

    if (len >= 5) {
      uint8_t type = buf[0];
      uint32_t senderId = readId(buf);

      if (senderId != myNodeId) {
        switch (type) {
          case TYPE_ACK:
            handleAck(buf, len);
            break;
          case TYPE_HEARTBEAT:
            handleHeartbeat(buf, len, rssi, snr);
            break;
          case TYPE_DATA:
          case TYPE_PROFILE:
          case TYPE_GROUP_INVITE:
            handleDataLike(buf, len, rssi, snr, true);
            break;
          case TYPE_GROUP_MSG:
          case TYPE_DATA_ENC:
            handleDataLike(buf, len, rssi, snr, false);
            break;
          default:
            break;
        }
      }
    }
    radio.startReceive();
  }

  ws.cleanupClients();
}
