# ESP32-C6 Spotify Mini Player

Autonomous Spotify Mini Player built on the **Waveshare ESP32-C6-Zero** using **ESP-IDF v6.1.1**. Connects directly to the Spotify Web API over HTTPS to display live track metadata, 4-bit grayscale album art on a 1.5" OLED, song progress on a WS2812 RGB LED bar, and physical playback controls.

## Features
- **Live Track Info & UI:** Track title, artist, playback status (`PLAYING` / `PAUSED`), animated equalizer, and real-time progress bar on a 128×128 SSD1327 OLED.
- **Album Art Decoding:** Fetches 64×64 JPEG thumbnails from Spotify CDN (`i.scdn.co`), decodes via `esp_jpeg`, and renders in 4-bit grayscale.
- **Visual Progress Bar:** 8-bit WS2812 RGB LED bar driven via RMT showing track completion in Spotify green.
- **Hardware Controls:** 3 tactile push buttons for `Previous`, `Play/Pause`, and `Next` (requires Spotify Premium).

## Hardware & Pinout (Waveshare ESP32-C6-Zero)

| Peripheral | Pin / Signal | ESP32-C6 GPIO |
| :--- | :--- | :--- |
| **1.5" OLED (SSD1327 SPI)** | CS / SCLK / MOSI / DC / RST | `GPIO 0` / `1` / `2` / `3` / `5` |
| **8-Bit WS2812 LED Bar** | DIN | `GPIO 14` |
| **Button: Previous** | Active-Low (Internal Pull-Up) | `GPIO 18` |
| **Button: Play / Pause** | Active-Low (Internal Pull-Up) | `GPIO 19` |
| **Button: Next** | Active-Low (Internal Pull-Up) | `GPIO 20` |

## Setup & Build
1. Create an app in the [Spotify Developer Dashboard](https://developer.spotify.com/dashboard) and add `http://127.0.0.1:8888/callback` as a Redirect URI.
2. Run `python get_token.py` to generate your Refresh Token.
3. Create `main/secrets.h` with `WIFI_SSID`, `WIFI_PASS`, `SPOTIFY_CLIENT_ID`, `SPOTIFY_CLIENT_SECRET`, and `SPOTIFY_REFRESH_TOKEN`.
4. Build and flash:
   ```bash
   idf.py set-target esp32c6
   idf.py build flash monitor
