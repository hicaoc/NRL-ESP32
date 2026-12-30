---
name: nrl-esp32-release
description: >-
  Build, flash, live-verify (COM/HTTP), and publish OTA releases for NRL-ESP32
  boards on Windows PowerShell with native ESP-IDF 6.2/6.3. Use when compiling
  one or all 9 boards, flashing a connected COM port, verifying device status
  via serial/HTTP, bumping firmware versions, or publishing to ota.nrlptt.com.
---

# NRL-ESP32 Build, Flash, Verify & OTA Release Runbook

## 1. Environment Activation & Build (Windows PowerShell 5.1)

```powershell
& C:\esp\esp-idf\export.ps1
python scripts/build.py <board>   # gezipai, gezipai_4g, bi4umd, bh4tdv_rf, bh4tdv, bh4tdv_2900w, s31_korvo, s31_function_coreboard, esp_mosaico
python scripts/build.py all       # all 9 boards
```

If `sdkconfig.<board>.defaults` changed, delete `build\<board>\sdkconfig` before rebuilding so defaults re-apply cleanly.

## 2. Fast App-Only Flash (Preserves NVS / Wi-Fi / RadioID DB)

For ESP32-S3 boards (app offset `0x20000`):

```powershell
& C:\esp\esp-idf\export.ps1
python -m esptool --chip esp32s3 -p COM<N> -b 921600 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x20000 build\<board>\nrl-esp32.bin
```

For fresh boards needing bootloader/partition/srmodels, use `write-flash "@build/<board>/flash_args"`.

## 3. Non-Resetting Live Verification

### Serial AT / Log Check (No DTR/RTS Reset)
```python
import serial, time
s = serial.Serial()
s.port = 'COM14'; s.baudrate = 115200; s.timeout = 0.2
s.dtr = False; s.rts = False; s.open()
s.write(b'AT+4G=?\r\n')
time.sleep(0.6)
print(s.read(4096).decode('utf-8', errors='replace'))
s.close()
```

### HTTP API & HTML Check (Always `-UseBasicParsing`)
```powershell
$res = Invoke-WebRequest -UseBasicParsing -Uri "http://<device-ip>/api/status" -TimeoutSec 6
$res.Headers["Access-Control-Allow-Origin"]
$res.Content | ConvertFrom-Json
```

## 4. Release & OTA Publishing Checklist

1. If portal HTML/CSS/JS changed:
   - `node --check src/lib/wifi_portal_parts/wifi_config_portal.js`
   - `python scripts/generate_wifi_portal_html.py`
2. If manual docs changed:
   - Update both CN & EN docs and run `python scripts/render_manual_html.py`.
3. Bump `NRL_FIRMWARE_VERSION` in `src/lib/nrl_version.h`.
4. Build target board(s) (`python scripts/build.py <board>` or `all`).
5. Stage **only** intentional source/doc files (never untracked `docs/` PDFs/RARs), inspect `git diff --cached --stat`, commit, and `git push`.
6. Publish OTA package(s) (never commit or hardcode `OTA_UPLOAD_TOKEN`; pass it via environment variable at runtime):
```powershell
$env:OTA_SERVER_URL="https://ota.nrlptt.com"
$env:OTA_UPLOAD_TOKEN="<your-ota-token>"
$env:OTA_RELEASE_NOTES="vX.Y.Z: concise summary"
python scripts/publish_ota.py            # all 9 boards (or pass specific board names)
```
