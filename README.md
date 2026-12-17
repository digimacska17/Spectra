<div align="center">

<img src="https://readme-typing-svg.demolab.com?font=Fira+Code&weight=700&size=28&pause=1000&color=00B4D8&center=true&vCenter=true&width=600&lines=SPECTRA+%F0%9F%94%AC;TCS3448+WiFi+Spectral+Sensor;ESP32+%C2%B7+12+Channels+%C2%B7+Live+Browser+UI" alt="Typing SVG" />

<br/>

[![ESP32](https://img.shields.io/badge/ESP32-WiFi-00B4D8?style=for-the-badge&logo=espressif&logoColor=white)](https://www.espressif.com/)
[![PlatformIO](https://img.shields.io/badge/PlatformIO-Arduino-F5822A?style=for-the-badge&logo=platformio&logoColor=white)](https://platformio.org/)
[![ArduinoJson](https://img.shields.io/badge/ArduinoJson-v7-00979D?style=for-the-badge&logo=arduino&logoColor=white)](https://arduinojson.org/)
[![License](https://img.shields.io/badge/License-MIT-52E5A3?style=for-the-badge)](LICENSE)

<br/>

> **Turn an ESP32 and a TCS3448 spectral sensor into a full browser-based instrument.**
> No app. No Bluetooth. No cloud. Just WiFi and a browser.

<br/>

```
  407nm  424nm  450nm  473nm  516nm  546nm  560nm  596nm  636nm  687nm  748nm  855nm
   F1     F2     FZ     F3     F4     F5     FY    FXL     F6     F7     F8    NIR
   █▓     ██▓   ███▓  ████▓  █████  █████  ████▓  ███▓   ██▓    █▓     ░      ·
  violet  vio   blue   cyan  green  yel-g  yello  orange  red   d-red  nir   nir
```

</div>

---

## ✨ Features

<table>
<tr>
<td width="50%">

**📊 Live Spectral Chart**
- 12 channels rendered with true perceptual wavelength colours
- Real-time MAX / MIN / SAT markers
- Gradient under-curve fill per channel
- Calibration applied before display

</td>
<td width="50%">

**🎨 Colour Analysis**
- CCT in Kelvin (McCamy approximation)
- CRI — Colour Rendering Index
- Estimated illuminance in lux
- sRGB hex colour swatch + `#RRGGBB`
- R / G / B bar display (CIE XYZ integration)

</td>
</tr>
<tr>
<td>

**📡 WiFi — AP & Station**
- Creates its own hotspot by default (`192.168.4.1`)
- Joins your existing network in station mode
- mDNS — reachable as `http://spectra.local`
- Static IP support
- AP fallback if station connection fails

</td>
<td>

**⚖️ 3-Step Calibration**
- **Dark reference** — removes sensor noise floor
- **White reference** — normalises spectral response
- **Scale factors** — per-channel fine-tuning
- All saved to NVS flash, survive power cycles

</td>
</tr>
<tr>
<td>

**🔧 Full Sensor Control**
- Gain: 0.5× to 2048× (13 steps)
- Integration time (any value ≥ 0.006 ms)
- LED current 4–258 mA + auto mode
- SMUX: 6 / 12 / 18 channels
- Autozero modes

</td>
<td>

**💡 Extra**
- Flicker detection — 100 Hz & 120 Hz (hardware)
- Independent LED toggle in header
- Save named captures to RAM
- Export all captures as CSV
- Persistent config via NVS (survives reboot)

</td>
</tr>
</table>

---

## 🔌 Wiring

<div align="center">

```
  TCS3448 / AS7343          ESP32
  ┌─────────────┐          ┌──────────────┐
  │  SDA ───────┼──────────┼─── GPIO 4    │
  │  SCL ───────┼──────────┼─── GPIO 5    │
  │  VCC ───────┼──────────┼─── 3.3 V     │
  │  GND ───────┼──────────┼─── GND       │
  └─────────────┘          └──────────────┘
```

</div>

> Pins are set in `src/TCS3448Manager/TCS3448Types.h` — change `sdaPin` and `sclPin` to match your board.

---

## 🚀 Quick Start

**1 — Clone**
```bash
git clone https://github.com/YOUR_USERNAME/Spectra.git
cd Spectra
```

**2 — Flash firmware**
```bash
pio run --target upload
```

**3 — Flash web UI** *(required once, and again if you edit `data/index.html`)*
```bash
pio run --target uploadfs
```

**4 — Connect**

Connect your phone or laptop to the **`Spectra-ESP32`** WiFi network (open, no password), then open:

```
http://192.168.4.1
```

Press **START** on the Measurement page to begin acquisition.

> **Station mode:** Go to the WiFi page → Direct Connect → enter your SSID and password → Connect & Restart.
> After that use `http://spectra.local` or the IP shown in the header.

---

## 📁 Project Structure

```
Spectra/
├── 📂 data/
│   └── 📄 index.html              ← Self-contained web UI (served from LittleFS)
├── 📂 src/
│   ├── 📄 main.cpp                ← Entry point
│   ├── 📂 TCS3448Manager/         ← Sensor driver (gain, SMUX, flicker, LED)
│   │   ├── TCS3448Types.h         ← Config, sample and status structs
│   │   ├── TCS3448Manager.h/.cpp
│   │   └── TCS3448ConfigMath.h/.cpp
│   ├── 📂 wifi_server/            ← WiFi lifecycle + HTTP server + SSE
│   │   ├── WiFiConfig.h           ← Defaults and config struct
│   │   ├── WiFiManager.h/.cpp     ← AP/STA, mDNS, NVS, reconnection
│   │   ├── WebServer.h/.cpp       ← REST routes, SSE, calibration, captures
│   ├── 📂 nvs_manager/            ← Sensor config persistence
│   │   └── nvs_manager.h/.cpp
│   └── 📂 SerialCommand/          ← Serial debug commands
└── 📄 platformio.ini
```

---

## ⚖️ Calibration Pipeline

Calibration is applied **in firmware** before data reaches the browser:

```
Raw ADC count
    │
    ▼
 − dark[ ]          subtract dark reference (removes noise floor)
    │
    ▼
 ÷ white[ ]         divide by white reference (normalises spectral response)
    │
    ▼
 × factor[ ]        multiply by per-channel scale factor (user fine-tuning)
    │
    ▼
Browser (chart, colour metrics, captures)
```

**Recommended order:** dark first → white second → scale factors last.
All three arrays are saved to NVS and reload automatically on boot.

---

## 🌐 REST API

| Method | Endpoint | Description |
|--------|----------|-------------|
| `GET` | `/api/events` | SSE stream — `status` / `sample` / `config` events |
| `GET` | `/api/wifi/status` | Mode, IP, SSID, RSSI, MAC |
| `POST` | `/api/wifi/config` | Save & apply WiFi config |
| `GET` | `/api/wifi/scan` | Scan nearby networks |
| `POST` | `/api/wifi/reset` | Factory reset WiFi |
| `GET` | `/api/config` | Active sensor config |
| `POST` | `/api/config` | Apply sensor config *(partial body OK)* |
| `POST` | `/api/command` | `START` / `STOP` / `GET_STATUS` / `GET_CONFIG` |
| `GET` | `/api/captures` | List saved captures |
| `GET` | `/api/captures/:id` | Single capture JSON |
| `POST` | `/api/captures` | Save current sample `{"description":"..."}` |
| `POST` | `/api/captures/delete` | Delete by ID array `{"ids":[1,2]}` |
| `GET` | `/api/captures/export.csv` | Download all captures as CSV |
| `GET` | `/api/calibration/factors` | Per-channel scale factors |
| `POST` | `/api/calibration/factors` | Save factors `{"F1":0.95,"F6":1.10}` |
| `POST` | `/api/calibration/capture` | Capture dark or white reference |
| `POST` | `/api/calibration/reset` | Clear all calibration |

---

## 📦 Dependencies

| Library | Version | Purpose |
|---------|---------|---------|
| `adafruit/Adafruit AS7343` | `^1.1.0` | TCS3448 sensor driver |
| `ESP32Async/ESPAsyncWebServer` | `^3.11.0` | Non-blocking HTTP + SSE |
| `ESP32Async/AsyncTCP` | `^3.3.0` | Async TCP layer |
| `bblanchon/ArduinoJson` | `^7.0.0` | JSON for REST API |

PlatformIO installs all dependencies automatically on first build.

---

## 📡 How It Works

```
  ┌────────────┐   I²C    ┌─────────────────────────────────────┐
  │  TCS3448   │ ──────►  │  ESP32                               │
  │  AS7343    │          │                                      │
  │ 12 channel │          │  TCS3448Manager  ──► WebServer (SSE) │
  │  spectral  │          │  WiFiManager     ──► REST API        │
  │  sensor    │          │  NVS             ──► Persistence     │
  │            │          │  LittleFS        ──► index.html      │
  └────────────┘          └───────────────────────┬─────────────┘
                                                  │  WiFi
                                                  ▼
                                        ┌──────────────────┐
                                        │  Browser         │
                                        │  192.168.4.1  or │
                                        │  spectra.local   │
                                        └──────────────────┘
```

The browser connects once and receives all updates via a persistent **Server-Sent Events** stream — no polling, no WebSocket setup needed. The REST API handles commands and configuration changes.

---

<div align="center">

**Made with ❤️ for spectral measurement**

[![ESP32](https://img.shields.io/badge/ESP32-WiFi_Web_UI-00B4D8?style=flat-square&logo=espressif&logoColor=white)](https://www.espressif.com/)
[![PlatformIO](https://img.shields.io/badge/Built_with-PlatformIO-F5822A?style=flat-square&logo=platformio&logoColor=white)](https://platformio.org/)
[![MIT](https://img.shields.io/badge/License-MIT-52E5A3?style=flat-square)](LICENSE)

</div>
