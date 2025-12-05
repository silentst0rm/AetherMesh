#ifndef WEB_SERVER_H
#define WEB_SERVER_H

#include <ESPAsyncWebServer.h>
#include <AsyncTCP.h>
#include <Update.h>

#define FW_VERSION 0x32  // v3.2

// --- WebSocket ---
extern AsyncWebSocket ws;

// --- API Functions ---
void handleGetStats(AsyncWebServerRequest* req);
void handleGetConfig(AsyncWebServerRequest* req);
void handleSetConfig(AsyncWebServerRequest* req, uint8_t* data, size_t len, size_t index, size_t total);
void handleOTAUpload(AsyncWebServerRequest* request, const String& filename, size_t index, uint8_t* data, size_t len, bool final);

// --- Web Server Setup ---
void setupWebServer();

#endif // WEB_SERVER_H
