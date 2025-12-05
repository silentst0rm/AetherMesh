#ifndef OLED_MANAGER_H
#define OLED_MANAGER_H

#define ENABLE_OLED

#ifdef ENABLE_OLED
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

// OLED дисплей SSD1306 (0.96", 128x64)
#define OLED_WIDTH      128
#define OLED_HEIGHT     64
#define OLED_RESET      21  // GPIO 21 - Reset pin for OLED display
#define OLED_I2C_ADDR   0x3C

// Кнопка для переключения режимов дисплея
#define BUTTON_PIN      0   // GPIO 0 (USER button on Heltec WiFi LoRa 32 V3)

// --- OLED дисплей ---
extern Adafruit_SSD1306 display;

// --- OLED состояние ---
extern uint32_t lastDisplayUpdate;
extern uint8_t displayMode;
extern bool oledInitialized;

// --- Button handling ---
extern uint32_t lastButtonPress;
extern bool lastButtonState;

// --- Notifications ---
#define MAX_NOTIFICATIONS 5
struct Notification {
  char message[24];
  uint32_t timestamp;
  uint8_t priority; // 0=info, 1=warning, 2=error, 3=success
};

extern Notification notifications[MAX_NOTIFICATIONS];
extern uint8_t notificationCount;

bool initOLED();
void updateDisplay();
void addNotification(const char* message, uint8_t priority);
void handleButton();
void checkOLEDHealth();
void drawVLine(int x, int y1, int y2);
void drawBatteryIconModern(int x, int y, int level);
void drawPaginationModern(int currentPage);

#endif // ENABLE_OLED

#endif // OLED_MANAGER_H
