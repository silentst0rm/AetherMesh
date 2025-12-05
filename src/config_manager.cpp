#include "config_manager.h"

#define JSON_CAP 1024

LoRaConfig lcfg;
NetworkStats stats;

// --- Загрузка конфигурации ---
bool loadConfig() {
  if (!LittleFS.exists("/config.json")) return false;

  File file = LittleFS.open("/config.json", "r");
  if (!file) return false;

  StaticJsonDocument<JSON_CAP> doc;
  DeserializationError err = deserializeJson(doc, file);
  file.close();

  if (err) {
    Serial.println("[CONFIG] JSON parse error");
    return false;
  }

  // Загрузка LoRa настроек
  lcfg.freq = doc["freq"] | DEFAULT_LORA_FREQ;
  lcfg.bw = doc["bw"] | DEFAULT_LORA_BW;
  lcfg.sf = doc["sf"] | DEFAULT_LORA_SF;
  lcfg.cr = doc["cr"] | DEFAULT_LORA_CR;
  lcfg.syncWord = doc["sync"] | DEFAULT_LORA_SYNC_WORD;
  lcfg.power = doc["pwr"] | DEFAULT_LORA_PWR;

  if (doc.containsKey("token")) lcfg.adminToken = String((const char*)doc["token"]);
  if (doc.containsKey("name")) lcfg.deviceName = String((const char*)doc["name"]);

  // Загрузка статистики
  stats.txPackets = doc["stats"]["tx"] | 0;
  stats.rxPackets = doc["stats"]["rx"] | 0;
  stats.crcErrors = doc["stats"]["crc"] | 0;

  Serial.println("[CONFIG] Configuration loaded");
  return true;
}

// --- Сохранение конфигурации ---
bool saveConfig() {
  StaticJsonDocument<JSON_CAP> doc;

  // Сохранение LoRa настроек
  doc["freq"] = lcfg.freq;
  doc["bw"] = lcfg.bw;
  doc["sf"] = lcfg.sf;
  doc["cr"] = lcfg.cr;
  doc["sync"] = lcfg.syncWord;
  doc["pwr"] = lcfg.power;

  if (lcfg.adminToken.length()) doc["token"] = lcfg.adminToken.c_str();
  if (lcfg.deviceName.length()) doc["name"] = lcfg.deviceName.c_str();

  // Сохранение статистики
  doc["stats"]["tx"] = stats.txPackets;
  doc["stats"]["rx"] = stats.rxPackets;
  doc["stats"]["crc"] = stats.crcErrors;

  File file = LittleFS.open("/config.json", "w");
  if (!file) {
    Serial.println("[CONFIG] Failed to open config file for writing");
    return false;
  }

  if (serializeJson(doc, file) == 0) {
    Serial.println("[CONFIG] Failed to write config");
    file.close();
    return false;
  }

  file.close();
  Serial.println("[CONFIG] Configuration saved");
  return true;
}
