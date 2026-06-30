# ESP32 Sandbox

A PlatformIO-based sandbox project for experimenting with WS2812 LED strips/rings on ESP32 hardware. Includes an OTA (Over-the-Air) firmware update utility and a GPIO pin-finder mode to identify the correct data pin for your LED hardware.

## Features

- **WS2812 LED control** via [FastLED](https://github.com/FastLED/FastLED) for a 24-LED ring or 64-LED strip
- **PIN_FINDER mode** — cycles through safe GPIO output pins while sending a WS2812 signal so you can visually identify which pin is connected to your LED data line
- **OTA firmware updates** via [ElegantOTA](https://github.com/ayushsharma82/ElegantOTA) (async mode) served over Wi-Fi
- **WebSerial** browser-based serial monitor accessible at `http://<device-ip>/webserial`
- **Button input** on GPIO 9

## Build Targets

| Environment | Board | Notes |
|---|---|---|
| `esp32dev` | Generic ESP32 (COM11) | OTA + FastLED, monitor at 115200 |
| `seeed_xiao_esp32s3` | Seeed XIAO ESP32-S3 (COM3) | FastLED + NimBLE + ezButton, 16 MB flash |
| `seeed_xiao_esp32s3_release` | Seeed XIAO ESP32-S3 | Release build, no debug flags |
| `native` | PC (MinGW) | Unit tests only (`test/test_unit/`) |

## Getting Started

### Prerequisites

- [VS Code](https://code.visualstudio.com/) with the [PlatformIO IDE extension](https://platformio.org/install/ide?install=vscode)

### Setup

1. Clone or download this repository.
2. Copy or create `src/my_secrets.h` with your Wi-Fi credentials (see [Secrets](#secrets)).
3. Open the project folder in VS Code; PlatformIO will install dependencies automatically.
4. Select the desired build environment from the PlatformIO toolbar.

### Compile & Upload

```bash
# Upload to generic ESP32 on COM11
pio run -e esp32dev -t upload

# Upload to Seeed XIAO ESP32-S3 on COM3
pio run -e seeed_xiao_esp32s3 -t upload

# Open serial monitor
pio device monitor
```

## Feature Flags (`main.cpp`)

Toggle these `#define` statements at the top of `src/main.cpp`:

| Flag | Effect |
|---|---|
| `LED_RING` | Configure FastLED for a 24-LED WS2812 ring |
| `SMALL_LED_STRIP` | Configure FastLED for a 64-LED WS2812 strip |
| `PIN_FINDER` | Enable pin-finder mode (disables FastLED/OTA) |
| `OTA_ENABLED` | Enable Wi-Fi + OTA update server + WebSerial |
| `BOARD_ESP32_FEATHER` | Add a 1 ms delay per loop tick (ESP32 Feather timing fix) |

> **Note:** `PIN_FINDER` takes priority — when defined, all FastLED and OTA code is excluded from compilation.

## PIN_FINDER Mode

When `PIN_FINDER` is defined, the firmware cycles through the following GPIO pins, sending a brief WS2812 "red" pulse on each for 2 seconds:

```
4, 13, 14, 16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33
```

Watch your LED strip and note the pin number printed on the serial monitor when the LEDs light up. Input-only pins (34–39), flash pins (6–11), and ESP32 strapping pins (0, 2, 5, 12, 15) are intentionally excluded.

## OTA Updates

When `OTA_ENABLED` is defined, the device connects to Wi-Fi and starts an async web server. Navigate to `http://<device-ip>/` in a browser for links to:

- `/update` — upload a new `.bin` firmware image
- `/webserial` — browser-based serial monitor

## Hardware Connections

| Signal | GPIO |
|---|---|
| WS2812 Data | 10 |
| Button | 9 |

## Secrets

`src/my_secrets.h` holds Wi-Fi credentials and **must not be committed to version control**.

```cpp
#define SECRET_SSID "YourNetworkName"
#define SECRET_PW   "YourPassword"
```

Add the file to `.gitignore`:

```
src/my_secrets.h
```

## Dependencies

| Library | Version | Used by |
|---|---|---|
| FastLED | ^3.6 / ^3.7.4 | All LED environments |
| ElegantOTA (async) | ^3.1.0 | `esp32dev` OTA |
| ESPAsyncWebServer-esphome | ^3.1.0 | `esp32dev` OTA |
| AsyncTCP-esphome | 2.0.0 | `esp32dev` OTA |
| WebSerial | ^1.4.0 | `esp32dev` OTA |
| ezButton | ^1.0.4 | `seeed_xiao_esp32s3` |
| NimBLE-Arduino | ^1.4.0 | `seeed_xiao_esp32s3` |
