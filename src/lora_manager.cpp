#include "lora_manager.h"
#include "config_manager.h"

// --- Радио через Module (RadioLib требует Module*) ---
Module mod(RADIO_CS_PIN, RADIO_DIO1_PIN, RADIO_RST_PIN, RADIO_BUSY_PIN);
SX1262 radio(&mod);

// --- Состояние ---
volatile bool rxFlag = false;
float lastRSSI = -120.0;

// --- Обработчик прерывания для приема ---
void setRxFlag() {
  rxFlag = true;
}

// --- Инициализация LoRa ---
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
