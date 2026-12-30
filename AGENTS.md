---
description: Core engineering guardrails and hardware/portal/release invariants for the NRL-ESP32 firmware repository.
---

# NRL-ESP32 Engineering Rules

## 1. ESP32-S3 / ESP32-S31 Memory, Flash & DMA Safety
- **Internal DRAM stacks for Flash/NVS callers**: Never call NVS, LittleFS, or SPI Flash APIs from any FreeRTOS task running on a PSRAM stack. Keep tasks that touch NVS/LittleFS/UART drivers on internal DRAM stacks, or debounce Flash writes onto a DRAM-stack worker.
- **SPI LCD DMA buffers**: Keep ST7789/SPI LCD draw buffers in internal DMA SRAM (e.g., 24-line strip at 40 MHz SPI), never PSRAM DMA direct, to prevent display freezes during concurrent voice + Flash activity.
- **UART GPIO matrix hygiene**: Before calling `uart_set_pin()`, call `gpio_reset_pin()` on RX/TX pins that have default JTAG or UART0 boot functions (`GPIO42`, `GPIO43`, `GPIO44`), and set `GPIO_PULLUP_ONLY` on RX so disconnected lines do not inject framing garbage.
- **No silent compile-out mismatches**: Never leave a driver compiled out (`NRL_HAS_* 0`) while Web/AT configuration still allows enabling it and reports `200 OK` / `true`.

## 2. Board Pinouts & Hardware Facts
- Always verify ESP32 GPIO numbers against the board schematic and `src/app/driver/board_pins_*.h` — never confuse module pad numbers with ESP32 GPIO numbers.
- **`gezipai_4g` (ESP32-S3-AI-2E + ML307R-DL-MBRH0S01)**:
  - I2C: `SCL=47, SDA=38`; Buttons: `PTT=2, VOL+=18, VOL-=8, BOOT=0`; Headphone detect: `GPIO16` (active-low, mutes speaker PA `GPIO46`).
  - ML307R runs on `UART1` (`TX=1, RX=42, PWR=17` held high continuously) at `921600 bps`. Factory firmware `MBRH0S01` does **not** support serial PPPoS (`ATD*99#` returns `ERROR`); use the native OneMO AT-Socket engine (`AT+MIPCALL`/`AT+MIPOPEN`/`AT+MIPSEND`/`+MIPURC`).
- **`bh4tdv_2900w`**:
  - Offline `LOOP` self-test (`GPIO1`) must work without Wi-Fi/network.
  - SCI `UART1` defaults to `RX=44, TX=43`, disabled by default until opted-in via Web `/serial` or AT, with user-configurable allowed free GPIOs.

## 3. Web Portal & AT Security Invariants
- After editing any file under `src/lib/wifi_config_portal*.html` or `src/lib/wifi_portal_parts/`, always run:
  1. `node --check src/lib/wifi_portal_parts/wifi_config_portal.js`
  2. `python scripts/generate_wifi_portal_html.py`
- Keep all Web UI copy bilingual (**EN + ZH** `translations` entries) and preserve `Access-Control-Allow-Origin: *` on `application/json` responses for third-party Web dashboards.
- Embedded `esp_http_server` is capped at `max_open_sockets = 3`; avoid parallel polling bursts.
- Restrict destructive or raw-modem AT commands (`AT+FACTORY_RESET`, `AT+4G_AT`) to `NRL_AT_SOURCE_SERIAL` only — never allow them over remote NRL UDP AT.

## 4. Git, Documentation & Windows Shell Hygiene
- **Never commit secrets, tokens, or untracked factory docs/binaries/archives**: Never hardcode or commit `OTA_UPLOAD_TOKEN` or other credentials in code/skills/docs, and never commit untracked files under `docs/` (PDFs, RARs, ZIPs, vendor SDK dumps). Stage explicit paths and review `git diff --cached --stat` before committing.
- User-facing manuals and API docs (`docs/manual/`, `docs/web-api*.md`, `README*.md`) must be **bilingual (Chinese + English)**. Keep offline HTML manuals lean by inlining SVGs and referencing large photos relatively (`scripts/render_manual_html.py`).
- **Windows PowerShell 5.1**:
  - Always pass `-UseBasicParsing` to `Invoke-WebRequest` (without it, PS 5.1 can hang indefinitely on IE DOM parsing and leave orphaned `powershell.exe` processes locking the repo directory).
  - Never use `&&` / `||` in PS 5.1; use `;` with `$LASTEXITCODE` checks.
  - Open ESP32-S3 USB-Serial/JTAG COM ports with `dtr=False, rts=False` when monitoring/sending AT commands so the board is not reset.
