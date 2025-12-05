#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>

#define FW_VERSION 0x32  // v3.2

// --- Сеть ---
extern AsyncWebServer server;

// --- Состояние ---
extern volatile bool needUpdateAP;

void initWiFi();
void updateAPName();
bool checkApiToken(AsyncWebServerRequest* req);

#endif // WIFI_MANAGER_H
