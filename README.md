# 🌐 AetherMesh v3.2 - LoRa Mesh Network with OLED Display

**ESP32-S3 LoRa Mesh Network Device with Advanced OLED Interface**

![Version](https://img.shields.io/badge/version-3.2.0-blue)
![Platform](https://img.shields.io/badge/platform-ESP32--S3-green)
![License](https://img.shields.io/badge/license-MIT-yellow)

## ✨ Features

### 🔗 Network Capabilities
- **LoRa Mesh Network** - Decentralized communication between devices
- **WiFi AP Mode** - Web interface access point
- **WebSocket Real-time Communication** - Live data streaming
- **REST API** - Full configuration and monitoring API
- **Multi-browser Support** - Safari compatibility with storage fallbacks

### 📺 Advanced OLED Display
- **4 Display Modes** with smooth transitions
- **Graphical UI Elements** - Frames, progress bars, icons
- **Real-time Notifications** - System events and alerts
- **Smart Formatting** - K/M suffixes for large numbers
- **Status Indicators** - Visual feedback for all systems

### 🛠️ Hardware Support
- **Heltec WiFi LoRa 32 V3** board
- **SSD1306 OLED Display** (128x64 I2C)
- **SX1262 LoRa Module** with RadioLib
- **ESP32-S3** microcontroller

## 📱 OLED Display - Modern "Variant A" Design

**Современный чистый дизайн с графическими элементами для эффективного считывания информации.**

### 🎨 Особенности дизайна:
- **Трёхзонная структура**: статус-бар, контент, навигация
- **Графические элементы**: иконки, прогресс-бары, разделители
- **Два размера шрифтов**: S (мелкий) и M (средний жирный)
- **Визуальная иерархия**: важная информация выделена
- **Быстрая навигация**: пагинация в нижней части

### 📐 Структура экрана:
```
┌─ СТАТУС-БАР (Y:0-10) ─┐
│ Заголовок системы     │
│ [🔋80%]               │ ← иконка батареи
├───────────────────────┤ ← разделительная линия
│ ОСНОВНОЙ КОНТЕНТ      │
│ (Y:11-56)             │ ← данные экрана
│                       │
│                       │
│                       │
├───────────────────────┤
│ •••• •                │ ← пагинация (активный экран)
└───────────────────────┘
```

## 📱 OLED Display Modes

### 1. 📊 Main Information (Screen 1) (Screen 1)
```
AETHER MESH v3.2 [🔋80%]
─────────────────────────
NODE:     DEADC0DE
AP:       Aether-Device
WiFi:     ████████ 3/10
Radio:    OK RSSI:-85
•••••     ← пагинация
```

### 2. 📈 Network Statistics (Screen 2)
```
AETHER MESH v3.2 [🔋80%]
─────────────────────────
NET STATS ────────────── LORA CFG
TX:1.2K         Freq:868.1
RX:856          SF:9 BW:125
CRC:23          PWR:22dBm
WS:3
• •••     ← пагинация
```

### 3. 🔧 System Information (Screen 3)
```
AETHER MESH v3.2 [🔋80%]
─────────────────────────
MEM USAGE: 76% (245/320K)
████████████████████░░░░
UP        TEMP      BAT
2h 34m   28.5C     3.85V
•• •     ← пагинация
```

### 4. 🔔 Notifications (Screen 4)
```
AETHER MESH v3.2 [🔋80%]
─────────────────────────
[+] Client connected
[!] CRC errors detected
[█] Radio timeout (критично)
[-] System started
••• •     ← пагинация
```

## 🚀 Quick Start

### Prerequisites
- PlatformIO IDE or CLI
- USB cable for programming
- Heltec WiFi LoRa 32 V3 board

### Installation
```bash
# Clone the repository
git clone <repository-url>
cd AetherMeshCursor

# Build and upload
pio run -t upload
pio run -t uploadfs
```

### First Boot
1. Device starts in AP mode: `Aether-[NodeID]`
2. Connect to WiFi network
3. Open browser: `http://192.168.4.1`
4. Configure LoRa settings and device name

## 🎛️ OLED Controls

- **USER Button** - Cycle through display modes (4 modes total)
- **Auto-update** - Display refreshes every 2 seconds
- **Power-efficient** - OLED turns off during deep sleep

## 🔧 Configuration

### LoRa Settings
```json
{
  "freq": 868.0,
  "bw": 125.0,
  "sf": 9,
  "cr": 5,
  "power": 22
}
```

### Device Settings
```json
{
  "deviceName": "MyDevice",
  "adminToken": "your-token",
  "updateInterval": 2000
}
```

## 🌐 API Endpoints

### Core API
- `GET /api/stats` - System statistics
- `GET /api/config` - Current configuration
- `POST /api/config` - Update configuration
- `GET /api/oled` - OLED display status

### WebSocket Events
- `stats` - Real-time statistics
- `message` - Incoming LoRa messages
- `notification` - System notifications

## 🔍 Troubleshooting

### OLED Display Issues
```bash
# Check I2C connection
# GPIO 17 (SDA), GPIO 18 (SCL), GPIO 21 (RST)
```

### Safari Compatibility
- Uses multi-level storage: IndexedDB → Cache API → WebSQL → localStorage
- Graceful degradation for private browsing mode

### LoRa Communication
- Check frequency settings (433/868/915 MHz depending on region)
- Verify antenna connection
- Monitor RSSI and SNR values

## 📊 Performance

- **Flash Usage**: ~27% (899KB / 3.3MB)
- **RAM Usage**: ~14% (46KB / 320KB)
- **Update Interval**: 2 seconds (configurable)
- **Power Consumption**: ~150mA active, ~50mA idle

## 🤝 Contributing

1. Fork the repository
2. Create feature branch (`git checkout -b feature/amazing-feature`)
3. Commit changes (`git commit -m 'Add amazing feature'`)
4. Push to branch (`git push origin feature/amazing-feature`)
5. Open Pull Request

## 📄 License

This project is licensed under the MIT License - see the [LICENSE](LICENSE) file for details.

## 🙏 Acknowledgments

- **RadioLib** - LoRa communication library
- **ESPAsyncWebServer** - Async web server
- **Adafruit GFX/SSD1306** - OLED display drivers
- **ArduinoJson** - JSON parsing library

---

**Made with ❤️ for IoT mesh networking**
