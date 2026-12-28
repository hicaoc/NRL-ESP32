# Chapter 8: Troubleshooting Tree, Performance & Custom Web UI

[← Ch. 7: Screen Controls & AT Reference](07-screen-and-at-console.md) | [Manual Index](README.md)

---

## 1. 30-Second Troubleshooting Decision Tree

```mermaid
flowchart TD
    S["Issue?"] --> Q1{"Powers on & screen/LED active?"}
    Q1 -- "No" --> F1["Check 5V USB data cable / battery; verify exact board target firmware"]
    Q1 -- "Yes" --> Q2{"Network online? (Wi-Fi IP or 4G -xxdB)"}
    Q2 -- "Wi-Fi fails" --> F2["Ensure 2.4 GHz (no 5 GHz); hold BOOT 5s to reset & run /setup"]
    Q2 -- "4G SIM?/REG/ERR" --> F3["Power-cycle & reseat Nano-SIM; check antenna; run AT+4G=? via serial"]
    Q2 -- "Online" --> Q3{"Can you hear incoming voice?"}
    Q3 -- "No RX audio" --> F4["Verify active mode (NRL/DMR/FMO) & green server link; check 3.5mm jack on gezipai_4g"]
    Q3 -- "RX OK, no TX" --> F5["Check /audio live VU meter; raise mic_volume/PCM gain; verify PTT or SQL polarity"]
    Q3 -- "Echo / stutter" --> F6["Enable AEC + 200Hz HPF; lower speaker vol; wait for RadioID DB sync to finish"]
```

---

## 2. Top 12 Expert FAQs & Root-Cause Fixes

| # | Symptom | Root Cause | Fix |
|---|---|---|---|
| 1 | **Saved new Wi-Fi via AP but still offline** | 5 GHz SSID, typo, or old pre-v0.8.130 backoff timer | Use 2.4 GHz Wi-Fi, upgrade to `v0.8.134`, inspect `WiFi: last_reason` (15=bad password, 201=not found) |
| 2 | **DMR `AUTH_FAIL` on BrandMeister** | BrandMeister requires a personal Hotspot Security password | Set Hotspot Security password in BM SelfCare and save it in `/dmr` server preset |
| 3 | **SPI LCD froze during DMR voice** | Legacy PSRAM LCD DMA buffer contended with Flash writes | Fixed in `v0.8.132+` (11.25 KB internal DMA SRAM + 40 MHz SPI + debounced cache writes) |
| 4 | **DMR shows numeric ID instead of callsign** | Offline RadioID directory not yet downloaded | Open `/dmr` and click **Update CN/Asia RadioID DB** |
| 5 | **2900W offline LOOP button silent** | Legacy build waited for network before starting audio | Fixed in `v0.8.120+` — works completely offline immediately after power-on |
| 6 | **`gezipai_4g` shows `4G ERR` or no 4G UI** | Wrong firmware flashed (`gezipai` instead of `gezipai_4g`) | Flash the `gezipai_4g` build and verify `AT+4G=?` reports `MODEL=ML307R` |
| 7 | **Speaker still plays with 3.5mm headphones** | Plug not fully seated on `GPIO16` detect switch | Seat plug firmly; confirm `IO: earphone inserted -> speaker PA muted` in serial log |
| 8 | **External radio stuck in TX or never keys** | Inverted SQL/PTT polarity | Toggle `SQL1`/`SQL2`/`PTT2` active level live in Web `/audio` |
| 9 | **Low internal heap with many features on** | TLS/MQTT/DMR/ESP-SR share internal DRAM | Keep unused optional modules disabled on Overview (`/`) |
| 10 | **Web portal occasionally refuses connection** | Embedded HTTP server allows 3 concurrent sockets | Close extra tabs; keep third-party polling serialized |
| 11 | **Opening serial port resets ESP32-S3** | Terminal software toggles USB-Serial/JTAG `DTR`/`RTS` | Open serial port with `DTR=False, RTS=False` |
| 12 | **Third-party web dashboard hits CORS error** | Pre-v0.8.134 firmware lacked CORS header | Upgrade to `v0.8.134+` — all JSON endpoints return `Access-Control-Allow-Origin: *` |

---

## 3. Building Your Own Web UI & Deep Developer Links

- **Complete HTTP/JSON API Specification & Live Caller Wallboard Sample**: [docs/web-api.en.md](../../web-api.en.md)
- **System Architecture**: [docs/architecture.md](../../architecture.md)
- **FMO Device Activation API**: [docs/fmo-device-activate-api.md](../../fmo-device-activate-api.md)
- **BH4TDV-RF Companion Notes**: [docs/bh4tdv-rf.md](../../bh4tdv-rf.md)
- **Unit Testing Guide**: [docs/testing.md](../../testing.md)

---
[← Ch. 7: Screen Controls & AT Reference](07-screen-and-at-console.md) | [Manual Index](README.md)
