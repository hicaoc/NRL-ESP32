# Chapter 1: Hardware Selection, Unboxing & GPIO Overview

[← Manual Index](README.md) | [Next: Flashing & OTA →](02-flashing-and-ota.md)

---

## 1. Beginner Guide: Choosing the Right Board

One unified NRL-ESP32 codebase supports **9 hardware targets** (6 × ESP32-S3 + 3 × ESP32-S31):

| Goal | Recommended Board | Key Highlights |
|---|---|---|
| Pocket portable Wi-Fi transceiver | **`gezipai`** | 240×240 ST7789 color LCD, battery, ES7210+ES8311 audio, 4 tactile keys |
| True outdoor handheld with no Wi-Fi needed | **`gezipai_4g`** | Onboard **ML307R 4G LTE Cat.1** modem + 3.5mm headphone insert auto-mute |
| Handheld with built-in UHF analog RF + internet bridge | **`bh4tdv_rf`** | BI4UMD mainboard + companion RF board (SR-110U) + compass/AHT20 |
| Fixed Moto 3188 mobile radio gateway | **`bh4tdv`** | Dedicated 3188 interface, 3-bit channel selector (0–7), SCI serial |
| Dual-radio gateway + offline audio self-test | **`bh4tdv_2900w`** | Dual PTT/SQL with invertible polarity, offline LOOP test button (`IO1`) |
| Desktop touch screen + web radio / BT headset / AI | **`s31_korvo`** / **`esp_mosaico`** | ESP32-S31 platform with 800×480 RGB or 480×480 QSPI AMOLED touchscreen |
| Rack/shack wired Gigabit Ethernet reliability | **`s31_function_coreboard`** | ESP32-S31 + YT8531 Gigabit Ethernet (with automatic Wi-Fi fallback) |

### Hardware Showcase

<div align="center">
  <img src="../../gezipai.jpg" alt="Gezipai ESP32-S3 Portable Terminal" width="31%" />
  <img src="../../NRL3188.jpg" alt="BH4TDV NRL-3188 Control Board" width="31%" />
  <img src="../../main2.jpg" alt="ESP32-S31 Korvo Touch Interface" width="31%" />
</div>

<div align="center">
  <img src="../../ESP32-S31-Korvo-1.png" alt="ESP32-S31-Korvo-1" width="46%" />
  <img src="../../ESP32-S31-Function-CoreBoard-1.png" alt="ESP32-S31-Function-CoreBoard-1" width="46%" />
</div>

---

## 2. Gezipai 4G Display, Buttons & Peripherals Diagram

![Gezipai 4G Display and Pinout Diagram](../assets/gezipai-4g-screen-layout.en.svg)

### Status LED Quick Reference
- **NET LED (Blue)**: Fast blink = offline / reconnecting / Config AP mode; Solid = network connected and linked to server.
- **PTT LED (Red)**: Lit while transmitting locally or keying an attached external radio.
- **SQL / AUDIO LED (Green)**: Lit while receiving radio squelch or inbound network audio.
- **4G Modem LED (Green, `gezipai_4g`)**: Slow blink = registered/online on LTE; Off = modem powered down.

---

## 3. Expert Deep-Dive: Pinout Differences & Memory Rules

### 3.1 `gezipai` vs `gezipai_4g` Critical GPIO Differences
> **Important**: Even though both boards use ESP32-S3 + ES8311/ES7210 + ST7789, their **buttons, LCD SPI pins, and UART1** are completely different. Always flash the matching build target!

| Function | `gezipai` (Wi-Fi) | `gezipai_4g` (ESP32-S3-AI-2E) | Notes |
|---|---|---|---|
| **PTT Key** | `GPIO18` | **`GPIO2`** | Active-low |
| **VOL+ / VOL-** | `GPIO1` / `GPIO2` | **`GPIO18`** / **`GPIO8`** | Dual-use menu Up / Down |
| **I2C Audio Bus** | `SCL=47`, `SDA=38` | `SCL=47`, `SDA=38` | ES8311 (`0x18`) + ES7210 (`0x40`) |
| **I2S Audio** | MCLK=40, BCLK=39, DOUT=48, WS=45, DIN=21 | Identical | Full-duplex 8k/16kHz |
| **Speaker PA Enable** | `GPIO46` | `GPIO46` | Auto-muted when headphones plugged in |
| **Headphone Detect** | None | **`GPIO16`** (Active-low) | 100 ms debounce |
| **ST7789 LCD SPI** | SCLK=7, MOSI=6, DC=16, CS=15, RST=5, BL=4 | **SCLK=4, MOSI=5, DC=6, CS=7, RST=15, BL=9** | 40 MHz SPI + internal DMA buffer |
| **ML307R 4G Modem** | None | **UART1 TX=1, RX=42, PWR=17 (High)** | Detach JTAG on GPIO42 via `gpio_reset_pin` |
| **Battery ADC** | `GPIO3` (1:2 divider) | `GPIO3` (1:2 divider) | Calibratable via Web `/battery` |

### 3.2 Memory & Flash Architecture
- **Internal DRAM vs PSRAM**: Every task that touches NVS, LittleFS, or SPI Flash runs with an **internal DRAM stack**. Large buffers (audio queues, 4G socket queues, HTTP form buffers) reside in **PSRAM** to prevent Flash-cache contention and keep internal heap healthy.
- **Partitions**: ESP32-S3 (16 MB) uses `part-s3.csv` (dual 5 MB OTA slots + LittleFS + `srmodels`); ESP32-S31 uses `part-s31.csv` (7 MB app slot).

---
[← Manual Index](README.md) | [Next: Flashing & OTA →](02-flashing-and-ota.md)
