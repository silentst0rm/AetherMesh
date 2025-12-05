#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include <Arduino.h>
#include <LittleFS.h>
#include <ArduinoJson.h>

// --- Конфигурация по умолчанию ---
#define DEFAULT_LORA_FREQ 868.0     // MHz
#define DEFAULT_LORA_BW   125.0     // kHz
#define DEFAULT_LORA_SF   9
#define DEFAULT_LORA_CR   5
#define DEFAULT_LORA_SYNC_WORD 0x12
#define DEFAULT_LORA_PWR  22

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
};

// --- Статистика сети ---
struct NetworkStats {
  uint32_t txPackets = 0;
  uint32_t rxPackets = 0;
  uint32_t crcErrors = 0;
  uint32_t wsClients = 0;
};

extern LoRaConfig lcfg;
extern NetworkStats stats;

bool loadConfig();
bool saveConfig();

#endif // CONFIG_MANAGER_H
