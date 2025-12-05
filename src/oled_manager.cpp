#include "oled_manager.h"
#include "config_manager.h"
#include "wifi_manager.h"
#include "lora_manager.h"
#include "web_server.h"

// External variables
extern AsyncWebSocket ws;

#ifdef ENABLE_OLED

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// OLED дисплей SSD1306 (0.96", 128x64)
Adafruit_SSD1306 display(OLED_WIDTH, OLED_HEIGHT, &Wire, OLED_RESET);

// --- OLED состояние ---
uint32_t lastDisplayUpdate = 0;
uint8_t displayMode = 0;  // 0: main info, 1: network stats, 2: system info, 3: notifications
bool oledInitialized = false;

// --- Button handling ---
uint32_t lastButtonPress = 0;
bool lastButtonState = HIGH;

// --- Notifications ---
Notification notifications[MAX_NOTIFICATIONS];
uint8_t notificationCount = 0;

// Шрифты
#define F_SMALL 1        // Высота ~7px, резервировать 9px
#define F_MEDIUM_BOLD 2  // Высота ~12px, резервировать 14px

// Рисуем горизонтальную линию
void drawHLine(int x1, int x2, int y) {
  display.drawLine(x1, y, x2, y, SSD1306_WHITE);
}

// Рисуем вертикальную линию
void drawVLine(int x, int y1, int y2) {
  display.drawLine(x, y1, x, y2, SSD1306_WHITE);
}

// Рисуем иконку батареи (справа вверху статус-бара)
void drawBatteryIconModern(int x, int y, int level) {
  // Корпус: X=110, Y=1, Ширина=14, Высота=8
  display.drawRect(110, 1, 14, 8, SSD1306_WHITE);
  // Пиптик: X=124, Y=3, Ширина=2, Высота=4
  display.fillRect(124, 3, 2, 4, SSD1306_WHITE);

  // Уровень заряда ~80%: X=112, Y=3, Ширина=10, Высота=4
  int fillWidth = map(constrain(level, 0, 100), 0, 100, 0, 10);
  if (fillWidth > 0) {
    display.fillRect(112, 3, fillWidth, 4, SSD1306_WHITE);
  }
}

// Рисуем пагинацию (4 круга диаметром 4px, центры Y=60)
void drawPaginationModern(int currentPage) {
  // Центры: (52,60), (60,60), (68,60), (76,60)
  int centersX[4] = {52, 60, 68, 76};
  int centerY = 60;
  int radius = 2; // Диаметр 4px

  for (int i = 0; i < 4; i++) {
    if (i == currentPage) {
      // Активная точка - закрашенный круг
      display.fillCircle(centersX[i], centerY, radius, SSD1306_WHITE);
    } else {
      // Неактивная точка - окружность
      display.drawCircle(centersX[i], centerY, radius, SSD1306_WHITE);
    }
  }
}

// Рисуем прогресс-бар для WiFi
void drawWiFiProgressBar(int x, int y, int width, int height, int value, int max) {
  // Рамка с использованием переданных параметров
  display.drawRect(x, y, width, height, SSD1306_WHITE);

  // Заполнение с использованием переданных параметров
  int fillWidth = map(constrain(value, 0, max), 0, max, 0, width-2);
  if (fillWidth > 0) {
    display.fillRect(x+1, y+1, fillWidth, height-2, SSD1306_WHITE);
  }
}

// Рисуем широкий прогресс-бар для памяти
void drawMemoryProgressBar(int x, int y, int width, int height, int value, int max) {
  // Рамка: X=1, Y=24, Ширина=126, Высота=10
  display.drawRect(1, 24, 126, 10, SSD1306_WHITE);

  // Заполнение 76%: X=3, Y=26, Ширина=94, Высота=6
  int fillWidth = map(constrain(value, 0, max), 0, max, 0, 124); // width-2
  if (fillWidth > 0) {
    display.fillRect(3, 26, fillWidth, 6, SSD1306_WHITE);
  }
}

// Рисуем иконки для уведомлений (8x8 квадраты)
void drawNotificationIconModern(int x, int y, int type) {
  // Рамка 8x8
  display.drawRect(x, y, 8, 8, SSD1306_WHITE);

  switch (type) {
    case 0: // Инфо [-] - точка внутри
      display.fillRect(x + 3, y + 3, 2, 2, SSD1306_WHITE);
      break;
    case 1: // Внимание [!] - восклицательный знак
      display.drawPixel(x + 4, y + 2, SSD1306_WHITE);
      display.drawPixel(x + 4, y + 4, SSD1306_WHITE);
      display.drawPixel(x + 4, y + 6, SSD1306_WHITE);
      break;
    case 2: // Ошибка [X] - крестик
      display.drawLine(x + 1, y + 1, x + 6, y + 6, SSD1306_WHITE);
      display.drawLine(x + 6, y + 1, x + 1, y + 6, SSD1306_WHITE);
      break;
    case 3: // Успех [+] - плюсик
      display.drawLine(x + 4, y + 1, x + 4, y + 6, SSD1306_WHITE);
      display.drawLine(x + 1, y + 4, x + 6, y + 4, SSD1306_WHITE);
      break;
  }
}

String formatNumber(uint32_t num) {
  if (num >= 1000000) return String(num / 1000000) + "M";
  if (num >= 1000) return String(num / 1000) + "K";
  return String(num);
}

// === ФУНКЦИИ ОТРИСОВКИ ЭКРАНОВ ===

// Общая функция для отрисовки верхнего статус-бара
void drawStatusBar() {
  // Заголовок системы
  display.setTextSize(F_SMALL);
  display.setCursor(10, 1);
  display.print("AETHER MESH v3.2");

  // Иконка батареи
  drawBatteryIconModern(110, 1, 80);

  // Разделительная линия
  drawHLine(1, 126, 10);
}

// Общая функция для отрисовки нижней навигации
void drawNavigation(int activeScreen) {
  drawPaginationModern(activeScreen);
}

// ЭКРАН 1: Главная информация
void drawScreen1() {
  display.clearDisplay();

  // Верхний статус-бар
  drawStatusBar();

  // === ОСНОВНОЙ КОНТЕНТ ===

  // Строка 1: Node Name
  display.setTextSize(F_SMALL);
  display.setCursor(1, 13);
  display.printf("Node: %s", String((uint32_t)ESP.getEfuseMac(), HEX).substring(0, 8).c_str());

  // Строка 2: AP
  display.setTextSize(F_SMALL);
  display.setCursor(1, 26);
  String apName = lcfg.deviceName.length() > 0 ? lcfg.deviceName : String((uint32_t)ESP.getEfuseMac(), HEX);
  display.printf("AP: Aether-%s", apName.substring(0, 8).c_str());

  // Строка 3: WiFi Bar
  display.setCursor(1, 37);
  display.print("WiFi:");
  int clients = WiFi.softAPgetStationNum();
  drawWiFiProgressBar(32, 37, 60, 6, clients, 10);
  display.setCursor(100, 37);
  display.printf("%d/10", clients);

  // Строка 4: Radio
  display.setCursor(1, 48);
  display.printf("Radio: OK RSSI:-%d", (int)abs(lastRSSI));

  // Нижняя навигация
  drawNavigation(0);

  display.display();
}

// ЭКРАН 2: Сетевая статистика
void drawScreen2() {
  display.clearDisplay();

  // Верхний статус-бар
  drawStatusBar();

  // === ОСНОВНОЙ КОНТЕНТ ===

  // Вертикальный разделитель
  drawVLine(64, 13, 56);

  // Левая колонка - Network Stats
  display.setTextSize(F_SMALL);
  display.setCursor(1, 13);
  display.print("NET STATS");
  drawHLine(1, 60, 21);

  display.setCursor(1, 24);
  display.printf("TX: %s", formatNumber(stats.txPackets).c_str());

  display.setCursor(1, 33);
  display.printf("RX: %s", formatNumber(stats.rxPackets).c_str());

  display.setCursor(1, 42);
  display.printf("CRC: %s", formatNumber(stats.crcErrors).c_str());

  display.setCursor(1, 51);
  display.printf("WS: %d", ws.count());

  // Правая колонка - LoRa Config
  display.setCursor(67, 13);
  display.print("LORA CFG");
  drawHLine(67, 126, 21);

  display.setCursor(67, 24);
  display.printf("Freq:%.1f", lcfg.freq);

  display.setCursor(67, 33);
  display.printf("SF:%d BW:%.0f", lcfg.sf, lcfg.bw);

  display.setCursor(67, 42);
  display.printf("PWR:%ddBm", lcfg.power);

  // Нижняя навигация
  drawNavigation(1);

  display.display();
}

// ЭКРАН 3: Системная информация
void drawScreen3() {
  display.clearDisplay();

  // Верхний статус-бар
  drawStatusBar();

  // === ОСНОВНОЙ КОНТЕНТ ===

  // Строка 1: Memory Text
  display.setTextSize(F_SMALL);
  int freeHeap = ESP.getFreeHeap() / 1024;
  int totalHeap = ESP.getHeapSize() / 1024;
  int usedPercent = ((totalHeap - freeHeap) * 100) / totalHeap;
  display.setCursor(1, 13);
  display.printf("MEM: %d%% (%d/%dK)", usedPercent, freeHeap, totalHeap);

  // Строка 2: Memory Bar
  drawMemoryProgressBar(1, 24, 126, 10, usedPercent, 100);

  // Строка 3: Нижняя статистика (3 столбца)
  // Вертикальные разделители
  drawVLine(42, 36, 54);
  drawVLine(84, 36, 54);

  // Столбец 1: UPTIME
  display.setCursor(1, 38);
  display.print("UPTIME");
  uint32_t uptime = millis() / 1000;
  uint32_t hours = uptime / 3600;
  uint32_t minutes = (uptime % 3600) / 60;
  display.setCursor(1, 48);
  if (hours > 0) {
    display.printf("%dh %dm", hours, minutes);
  } else {
    display.printf("%dm", minutes);
  }

  // Столбец 2: TEMP
  display.setCursor(50, 38);
  display.print("TEMP");
  display.setCursor(50, 48);
  display.printf("%.1fC", temperatureRead());

  // Столбец 3: BAT
  display.setCursor(95, 38);
  display.print("BAT");
  float battery = analogRead(1) * 3.3 / 4095 * 2;
  display.setCursor(95, 48);
  if (battery > 2.5 && battery < 4.5) {
    display.printf("%.2fV", battery);
  } else {
    display.print("N/A");
  }

  // Нижняя навигация
  drawNavigation(2);

  display.display();
}

// ЭКРАН 4: Уведомления
void drawScreen4() {
  display.clearDisplay();

  // Верхний статус-бар
  drawStatusBar();

  // === ОСНОВНОЙ КОНТЕНТ ===

  display.setTextSize(F_SMALL);

  // Показываем последние уведомления (максимум 4)
  int startY = 13;
  int maxVisible = 4;
  int startIndex = (notificationCount > maxVisible) ? (notificationCount - maxVisible) : 0;

  for (int i = 0; i < maxVisible && (startIndex + i) < notificationCount; i++) {
    int currentIndex = startIndex + i;
    int y = startY + (i * 11);

    // Иконка уведомления
    drawNotificationIconModern(1, y, notifications[currentIndex].priority);

    // Текст уведомления
    display.setCursor(14, y + 1);

    // Ограничиваем длину текста до 18 символов для экрана
    char truncatedMsg[19];
    strncpy(truncatedMsg, notifications[currentIndex].message, 18);
    truncatedMsg[18] = '\0';
    display.print(truncatedMsg);

    // Если это уведомление с приоритетом 2 (ошибка), делаем инверсию
    if (notifications[currentIndex].priority == 2) {
      display.fillRect(0, y - 1, 128, 11, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
      drawNotificationIconModern(1, y, notifications[currentIndex].priority);
      display.setCursor(14, y + 1);
      display.print(truncatedMsg);
      display.setTextColor(SSD1306_WHITE);
    }
  }

  // Если нет уведомлений, показываем сообщение
  if (notificationCount == 0) {
    display.setCursor(1, 25);
    display.print("No notifications");
  }

  // Нижняя навигация
  drawNavigation(3);

  display.display();
}

// Основная функция обновления дисплея
void updateDisplay() {
  if (!oledInitialized) {
    Serial.println("[OLED] updateDisplay() called but OLED not initialized");
    return;
  }

  Serial.printf("[OLED] Updating display, mode: %d\n", displayMode);

  display.clearDisplay();

  switch (displayMode) {
    case 0: drawScreen1(); break;
    case 1: drawScreen2(); break;
    case 2: drawScreen3(); break;
    case 3: drawScreen4(); break;
    default:
      Serial.printf("[OLED] Unknown display mode: %d\n", displayMode);
      break;
  }

  display.display();
  Serial.println("[OLED] Display updated");
}

// Добавление уведомления
void addNotification(const char* msg, uint8_t priority) {
  if (notificationCount < MAX_NOTIFICATIONS) {
    strncpy(notifications[notificationCount].message, msg, 23);
    notifications[notificationCount].timestamp = millis();
    notifications[notificationCount].priority = priority;
    notificationCount++;
  }
}

// Cycle display modes (can be called from button press or timer)
void cycleDisplayMode() {
  displayMode = (displayMode + 1) % 4; // 4 режима: 0,1,2,3
  updateDisplay();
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

// Инициализация OLED
bool initOLED() {
  Serial.println("[OLED] Starting OLED initialization...");

  // Настройка RST пина
  pinMode(OLED_RESET, OUTPUT);
  digitalWrite(OLED_RESET, LOW);
  delay(10);
  digitalWrite(OLED_RESET, HIGH);
  delay(10);

  // Инициализация I2C
  Wire.begin(17, 18); // SDA=17, SCL=18 for Heltec WiFi LoRa 32 V3
  Serial.println("[OLED] I2C initialized");

  // Проверка подключения дисплея
  Wire.beginTransmission(OLED_I2C_ADDR);
  byte error = Wire.endTransmission();
  Serial.printf("[OLED] I2C scan result: %d (0=success, 4=NACK)\n", error);

  if (error == 0) {
    Serial.println("[OLED] I2C device found at address 0x3C");
  } else {
    Serial.printf("[OLED] I2C device not found at address 0x3C, error: %d\n", error);
  }

  // Попытка инициализации дисплея
  Serial.println("[OLED] Calling display.begin()...");
  bool result = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR);

  if (result) {
    oledInitialized = true;
    Serial.println("[OLED] OLED initialized successfully");

    // Показываем начальный экран
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.println("AETHER MESH v3.2");
    display.setCursor(0, 10);
    display.println("OLED Ready!");
    display.setCursor(0, 20);
    display.printf("I2C OK: %d", error);
    display.display();

    Serial.println("[OLED] Initial screen displayed");
    delay(3000); // Показываем экран дольше для диагностики

    return true;
  } else {
    Serial.println("[OLED] OLED initialization failed - display.begin() returned false");
    oledInitialized = false;
    return false;
  }
}

#endif // ENABLE_OLED
