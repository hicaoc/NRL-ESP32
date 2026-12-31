# NRL-ESP32 HTTP / Web API Reference (Third-Party Web UI Developer Guide)

> **Language / 语言**：[中文](web-api.md) | **English**  
> Firmware Version: **v0.8.134+**  
> Audience: Third-party developers building custom Web dashboards, club wallboards, mobile companion apps, Home Assistant integrations, or automation scripts for NRL-ESP32 devices.

---

## 1. Quick Integration Rules

### 1.1 Device Base URLs
| Scenario | URL | Example |
|---|---|---|
| LAN IP | `http://<STA_IP>` | `http://192.168.31.210` |
| mDNS Hostname | `http://<callsign>-<ssid>.local` | `http://bh4rpn-67.local` (lowercase) |
| Config SoftAP | `http://192.168.4.1` | Hotspot SSID: `NRL-<CALLSIGN>-<SUFFIX>` |

### 1.2 Embedded HTTP Server Constraints (Important)
The firmware runs `esp_http_server` on port `80`. Follow these guidelines for rock-solid reliability:
1. **Concurrency limit**: `max_open_sockets = 3` (LRU purge enabled). Avoid > 2 simultaneous in-flight requests; serialize polling calls.
2. **Recommended polling cadence**:
   - Dashboard / live caller (`GET /api/status`): **1000 ms**
   - Real-time mic level meter (`GET /vox_level`): **100–150 ms** (only while the Audio page is visible)
   - APRS / GPS stations (`GET /aprs/stations`): **1500–3000 ms**
   - DMR / FMO / OTA status pages: **1500–3000 ms**
3. **CORS support**: Every `application/json` response automatically includes `Access-Control-Allow-Origin: *` and `Cache-Control: no-store`. Standard `GET` and `POST` (`Content-Type: application/x-www-form-urlencoded`) are browser "simple requests" and work cross-origin **without CORS preflight (`OPTIONS`)**.
4. **Form encoding**: Configuration write endpoints accept standard `application/x-www-form-urlencoded` bodies (`"1"` / `"0"` for booleans unless noted otherwise).

---

## 2. System Telemetry & Core Control APIs

### 2.1 `GET /api/status` — Global Snapshot & Live Caller Telemetry
Primary read-only endpoint returning identity, Wi-Fi/4G status, active communication mode, unified live/last-heard caller (`rx`), memory, battery, and enabled feature flags.

**Example Response (`200 OK`, `application/json`)**:
```json
{
  "board": "GEZIPAI-4G",
  "version": "0.8.134",
  "callsign": "BH4RPN",
  "callsign_ssid": 67,
  "active_callsign": "BH4RPN-67",
  "ap_ip": "192.168.4.1",
  "ap_active": false,
  "ap_ssid": "NRL-BH4RPN-1DAC",
  "sta_ip": "192.168.31.210",
  "sta_connected": true,
  "wifi_connected": true,
  "wifi_ssid": "MyWiFi",
  "wifi_enabled": true,
  "wifi_rssi": -55,
  "nrl_linked": true,
  "server_host": "js.nrlptt.com",
  "server_port": 60050,
  "voice_codec": "G.711",
  "ptt_active": false,
  "sql_active": false,
  "fmo_enabled": false,
  "fmo_connected": false,
  "fmo_tx": false,
  "fmo_server": "",
  "uptime_s": 1245,
  "comm_mode": "NRL",
  "dmr_active": false,
  "dmr_connected": false,
  "dmr_state": "IDLE",
  "dmr_host": "dmr.nrlptt.com",
  "dmr_tg": 46001,
  "dmr_slot": 2,
  "dmr_cc": 1,
  "rx": {
    "active": true,
    "source": "NRL",
    "callsign": "BG4XYZ-7",
    "base_callsign": "BG4XYZ",
    "ssid": 7,
    "dmr_id": 4601234,
    "tg_id": 0,
    "slot": 0,
    "private_call": false,
    "codec": "G.711"
  },
  "heap_free": 72611,
  "psram_free": 2555604,
  "battery_mv": 4082,
  "has_battery": true,
  "features": {
    "nrl": true,
    "dmr": false,
    "fmo": false,
    "aprs": false,
    "signaling": false,
    "media": false,
    "serial": false
  },
  "cellular": {
    "supported": true,
    "enabled": true,
    "connected": true,
    "sim_ready": true,
    "registered": true,
    "state": "ONLINE",
    "csq": 21,
    "rssi_dbm": -71,
    "ip": "10.23.138.63",
    "operator": "CHN-CT",
    "model": "ML307R",
    "imei": "867272084340642",
    "iccid": "89860320040254073927",
    "apn": "",
    "prefer_wifi": true,
    "keep_ap_on_4g": true,
    "reconnects": 0
  }
}
```

#### `rx` Live / Last-Heard Caller Schema
| Field | Type | Description |
|---|---|---|
| `active` | boolean | `true` while actively receiving voice; `false` when idle (remaining fields hold last-heard caller) |
| `source` | string | Voice origin: `"NRL"` / `"DMR"` / `"FMO"` / `"ESPNOW"` / `""` |
| `callsign` | string | Display callsign (NRL includes `-SSID`; DMR shows RadioID callsign or `"ID <num>"`) |
| `base_callsign` | string | Base callsign without SSID |
| `ssid` | number | NRL SSID (`0..255`, `0` for non-NRL) |
| `dmr_id` | number | Caller DMR ID (`0` if unavailable) |
| `tg_id` | number | DMR Talkgroup or Private Call target ID (`0` for non-DMR) |
| `slot` | number | DMR Timeslot `1` or `2` (`0` for non-DMR) |
| `private_call` | boolean | `true` for DMR Private Call |
| `codec` | string | Active receive codec: `"G.711"` / `"Opus"` / `"AMBE"` |

> **Note**: The `cellular` object is included only on boards equipped with an onboard 4G modem (e.g., `gezipai_4g`).

---

### 2.2 `GET /ping` — Liveness Probe
Returns `200 OK`, `text/plain` body `"ok"`. Ideal for detecting reboot completion.

### 2.3 `POST /api/comm_mode` — Switch Active Voice Mode (Mutually Exclusive)
| Parameter | Required | Values |
|---|---|---|
| `mode` | Yes | `nrl` \| `dmr` \| `fmo` |

**Response**: `{"ok":true,"comm_mode":"DMR"}`

### 2.4 `POST /api/features` — Toggle Optional Extension Modules
| Parameter | Required | Values |
|---|---|---|
| `feature` | Yes | `aprs` \| `signaling` \| `media` \| `serial` |
| `enabled` | Yes | `1` / `true` or `0` / `false` |

**Response**: `{"ok":true,"feature":"aprs","enabled":true}`

### 2.5 `POST /api/system` — System Power & Reset Actions
| `action` Value | Behavior |
|---|---|
| `reboot` | Soft-reboot after 500 ms |
| `reset_net` | Wipe saved Wi-Fi credentials and reboot into Config AP mode |
| `factory_reset` | Restore all factory defaults and reboot |

**Response**: `{"ok":true,"action":"reboot"}`

### 2.6 `POST /api/at` — Execute Local AT Command
- Parameter: `cmd` (e.g., `AT+4G=?`, `AT+READ=123`)
- Response: `200 OK`, `text/plain` raw AT response (`ERR: invalid AT command` if rejected).
- Security restriction: `AT+FACTORY_RESET` and `AT+4G_AT` are restricted to physical serial UART only.

---

## 3. Wi-Fi & 4G Cellular APIs

### 3.1 `GET /scan` — Scan Nearby 2.4 GHz Wi-Fi Networks
Returns a JSON array:
```json
[{"ssid":"HomeWiFi","rssi":-52,"channel":6,"auth":"WPA2-PSK","open":false}]
```

### 3.2 `POST /save_wifi` — Manage Wi-Fi Credentials, Profiles & Static IP
- **Connect / add network**: `wifi_ssid`, `wifi_password` (may also include first-boot setup fields `server_host`, `server_port`, `callsign`, `callsign_ssid`)
- **Manage up to 5 saved profiles**: `wifi_profile_action` (`delete` / `up` / `down`) + `wifi_profile_index` (`0..4`)
- **Static IP**: `wifi_dhcp` (`"1"`/`"0"`), `wifi_ip`, `wifi_mask`, `wifi_gateway`, `wifi_dns`
- **Wi-Fi master switch**: `wifi_enabled` (`"1"`/`"0"`)
- Pass `ajax=1` to receive JSON `{"ok":true,...}` instead of HTML.

### 3.3 `POST /save_4g` — Configure or Redial ML307R 4G Modem (4G Boards Only)
| Parameter | Description |
|---|---|
| `action=reconnect` | Trigger immediate 4G redial; returns `{"ok":true,"action":"reconnect"}` |
| `cellular_enabled` | `"1"` / `"0"` — enable/disable onboard ML307R modem |
| `cellular_prefer_wifi` | `"1"` = prefer Wi-Fi when both online; `"0"` = prefer 4G |
| `cellular_keep_ap` | `"1"` = keep management SoftAP active when online via 4G only |
| `cellular_apn` | Optional custom APN (empty = carrier auto) |

---

## 4. NRL Voice & Server List APIs

### 4.1 `GET /nrl/servers` & `GET /nrl/servers/refresh` & `POST /nrl/servers`
Read built-in + cloud-synced NRL servers, force cloud refresh, or save custom server entries.

### 4.2 `POST /save_nrl` — Save NRL, Audio, VOX & Polarity Settings (Supports Partial Updates)
Include `ajax=1` for JSON response.

**NRL Parameters**: `server_host`, `server_port` (`1..65535`), `callsign`, `callsign_ssid` (`0..255`), `channel` (`0..7`), `voice_codec` (`0`=G.711, `1`=Opus), `voice_payload_bytes` (`160..500`), `ptt_timeout` (`5..3600`), `tail_suppress_ms` (`0..5000`).

**Audio / VOX / Hardware Parameters**: `mic_volume` (`0..255`), `mic_pcm_gain` (`0.1..5.0`), `line_out_volume` (`0..255`), `aec_enabled`, `aec_reference_source` (`0`=network playback, `1`=second mic), `ai_noise_enabled`, `mic_hpf_enabled`, `speaker_hpf_enabled`, `vox_enabled`, `vox_open_db`, `vox_close_db`, `vox_attack_ms`, `vox_hang_ms`, `sql1_active_level`, `sql2_active_level`, `ptt2_active_level`, `ptt_output_select`, `battery_actual_mv`, `battery_cal_milli`, `audio_reset_defaults=1`.

---

## 5. DMR & RadioID Directory APIs

| Endpoint | Method | Description |
|---|---|---|
| `/dmr/status` | `GET` | Full DMR state, active/last RX (`rx_src_id`, `rx_callsign`, `rx_dst_id`, `rx_slot`), `xombe` codec timings (`enc_last_us`, `dec_last_us`), `config`, `servers[]`, `tgs[]`, and `directory` stats |
| `/dmr/config` | `POST` | Save `callsign`, `host`, `port`, `password`, `dmr_id`, `essid`, `tg_id`, `private_call`, `slot`, `color_code`, `rx_freq_hz`, `tx_freq_hz`, `options`, `open_quant`, `ns_enabled` |
| `/dmr/presets` | `POST` | Manage server presets (`kind=server`, `action=add\|select\|remove`, per-server `password`) and TG presets (`kind=tg`, `action=add\|remove`) |
| `/dmr/ptt` | `POST` | `action=tg4000` (unlink dynamic TG) or `ptt=1\|0` (web PTT) |
| `/dmr/dir/update` | `POST` | Update offline RadioID DB (`scope=cn\|asia`) or `action=clear` |
| `/dmr/dir/lookup?id=4600001` | `GET` | Resolve a DMR ID to callsign (`{"ok":true,"id":...,"callsign":"..."}`) |

---

## 6. FMO-V4, Audio Meter, APRS, Signaling, Media, RF & OTA APIs

| Module | Endpoint | Method | Summary |
|---|---|---|---|
| **FMO-V4** | `/fmo/status` `/fmo/config` `/fmo/qso` `/fmo/favorites` `/fmo/activate` `/fmo/cert/*` | `GET`/`POST` | FMO link state, discovered servers, favorites, QSO control, certificate activation ([fmo-device-activate-api.md](fmo-device-activate-api.md)) & PEM uploads |
| **Audio Meter** | `/vox_level` | `GET` | Live mic level (`meter_db`, `peak_db`, `aes17_db`, `vox_active`) for 10 Hz VU meters |
| **APRS & GPS** | `/aprs/stations` & `/save_aprs` | `GET`/`POST` | Heard station table, GPS fix/satellites, APRS-IS verified status, 6-way iGate matrix, manual beacon/message |
| **Signaling** | `/save_signaling` | `POST` | CW / MDC1200 / DTMF / CTCSS decode & tail-encode routes |
| **Media / Nanny** | `/save_media` & `/media/playlist` | `POST` | Playback target (`LOCAL`/`NET`/`BOTH`), web radio favorites, SMB, timed beacon, playlist control |
| **Serial / GPS** | `/save_serial` | `POST` | UART1 (SCI) & UART2 (GPS NMEA) pinout and baud configuration |
| **RF & Sensors** | `/radio/status` `/save_radio` `/sensors/status` `/sensors/i2c-scan` | `GET`/`POST` | `bh4tdv_rf` only: SR-110U transceiver control, AHT20/compass telemetry, I2C bus scan |
| **OTA & Flash** | `/ota/status` `/ota/config` `/ota/check` `/ota/install` `/update` | `GET`/`POST` | Cloud OTA check/install (`version`) or direct `.bin` upload (`multipart/form-data`) |

---

## 7. Integration Examples

### 7.1 `curl` Quick Commands
```bash
# Query global status + live caller + 4G telemetry
curl -s http://192.168.31.210/api/status | jq '{mode: .comm_mode, rx: .rx, cellular: .cellular}'

# Switch active voice mode to DMR
curl -X POST http://192.168.31.210/api/comm_mode -d "mode=dmr"

# Prioritize 4G over Wi-Fi
curl -X POST http://192.168.31.210/save_4g -d "cellular_enabled=1&cellular_prefer_wifi=0&cellular_keep_ap=1"

# Soft reboot
curl -X POST http://192.168.31.210/api/system -d "action=reboot"
```

### 7.2 Standalone Third-Party "Live Caller Wallboard" (Single HTML File)
Save as `caller-wallboard.html` and open directly in any browser:
```html
<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <title>NRL-ESP32 Live Caller Wallboard</title>
  <style>
    body { font-family: system-ui, sans-serif; background: #0f172a; color: #f8fafc; display: grid; place-items: center; min-height: 100vh; margin: 0; }
    .card { width: 380px; padding: 24px; border-radius: 16px; background: #1e293b; border: 2px solid #334155; transition: .2s; }
    .card.live { border-color: #22c55e; box-shadow: 0 0 24px rgba(34,197,94,.35); }
    .call { font-size: 42px; font-weight: 800; font-family: monospace; margin: 12px 0; }
    .meta { color: #94a3b8; font-size: 14px; }
  </style>
</head>
<body>
  <div class="card" id="card">
    <div id="state">Standby...</div>
    <div class="call" id="call">--</div>
    <div class="meta" id="meta">Connecting to device...</div>
  </div>
  <script>
    const DEVICE = 'http://192.168.31.210'; // Replace with your device IP or .local hostname
    async function poll() {
      try {
        const s = await (await fetch(DEVICE + '/api/status', { cache: 'no-store' })).json();
        const rx = s.rx || {};
        document.getElementById('card').classList.toggle('live', !!rx.active);
        document.getElementById('state').textContent = rx.active ? '● RECEIVING (' + rx.source + ')' : 'Last Heard · Local ' + s.active_callsign;
        document.getElementById('call').textContent = rx.callsign || '--';
        document.getElementById('meta').textContent =
          [rx.source, rx.dmr_id ? 'ID ' + rx.dmr_id : '', rx.tg_id ? 'TG ' + rx.tg_id : '', rx.codec].filter(Boolean).join(' · ') || ('Mode: ' + s.comm_mode);
      } catch (e) {
        document.getElementById('meta').textContent = 'Error: ' + e.message;
      }
    }
    poll();
    setInterval(poll, 1000);
  </script>
</body>
</html>
```
