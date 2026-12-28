# NRL-ESP32 Complete Illustrated User & Expert Manual

> **Language / 语言**：[中文](../README.md) | **English**  
> **Offline Single-File HTML Manual**: [NRL-ESP32-Manual.en.html](../NRL-ESP32-Manual.en.html) ([中文 HTML](../NRL-ESP32-Manual.html))  
> **Dual-Track Design**:  
> - **Beginner Track**: Go from unboxing to your first on-air QSO in 5 minutes — web flash, 3-step phone setup, callsign, PTT.  
> - **Expert Track**: Gain staging (ES8311/ES7210), VOX/AEC tuning, ML307R 4G AT-Socket internals, DMR `xombe` AMBE + RadioID, APRS 6-way iGate loop prevention, serial AT console, and third-party Web API development.

---

## Manual Chapter Directory

| Chapter | Link | Beginner Topics | Expert Topics | Visuals |
|---|---|---|---|---|
| **Ch. 1** | [01-hardware-selection.md](01-hardware-selection.md) | 9-board comparison, LEDs & buttons | ESP32-S3 vs S31 architecture, GPIO differences, headphone detect | Board photos + [Gezipai 4G Diagram](../assets/gezipai-4g-screen-layout.en.svg) |
| **Ch. 2** | [02-flashing-and-ota.md](02-flashing-and-ota.md) | 1-click browser Web Flash (`ota.nrlptt.com`) & OTA | `esptool` flashing, native ESP-IDF builds, 3 reset/recovery modes | Flash & reset matrix |
| **Ch. 3** | [03-quick-setup-network.md](03-quick-setup-network.md) | 3-step phone setup, 5-profile Wi-Fi, plug-and-play 4G SIM | Captive DNS, static IP, ML307R AT-Socket routing & keep-AP | [3-Step Setup](../assets/setup-3steps.en.svg) + state diagram |
| **Ch. 4** | [04-comm-modes.md](04-comm-modes.md) | Exclusive **NRL / DMR / FMO** switching, live caller card | NRL UDP, DMR Homebrew + `xombe` + RadioID DB, FMO certs | 3-mode comparison table |
| **Ch. 5** | [05-audio-and-rf-wiring.md](05-audio-and-rf-wiring.md) | Live VU tuning, VOX quick setup, 2900W offline loopback | ES8311/ES7210 gain staging, AEC/NSNET2, 3188/2900W polarity | [Audio DSP](../assets/audio-dsp-pipeline.en.svg) + [Radio Wiring](../assets/radio-wiring-guide.en.svg) |
| **Ch. 6** | [06-aprs-signaling-media.md](06-aprs-signaling-media.md) | APRS beacons, CW/MDC/DTMF/CTCSS, media/nanny, ESP-NOW | 6-way APRS iGate loop prevention, RF AFSK+VOX, AudioFocus | 6-way APRS topology |
| **Ch. 7** | [07-screen-and-at-console.md](07-screen-and-at-console.md) | Screen layout, 4-button menu & fast DMR TG switching | Full serial & remote AT command reference, security isolation | Keymap & AT tables |
| **Ch. 8** | [08-troubleshooting-api.md](08-troubleshooting-api.md) | 30-second troubleshooting tree & top 12 FAQs | Heap/DMA architecture, anti-reset serial tips, [Web API](../../web-api.en.md) | Troubleshooting tree |

---

## System Architecture at a Glance

```mermaid
flowchart LR
    subgraph Input["Audio & Keying Inputs"]
        MIC["Mic / Radio RX<br/>ES7210 / ES8311 ADC"]
        PTT["PTT (IO2) / SQL / VOX / Web PTT"]
    end

    subgraph DSP["Real-Time Audio DSP (Core 1)"]
        HPF["200Hz HPF"] --> AEC["esp-sr AEC + NSNET2"] --> GAIN["PCM Gain / VOX Gate"]
    end

    subgraph Modes["Primary Voice Modes (Mutually Exclusive)"]
        NRL["NRL Mode<br/>G.711 / Opus UDP:60050"]
        DMR["DMR Mode<br/>xombe AMBE + Homebrew UDP"]
        FMO["FMO-V4 Mode<br/>MQTT/TLS + Opus"]
    end

    subgraph Ext["Optional Extension Modules (Off by Default)"]
        APRS["APRS / AFSK / iGate"]
        SIG["CW / MDC1200 / DTMF / CTCSS"]
        NOW["ESP-NOW Off-Grid Intercom"]
    end

    subgraph Net["Multi-Path Transport"]
        WIFI["Wi-Fi STA / Eth (lwIP)"]
        CELL["ML307R 4G (921600bps AT-Socket)"]
    end

    MIC --> DSP
    PTT --> Modes
    DSP --> Modes
    DSP --> Ext
    Modes --> Net
    APRS --> Net
    Modes --> SPK["ES8311 DAC → Speaker PA / Headphones (GPIO16 Auto-Switch)"]
```
