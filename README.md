# ESP Desk Bar

A WiFi-controlled LED matrix desk bar built on a **NodeMCU 1.0 (ESP8266-12F)** driving **4× MAX7219 8x8 dot matrix modules** (32×8 pixels), housed in a 3D-printed case. Everything is controlled from a clean web interface on your phone — custom text, a digital clock, and even playable mini-games.

<p align="center">
  <img src="images/desk-bar.jpeg" alt="ESP Desk Bar" width="420">
</p>

## Features

- 📱 **Web control panel** — mobile-friendly dark UI served directly from the ESP8266. Connect from any phone/PC on the same network, no app needed.
- ✍️ **Custom text** — scrolling or still, with speed and brightness sliders.
- 💾 **Persistent memory** — text, mode, brightness, speed, and timezone are saved to EEPROM and restored automatically after power-off.
- 🕐 **Clock mode** — still (non-scrolling) 12-hour time with a blinking colon and its **own brightness setting**. The top-right corner pixel lights up to indicate **PM**.
  - Syncs via internet **NTP** when available.
  - **No internet? No problem** — the web page automatically pushes your phone's clock to the display when you open it.
- 🎮 **Built-in games**, playable from the browser (touch buttons or keyboard):
  - 🦖 **Dino** — jump over cacti (Space / big Jump button). Speeds up as you score.
  - 🐍 **Snake** — on-screen d-pad or arrow keys.
- 📡 **Hotspot fallback** — if home WiFi is unreachable it creates access point `LightBar` (password `12345678`) at `192.168.4.1`.
- 🌐 On boot, the display scrolls its IP address once so you know where to connect.

## Hardware

| Part | Qty |
|---|---|
| NodeMCU 1.0 (ESP8266 ESP-12E/12F) | 1 |
| MAX7219 8x8 dot matrix module (FC-16, 4-in-1 or 4 singles chained) | 4 |
| 5V power supply (≥1A recommended — 4 modules at full brightness draw ~600 mA+) | 1 |
| 3D-printed case | optional |

### Wiring

| MAX7219 module | NodeMCU pin | Note |
|---|---|---|
| VCC | VU / 5V | Use a proper 5V supply |
| GND | GND | |
| DIN | **D7** (GPIO13) | Hardware SPI MOSI — fixed |
| CLK | **D5** (GPIO14) | Hardware SPI SCK — fixed |
| CS  | **D6** (GPIO12) | Changeable via `CS_PIN` in the sketch |

## Getting started

1. **Arduino IDE setup**
   - Install the ESP8266 board package (Boards Manager URL: `http://arduino.esp8266.com/stable/package_esp8266com_index.json`).
   - Select board **NodeMCU 1.0 (ESP-12E Module)**.
   - Install the **MD_Parola** library by majicDesigns from the Library Manager (it pulls in `MD_MAX72XX` automatically).
2. **Configure** — open [`esp_lightbar/esp_lightbar.ino`](esp_lightbar/esp_lightbar.ino) and set your WiFi at the top:
   ```cpp
   const char* WIFI_SSID = "YOUR_WIFI_NAME";
   const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
   ```
3. **Upload** the sketch.
4. **Connect** — the display scrolls its IP on boot (also printed on the Serial Monitor at 115200 baud). Open that IP in a browser, e.g. `http://192.168.1.50`.
   - If WiFi fails, join the hotspot `LightBar` (pass `12345678`) and open `http://192.168.4.1`.

## Web API

The UI uses these endpoints — handy if you want to script the display:

| Endpoint | Description |
|---|---|
| `/` | Control panel web page |
| `/status` | JSON status (mode, message, settings, time, score) |
| `/set?msg=Hi&scroll=1&speed=5&bright=4` | Show text (saved to EEPROM) |
| `/clock?tz=330&bright=2` | Clock mode; `tz` = UTC offset in minutes |
| `/cbright?v=2` | Live clock brightness (0–15) |
| `/settime?epoch=1751980000` | Set time from UTC epoch seconds (used for phone sync) |
| `/game?g=dino` \| `/game?g=snake` | Start a game |
| `/btn?b=jump\|up\|down\|left\|right` | Game controls (any button restarts after game over) |
| `/stop` | Exit game, return to saved text/clock |

## Troubleshooting

- **Text mirrored or scrambled** → change `HARDWARE_TYPE` in the sketch to `PAROLA_HW`, `GENERIC_HW`, or `ICSTATION_HW`.
- **Games/PM-dot mirrored left-right only** → flip the coordinate mapping in `setPix()` (one-line change, noted in the code).
- **Clock shows `--:--`** → no time source yet. Open the control page once (syncs from your phone), or wait for NTP if the network has internet. Time is re-synced automatically; it is lost on power-off (no battery-backed RTC).
- **Display dim or resets** → power the modules from a real 5V supply, not the laptop USB port.

## License

MIT — do whatever you like, attribution appreciated.
