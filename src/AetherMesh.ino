// Main application file for AetherMesh
// This file includes all modules and provides setup/loop functions

// Core includes
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <RadioLib.h>
#include <LittleFS.h>
#include <Update.h>
#include <ArduinoJson.h>

// OLED support
#define ENABLE_OLED
#ifdef ENABLE_OLED
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#endif

// Include all modules
#include "config_manager.h"
#include "wifi_manager.h"
#include "lora_manager.h"
#include "oled_manager.h"
#include "web_server.h"

// Global variables
uint32_t myNodeId = 0;

// --- Setup function ---
void setup() {
  Serial.begin(115200);
  delay(100);
  randomSeed(ESP.getEfuseMac());

  myNodeId = (uint32_t)ESP.getEfuseMac();

  Serial.printf("[SYSTEM] AetherMesh v%d.%d starting...\n", FW_VERSION >> 4, FW_VERSION & 0x0F);
  Serial.printf("[SYSTEM] Node ID: 0x%08X\n", myNodeId);

  // Initialize LittleFS
  if (!LittleFS.begin(true)) {
    Serial.println("[SYSTEM] LittleFS init failed");
    return;
  }
  Serial.println("[SYSTEM] LittleFS initialized");

  // Load configuration
  loadConfig();

  // Initialize WiFi
  initWiFi();

  // Initialize LoRa
  if (!initRadio()) {
    Serial.println("[SYSTEM] LoRa initialization failed");
  }

  // Initialize OLED
#ifdef ENABLE_OLED
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  initOLED();
#endif

  // Setup web server
  setupWebServer();

  Serial.println("[SYSTEM] Initialization complete");
}

// --- Main loop ---
void loop() {
  // Handle WiFi AP name updates
  if (needUpdateAP) {
    needUpdateAP = false;
    updateAPName();
  }

  // Handle LoRa packets
  if (rxFlag) {
    rxFlag = false;

    int len = radio.getPacketLength();
    if (len <= 0) {
      radio.startReceive();
      ws.cleanupClients();
      return;
    }

    const int MAX_RX = 256;
    uint8_t buf[MAX_RX];
    if (len > MAX_RX) len = MAX_RX;

    int rd = radio.readData(buf, len);
    if (rd == RADIOLIB_ERR_CRC_MISMATCH) {
      stats.crcErrors++;
      // Add notification every 10 CRC errors
      if (stats.crcErrors % 10 == 0) {
        addNotification("CRC errors detected", 2);
      }
      radio.startReceive();
      ws.cleanupClients();
      return;
    }

    stats.rxPackets++;
    Serial.printf("[LORA] Received packet: %d bytes, RSSI: %.1f\n", len, radio.getRSSI());
    lastRSSI = radio.getRSSI();

    // Process packet here if needed
    // For now, just acknowledge receipt
    radio.startReceive();
    ws.cleanupClients();
  }

  // Update OLED display periodically
#ifdef ENABLE_OLED
  static uint32_t lastButtonCheck = 0;
  uint32_t now = millis();

  // Handle button press
  if (now - lastButtonCheck > 50) {
    handleButton();
    lastButtonCheck = now;
  }

  // Update display periodically
  if (oledInitialized && now - lastDisplayUpdate > 5000) {  // Update every 5 seconds
    Serial.println("[MAIN] Updating OLED display");
    updateDisplay();
    lastDisplayUpdate = now;
  } else if (!oledInitialized && now % 10000 == 0) {  // Log every 10 seconds if not initialized
    Serial.println("[MAIN] OLED not initialized yet");
  }

  // Check OLED health
  static uint32_t lastHealthCheck = 0;
  if (now - lastHealthCheck > 30000) {  // Check every 30 seconds
    checkOLEDHealth();
    lastHealthCheck = now;
  }
#endif

  // Clean up WebSocket connections
  ws.cleanupClients();

  delay(10);  // Small delay to prevent watchdog issues
}
