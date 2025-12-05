#ifndef LORA_MANAGER_H
#define LORA_MANAGER_H

#include <RadioLib.h>

// Пины SX1262 (проверь под свою плату)
#define RADIO_CS_PIN    8
#define RADIO_DIO1_PIN  14
#define RADIO_RST_PIN   12
#define RADIO_BUSY_PIN  13

// --- Радио через Module (RadioLib требует Module*) ---
extern Module mod;
extern SX1262 radio;

// --- Состояние ---
extern volatile bool rxFlag;
extern float lastRSSI;

bool initRadio();
void transmitLoRa(const uint8_t* data, size_t len);
void setRxFlag();

#endif // LORA_MANAGER_H
