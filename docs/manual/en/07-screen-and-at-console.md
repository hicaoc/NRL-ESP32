# Chapter 7: Screen Controls & Serial / Remote AT Console

[← Ch. 6: APRS, Signaling, Media & ESP-NOW](06-aprs-signaling-media.md) | [Manual Index](README.md) | [Ch. 8: Troubleshooting & Custom Web UI →](08-troubleshooting-api.md)

---

## 1. Screened Board UI & 4-Key Navigation (`gezipai` / `gezipai_4g`)

### Screen Zones
- **Top Status Bar**: Left = Wi-Fi RSSI & channel (`-55dB 9` or `AP 9`) | Center-Left (`gezipai_4g`) = **Always-visible 4G Status & RSSI** (`4G -71dB`, `4G REG`, `4G DIAL`, `4G SIM?`, `4G ERR`, `4G OFF`) | Right = Volume `%` & Battery `%`.
- **Center Area**: Active mode & state (`NRL` / `DMR` / `FMO` / `TX` / `RX`), large callsign (switches to incoming caller + DMR ID / TG on RX), and synced wall clock (SNTP or 4G LTE `+CCLK`).
- **Bottom Bar**: Active IP (`4G 10.x.x.x` when routing over 4G), GPS icon, and dual-core CPU load (`core0/core1`).

### Hardware Keys
| Key | Home Screen | Inside Menu |
|---|---|---|
| **`BOOT` (`IO0`)** | Short press opens menu · Hold 5s after boot resets Wi-Fi | Back / Exit menu |
| **`VOL+` (`4G: IO18` / `Wi-Fi: IO1`)** | Volume up | Move selection up |
| **`VOL-` (`4G: IO8` / `Wi-Fi: IO2`)** | Volume down | Move selection down |
| **`PTT` (`4G: IO2` / `Wi-Fi: IO18`)** | Hold to transmit (follows active mode) | Confirm / Select DMR TG |

---

## 2. Expert Console: AT Command Cheatsheet (`115200 8N1, CR+LF`)

Query any parameter with `=?` (e.g., `AT+4G=?`). Commands also work via Web `POST /api/at`.

| Category | Command | Example / Purpose | Remote NRL AT? |
|---|---|---|---|
| **System** | `AT` / `AT+READ=123` | List commands / dump full config summary | ✅ |
| **System** | `AT+REBOOT=1` | Soft reboot | ✅ |
| **System** | `AT+FACTORY_RESET=1` | Wipe all settings & restore defaults | ❌ **Local Serial Only** |
| **Wi-Fi** | `AT+WIFI_SSID` / `AT+WIFI_PASS` / `AT+WIFI_EN` | Set credentials or toggle Wi-Fi STA | ✅ |
| **4G LTE** | `AT+4G=?` / `AT+4G=RECONNECT` | Show 4G state/IP/RSSI/OP/IMEI/ICCID or redial | ✅ |
| **4G LTE** | `AT+4G_EN` / `AT+4G_PREFER_WIFI` / `AT+4G_KEEP_AP` / `AT+4G_APN` | Control 4G power, routing priority, AP keep-alive, APN | ✅ |
| **4G LTE** | `AT+4G_AT=<cmd>` | Send raw diagnostic AT directly to ML307R modem | ❌ **Local Serial Only** |
| **Modes** | `AT+PTT_MODE=NRL\|DMR\|FMO\|ESPNOW` | Switch active communication mode & PTT target | ✅ |
| **NRL** | `AT+CALLSIGN` / `AT+SSID` / `AT+SERVER` / `AT+PORT` | Configure NRL identity and server | ✅ |
| **DMR** | `AT+DMR_SERVER` / `AT+DMR_PASS` / `AT+DMR_CALL` / `AT+DMR_ID` / `AT+DMR_ESSID` / `AT+DMR_TG` / `AT+DMR_SLOT` / `AT+DMR_CC` | Full DMR configuration (prefix `P` on `DMR_TG` for private call) | ✅ |
| **Media** | `AT+TARGET=LOCAL\|NET\|BOTH` / `AT+BEACON=<path>,<min>` | Control media output target & timed voice beacons | ✅ |
| **RF** | `AT+RADIO=?` / `AT+RADIO_RXF` / `AT+RADIO_TXF` / `AT+DMO...` | `bh4tdv_rf` only: SR-110U transceiver control | ✅ |

---
[← Ch. 6: APRS, Signaling, Media & ESP-NOW](06-aprs-signaling-media.md) | [Manual Index](README.md) | [Ch. 8: Troubleshooting & Custom Web UI →](08-troubleshooting-api.md)
