# Copilot instructions for AetherMesh

Короткие, практические инструкции для AI-агентов, чтобы быстро быть продуктивными в этом репозитории.

- Основная цель проекта: прошивка для Heltec WiFi LoRa 32 V3 (ESP32-S3) — создаёт Wi‑Fi AP, принимает/передаёт LoRa пакеты и предоставляет веб-интерфейс + WebSocket.

- Ключевые файлы/папки:
  - `platformio.ini` — окружение, аппаратная конфигурация, `lib_deps`, `board_build.partitions`.
  - `src/AetherMesh.ino` — главный файл: инициализация LittleFS, WiFi AP, LoRa (RadioLib/SX1262), AsyncWebServer и WebSocket (`/ws`).
  - `data/` — файлы веб-интерфейса (`index.html`, `app.js`, `style.css`) загружаются в LittleFS (см. uploadfs).
  - `lib/` — дополнительные локальные библиотеки (здесь README).

- Быстрая архитектура и потоки данных:
  - Устройство поднимает Wi‑Fi AP (`WiFi.softAP`) и HTTP сервер; клиент подключается к AP и открывает веб UI.
  - WebSocket на сервере доступен по пути `/ws` для двунаправленной передачи (клиент -> прошивка -> LoRa и LoRa -> прошивка -> WS).
  - Формат LoRa-пакета в проекте: первый байт — `type`, затем 4 байта — senderId/receiverId (big-endian), далее payload (max 256). См. `onWsEvent` и обработчики в `src/AetherMesh.ino`.
  - Конфигурация радиопараметров хранится в `/config.json` (LittleFS) и читается/сохраняется через API `/api/config`.

- Полезные детали по коду (конкретные места):
  - Радио: `Module mod(...)` + `SX1262 radio(&mod)` (пины: `RADIO_CS_PIN`, `RADIO_DIO1_PIN`, `RADIO_RST_PIN`, `RADIO_BUSY_PIN` в начале `AetherMesh.ino`).
  - Web API: `GET /api/stats`, `GET|POST /api/config`, OTA `POST /update`, WebSocket `/ws`.
  - LittleFS: `LittleFS.begin(true)` и работа с файлами `/config.json` (ArduinoJson, capacity 256).
  - Логирование по Serial: `Serial.begin(115200)` — ищите строки `LoRa started`, `HTTP server started`, `AP:` для быстрой диагностики.

- Часто используемые команды (PlatformIO, терминал zsh):
  - Сборка: `pio run -e heltec_wifi_lora_32_v3`
  - Заливка прошивки: `pio run -e heltec_wifi_lora_32_v3 -t upload`
  - Заливка файлов LittleFS (upload filesystem):
    - `pio run -e heltec_wifi_lora_32_v3 -t uploadfs`  (или `platformio run --environment heltec_wifi_lora_32_v3 --target uploadfs`)
  - Открыть монитор порта: `pio device monitor -e heltec_wifi_lora_32_v3` (скорость 115200 из `platformio.ini`).

- Проект-специфические конвенции и ограничения:
  - LittleFS используется для веб-ресурсов и `config.json`. Любые изменения в `data/` требуют `uploadfs`.
  - JSON-парсинг и буферы ограничены: `JSON_CAP = 256` и LoRa payload ограничен ~256 байт — не менять без проверки памяти.
  - WebSocket бинарные сообщения: первые 2 байта используются для метрик при отправке клиентам (`mapRssi` и SNR), см. `sendToWsWithMetrics`.
  - FW версия хранится в `FW_VERSION` (`0x32`), используется в heartbeat.

- Работа с LoRa и формат пакетов (быстрое руководство):
  - От устройства к WS: в `handle*` функциях пакет отправляется в бинарном виде и предваряется двумя метриками (`mapRssi`, `snr`).
  - От WS к LoRa: WebSocket сервер получает бинар в `onWsEvent`, формирует пакет: `[type][myNodeId(4)][payload...]` и вызывает `transmitLoRa`.

- Отладка и полезные проверки перед PR:
  - Убедитесь, что `config.json` в LittleFS имеет корректные поля (`freq`, `bw`, `sf`, `cr`, `sync`, `pwr`).
  - После правок в `data/` загрузите FS: `pio run -e heltec_wifi_lora_32_v3 -t uploadfs`.
  - При изменениях пинов SX1262 сверяйте их с платой — определения в `AetherMesh.ino`.
  - Проверяйте логи в `pio device monitor` на сообщения об успешной инициализации радио и HTTP.

- Что не менять без обсуждения:
  - `JSON_CAP` и фиксированные размеры буферов (256) — изменение может привести к переполнениям.
  - Бинарный формат WS/LoRa без изменения обеих сторон (клиент JS + прошивка).

Если что-то непонятно или требуется добавить примеры для API/форматов пакетов — скажите, я дополню (например, вставлю пример WebSocket-пакета или примеры `config.json`).

*** Конец инструкции
