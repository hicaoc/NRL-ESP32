# Chapter 6: APRS iGate, Signaling, Media/Nanny & ESP-NOW

[← Ch. 5: Audio Tuning & Radio Wiring](05-audio-and-rf-wiring.md) | [Manual Index](README.md) | [Ch. 7: Screen Controls & AT Reference →](07-screen-and-at-console.md)

---

## 1. On-Demand Extension Modules

To conserve internal DRAM and CPU, **APRS**, **Signaling (CW/MDC1200/DTMF/CTCSS)**, **Media/Nanny**, and **Serial/GPS** default to OFF. Enable only what you need under **Feature Modules** on the Overview (`/`) page.

---

## 2. APRS Beacons, RF AFSK & 6-Way iGate (`/aprs`)

> **Independent Callsign**: APRS maintains its own callsign setting separate from NRL/DMR/FMO.

### Quick Start
1. Enable **APRS** and **APRS-IS Network**;
2. Set your APRS callsign (passcode is computed automatically);
3. Without a GPS module, enter default coordinates and check **Fixed beacon without GPS**;
4. Save and click **Send Beacon** — your station appears on `aprs.fi` within seconds!

### Expert 6-Way Forwarding Matrix & VOX/RF Transmit

```mermaid
flowchart LR
    RF["Radio RF AFSK<br/>(Mic RX / Speaker TX)"]
    IS["APRS-IS Internet<br/>(TCP:14580 / 4G Supported)"]
    NRL["NRL Audio Network<br/>(AFSK over Voice Uplink)"]

    RF <-->|"RF↔IS (iGate)"| IS
    NRL <-->|"NRL↔IS"| IS
    RF <-->|"RF↔NRL"| NRL
```

- **Per-Target Manual TX**: Independently trigger AFSK transmit to **Speaker/RF** or **NRL Network** (or APRS-IS) for clean link verification.
- **Reliable VOX + RF AFSK**: RF transmission automatically asserts PTT and prepends clean AFSK lead-in flags so VOX-keyed radios open cleanly without truncating packet headers.
- **4G Support**: APRS-IS TCP works over both Wi-Fi and `gezipai_4g` ML307R 4G sockets!

---

## 3. Signaling & Morse Code (`/signaling`)
- Independent **Mic/Radio** vs **NRL Downlink** decode switches for **CW (Morse)**, **MDC1200**, **DTMF**, and **CTCSS**;
- Optional MDC1200 / DTMF tail-tone encoding on local PTT release (to NRL) or after NRL downlink ends (to speaker/radio);
- See [cw_guide.md](../../cw_guide.md) for Morse tips.

---

## 4. ESP-NOW Off-Grid Intercom & Media/Nanny (`/media`)
- **ESP-NOW**: Zero-infrastructure peer-to-peer voice over raw Wi-Fi frames (selectable G.711 8 kHz or Opus 16 kHz, auto-detected on RX). Peers must share the same Wi-Fi channel (shown next to Wi-Fi RSSI on screened boards).
- **Media / Nanny (`AT+TARGET=LOCAL|NET|BOTH`)**: Play SD/USB/SMB music, web radio favorites, or scheduled voice beacons locally, into NRL, or both — **AudioFocus** automatically pauses media whenever live radio/network voice arrives.

---
[← Ch. 5: Audio Tuning & Radio Wiring](05-audio-and-rf-wiring.md) | [Manual Index](README.md) | [Ch. 7: Screen Controls & AT Reference →](07-screen-and-at-console.md)
