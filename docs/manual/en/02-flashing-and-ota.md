# Chapter 2: Firmware Flashing, Web Flasher & Cloud OTA

[← Ch. 1: Hardware Selection](01-hardware-selection.md) | [Manual Index](README.md) | [Ch. 3: Wi-Fi & 4G Setup →](03-quick-setup-network.md)

---

## 1. Beginner Method: 1-Click Browser USB Flasher (Zero Software Install)

Supported on all 6 ESP32-S3 boards (`gezipai`, `gezipai_4g`, `bi4umd`, `bh4tdv`, `bh4tdv_2900w`, `bh4tdv_rf`):

1. Connect the board to your PC using a **data-capable** USB-C cable.
2. Open **Chrome** or **Edge** and navigate to `https://ota.nrlptt.com`.
3. Select the **exact board model** matching your hardware (e.g., choose `gezipai_4g` for the 4G board, never `gezipai`).
4. Click **Flash**, pick the newly enumerated COM port (native ESP32-S3 USB-Serial/JTAG requires no driver on Windows 10/11 / macOS / Linux).
5. Wait ~30–60 seconds; the device reboots automatically into the new firmware.

> **Tip**: If no COM port appears, hold **`BOOT` (GPIO0)** while plugging in USB (or pressing RST), then release `BOOT` to enter ROM bootloader mode.

---

## 2. Everyday Updates: Cloud OTA & Local `.bin` Upload

Once connected to Wi-Fi, open the device Web UI → **Firmware Update (`/update`)**:
- **Cloud OTA**: Click **Check Update** → **Install**. The image is verified into the inactive OTA partition with automatic rollback on boot failure.
- **Local `.bin` Upload**: Upload any compiled `nrl-esp32.bin` directly in the browser (~25 s).

---

## 3. Expert Reference: CLI Flashing, Native Builds & Recovery

### 3.1 `esptool` Flashing Commands
- **App-only update (preserves Wi-Fi, callsigns, DMR passwords & RadioID DB)**:
  ```powershell
  python -m esptool --chip esp32s3 -p COM14 -b 921600 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x20000 build\gezipai_4g\nrl-esp32.bin
  ```
- **Full factory flash (bootloader + partition table + OTA data + app + `srmodels`)**:
  ```powershell
  python -m esptool --chip esp32s3 -p COM14 -b 460800 --before default-reset --after hard-reset write-flash "@build/gezipai_4g/flash_args"
  ```

### 3.2 Native ESP-IDF 6.2/6.3 Build Workflow
```powershell
& C:\esp\esp-idf\export.ps1
python scripts/build.py gezipai_4g   # Single board
python scripts/build.py all          # All 9 boards
```

### 3.3 Reset & Recovery Modes Comparison
| Method | Trigger | What Gets Cleared | Best For |
|---|---|---|---|
| **Wi-Fi Reset** | Hold **`BOOT` for 5 seconds** after boot, or Web `reset_net` | Saved Wi-Fi profiles only | Moving to a new router |
| **Factory Reset** | Web Overview **Factory Reset**, or local serial `AT+FACTORY_RESET=1` | All NVS, audio, mode, DMR/FMO/4G settings | Starting completely fresh |
| **Full Erase** | `esptool erase-flash` + full flash | Entire Flash including LittleFS | Partition table changes |

> **Security Note**: `AT+FACTORY_RESET=1` is deliberately blocked on remote NRL UDP AT packets and only accepted via physical serial or local Web UI.

---
[← Ch. 1: Hardware Selection](01-hardware-selection.md) | [Manual Index](README.md) | [Ch. 3: Wi-Fi & 4G Setup →](03-quick-setup-network.md)
