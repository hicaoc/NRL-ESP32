# NRL-ESP32 HTTP / Web API 参考文档（第三方 Web 界面开发指南）

> **Language / 语言**：**中文** | [English](web-api.en.md)  
> 适用固件版本：**v0.8.134+**  
> 目标读者：希望基于 NRL-ESP32 设备开发自定义 Web 控制台、大屏监控面板、移动端伴侣应用或自动化脚本的第三方开发者。

---

## 1. 快速接入规范

### 1.1 设备访问地址
| 场景 | 地址 | 说明 |
|---|---|---|
| 局域网 IP | `http://<STA_IP>` | 例如 `http://192.168.31.210` |
| mDNS 域名 | `http://<呼号>-<SSID>.local` | 例如 `http://bh4rpn-67.local`（小写） |
| 配网热点 AP | `http://192.168.4.1` | 热点名称通常为 `NRL-<呼号>-<后缀>` |

### 1.2 嵌入式 HTTP 服务器约束（重要）
ESP32 侧使用 `esp_http_server`（端口 `80`），第三方界面开发需遵循以下最佳实践：
1. **并发连接上限**：`max_open_sockets = 3`（启用了 LRU 自动回收）。请避免同时发起 > 2 个并发长请求，推荐使用串行轮询或合并请求。
2. **推荐轮询周期**：
   - 概览 / 实时来话呼号（`GET /api/status`）：**1000 ms**（通话中可准确捕获来话呼号与 PTT/SQL 状态）。
   - 麦克风电平表（`GET /vox_level`）：**100 ~ 150 ms**（仅在打开音频页时开启）。
   - APRS / GPS 站点（`GET /aprs/stations`）：**1500 ~ 3000 ms**。
   - DMR / FMO / OTA 详情页：**1500 ~ 3000 ms**。
3. **CORS 跨域支持**：所有 `application/json` 响应均自动携带 `Access-Control-Allow-Origin: *` 和 `Cache-Control: no-store`。使用 `GET` 以及 `POST`（`Content-Type: application/x-www-form-urlencoded`）属于浏览器“简单请求”，**无需 OPTIONS 预检**即可直接跨域调用。
4. **表单提交格式**：绝大多数配置写入接口采用标准 `application/x-www-form-urlencoded`（而非 JSON body），复选框参数通常以 `"1"` / `"0"` 表示（部分旧表单使用字段是否存在判断，下文已逐一标明）。

---

## 2. 系统状态与核心控制 API

### 2.1 `GET /api/status` — 设备全局快照与实时来话呼号
最核心的只读聚合接口，单次请求返回设备身份、联网状态、4G 蜂窝状态、当前通联模式、实时来话呼号、内存与电量。

**响应示例（HTTP 200 `application/json`）**：
```json
{
  "board": "GEZIPAI-4G",
  "version": "0.8.133",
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

#### `rx` 实时来话对象字段说明
| 字段 | 类型 | 说明 |
|---|---|---|
| `active` | boolean | `true` = 当前正在接收来话；`false` = 当前守听空闲（其余字段保留最近一次来话者信息） |
| `source` | string | 语音来源：`"NRL"` / `"DMR"` / `"FMO"` / `"ESPNOW"` / `""` |
| `callsign` | string | 完整显示呼号（NRL 带 `-SSID`；DMR 为 RadioID 解析出的呼号或 `"ID <数字>"`） |
| `base_callsign` | string | 基础呼号（不含 SSID） |
| `ssid` | number | NRL 呼号 SSID（0-255，非 NRL 为 0） |
| `dmr_id` | number | 来话者 DMR ID（DMR 源或 NRL 头中携带时非 0） |
| `tg_id` | number | DMR 通话组或个呼目标 ID（非 DMR 为 0） |
| `slot` | number | DMR 时隙 `1` 或 `2`（非 DMR 为 0） |
| `private_call` | boolean | DMR 是否为个呼 |
| `codec` | string | 接收声码器：`"G.711"` / `"Opus"` / `"AMBE"` 等 |

> **说明**：`cellular` 对象仅在带 4G 模组的板卡（如 `gezipai_4g`）上出现。

---

### 2.2 `GET /ping` — 存活探针
返回 `200 OK`，`text/plain` 内容 `"ok"`，用于重启后重连检测。

### 2.3 `POST /api/comm_mode` — 切换主通联模式（三选一互斥）
| 参数 | 必填 | 取值 |
|---|---|---|
| `mode` | 是 | `nrl` \| `dmr` \| `fmo` |

**响应**：`{"ok":true,"comm_mode":"DMR"}`

### 2.4 `POST /api/features` — 开关扩展功能模块
| 参数 | 必填 | 取值 |
|---|---|---|
| `feature` | 是 | `aprs` \| `signaling` \| `media` \| `serial` |
| `enabled` | 是 | `1` / `true` 或 `0` / `false` |

**响应**：`{"ok":true,"feature":"aprs","enabled":true}`

### 2.5 `POST /api/system` — 系统控制
| 参数 `action` | 行为 |
|---|---|
| `reboot` | 500 ms 后软重启设备 |
| `reset_net` | 清除已保存 Wi-Fi 配置并重启回到配网 AP 模式 |
| `factory_reset` | 恢复全部出厂默认配置并重启 |

**响应**：`{"ok":true,"action":"reboot"}`

### 2.6 `POST /api/at` — 执行本地 AT 指令
向设备内置 AT 引擎发送一条指令（适合高级调试与自动化）。
- 请求参数：`cmd`（如 `AT+4G=?`、`AT+READ=123`）
- 响应：`200 OK`（`text/plain` 返回 AT 应答原文；非法命令返回 `ERR: invalid AT command`）

> **安全注意**：`AT+FACTORY_RESET` 和 `AT+4G_AT` 等高危底层指令受限于仅本地串口可用。

---

## 3. 网络与 4G 蜂窝 API

### 3.1 `GET /scan` — 扫描周边 Wi-Fi 热点
**响应**：JSON 数组
```json
[
  {"ssid":"HomeWiFi","rssi":-52,"channel":6,"auth":"WPA2-PSK","open":false}
]
```

### 3.2 `POST /save_wifi` — 保存 Wi-Fi / 静态 IP / 配网向导参数
支持两种调用模式：
- **添加/连接热点**：`wifi_ssid`、`wifi_password`（可选同时携带首次配网的 `server_host`、`server_port`、`callsign`、`callsign_ssid`）
- **管理已保存热点（最多 5 个）**：`wifi_profile_action`（`delete` / `up` / `down`）+ `wifi_profile_index`（`0..4`）
- **静态 IP 配置**：`wifi_dhcp`（`"1"`/`"0"`）、`wifi_ip`、`wifi_mask`、`wifi_gateway`、`wifi_dns`
- **Wi-Fi 总开关**：`wifi_enabled`（`"1"`/`"0"`）
- 加参数 `ajax=1` 返回 JSON `{"ok":true,...}`，否则返回 HTML 页面。

### 3.3 `POST /save_4g` — 4G 蜂窝配置与重拨（仅 4G 板卡）
| 参数 | 说明 |
|---|---|
| `action=reconnect` | 立即触发 4G 模组重新拨号激活，返回 `{"ok":true,"action":"reconnect"}` |
| `cellular_enabled` | `"1"` / `"0"`，启用/关闭板载 ML307R 模组 |
| `cellular_prefer_wifi` | `"1"` = Wi-Fi 与 4G 同时在线时优先走 Wi-Fi；`"0"` = 优先走 4G |
| `cellular_keep_ap` | `"1"` = 纯 4G 在线无 Wi-Fi 时保持管理热点开启 |
| `cellular_apn` | 自定义 APN（留空 = 运营商自动识别） |

---

## 4. NRL 通联与服务器列表 API

### 4.1 `GET /nrl/servers` — 获取可用 NRL 服务器列表
返回内置与云端同步的 NRL 互联服务器 JSON 数组（名称、域名/IP、端口等）。

### 4.2 `GET /nrl/servers/refresh` — 强制从云端刷新服务器列表

### 4.3 `POST /nrl/servers` — 保存自定义服务器列表（JSON body）

### 4.4 `POST /save_nrl` — 保存 NRL 与音频参数（支持单字段局部提交）
携带 `ajax=1` 时返回 JSON `{"ok":true,"saved":...}`。

**NRL 常用字段**：
| 字段 | 取值范围 / 说明 |
|---|---|
| `server_host` | 域名或 IPv4（如 `m.nrlptt.com`） |
| `server_port` | `1..65535`（默认 `60050`） |
| `callsign` | 合法业余呼号（4-6 位字母数字且含至少 1 位数字） |
| `callsign_ssid` | `0..255` |
| `channel` | `0..7` |
| `voice_codec` | `0` = G.711 A-law，`1` = Opus |
| `voice_payload_bytes` | `160..500`（G.711 打包长度） |
| `ptt_timeout` | `5..3600` 秒 |
| `tail_suppress_ms` | `0..5000` 毫秒（尾音抑制） |

**音频 / VOX / 硬件极性字段（同走 `/save_nrl`）**：
| 字段 | 说明 |
|---|---|
| `mic_volume` | `0..255`（ES8311 REG17 / Codec 麦克风音量） |
| `mic_pcm_gain` | `0.1..5.0`（软件 PCM 增益倍率） |
| `line_out_volume` | `0..255`（扬声器/线路输出音量） |
| `aec_enabled` / `aec_reference_source` | 回声消除开关（`0`=网络下行参考，`1`=双麦参考） |
| `ai_noise_enabled` / `mic_hpf_enabled` / `speaker_hpf_enabled` | AI 降噪（NSNET2）/ 麦克风输入 200 Hz 软件高通 / 扬声器输出 PCM 200 Hz 软件高通（默认关闭） |
| `vox_enabled` / `vox_open_db` / `vox_close_db` / `vox_attack_ms` / `vox_hang_ms` | 声控发射参数 |
| `sql1_active_level` / `sql2_active_level` / `ptt2_active_level` / `ptt_output_select` | 外接电台 SQL/PTT 极性与输出选择 |
| `battery_actual_mv` / `battery_cal_milli` | 电池电压实测校准（仅带电池检测板卡） |
| `audio_reset_defaults=1` | 一键恢复音频出厂默认值 |

---

## 5. DMR 通联与 RadioID 呼号库 API

### 5.1 `GET /dmr/status` — DMR 完整状态、预设列表与编解码耗时
返回包含 `active`、`connected`、`receiving`、`transmitting`、`state`、`repeater_id`、`rx_src_id`、`rx_callsign`、`rx_dst_id`、`rx_slot`、`rx_private`、`rx_frames`、`tx_frames`、`rx_lost`、`enc_last_us`、`dec_last_us`、`config`、`servers[]`、`tgs[]`、`directory` 的完整 JSON。

### 5.2 `POST /dmr/config` — 保存 DMR 参数
字段：`callsign`、`host`、`port`、`password`、`dmr_id`、`essid`（`0..99`）、`tg_id`、`private_call`（`0`/`1`）、`slot`（`1`/`2`）、`color_code`（`1..15`）、`rx_freq_hz`、`tx_freq_hz`、`options`、`open_quant`（`0`/`1`）、`ns_enabled`（`0`/`1`）。

### 5.3 `POST /dmr/presets` — 管理服务器与通话组预设
- 服务器预设：`kind=server`，`action=add`（`name`, `host`, `port`, `password`）或 `action=select|remove`（`index`）
- 通话组预设：`kind=tg`，`action=add`（`tg_id`, `private_call`, `name`）或 `action=remove`（`index`）

### 5.4 `POST /dmr/ptt` — 网页 PTT / TG4000 断组
- `action=tg4000`：发送 TG4000 断开当前动态组
- `ptt=1` / `ptt=0`：按下/松开软 PTT

### 5.5 `POST /dmr/dir/update` & `GET /dmr/dir/lookup?id=<dmr_id>` — RadioID 呼号库
- 更新库：`scope=cn`（仅中国 460xxxx）或 `scope=asia`（亚洲区），`action=clear` 清空本地库
- 查询呼号：`GET /dmr/dir/lookup?id=4600001` → `{"ok":true,"id":4600001,"callsign":"..."}`

---

## 6. FMO-V4 API

| 接口 | 方法 | 说明 |
|---|---|---|
| `/fmo/status` | `GET` | 返回 FMO 联机状态、证书状态、发现的服务器列表、成员列表、当前来话者、QSO 状态、广播状态 |
| `/fmo/config` | `POST` | 选择服务器（`server_index`）、自有服务器直连（`own_host`/`own_port`）、服务器广播与信标配置 |
| `/fmo/qso` | `POST` | 呼叫/应答/挂断 FMO 点对点 QSO |
| `/fmo/favorites` | `GET`/`POST` | 读写收藏的 FMO 服务器 |
| `/fmo/activate` | `POST` | 设备证书在线激活（详见 [fmo-device-activate-api.md](fmo-device-activate-api.md)） |
| `/fmo/cert/user` `/intermediate` `/devicekey` | `POST` | 上传 PEM 证书/密钥 |

---

## 7. 音频实时电平、APRS、信令、媒体、串口、射频与 OTA API

| 模块 | 接口 | 方法 | 说明 |
|---|---|---|---|
| **实时电平** | `/vox_level` | `GET` | 返回 `meter_db`、`peak_db`、`aes17_db`、`vox_active` 等实时麦克风电平（供电平条 10 Hz 刷新） |
| **APRS** | `/aprs/stations` | `GET` | 返回已听到的 APRS 电台列表、本机 GPS 定位/卫星颗数与 APRS-IS 登录/验证状态 |
| **APRS** | `/save_aprs` | `POST` | 保存 APRS 开关、呼号、服务器、转发网关矩阵、固定坐标，或发送手动消息（`aprs_msg_dest`/`aprs_msg_text`）及手动发信标 |
| **信令** | `/save_signaling` | `POST` | 配置 CW / MDC1200 / DTMF / CTCSS 解码与尾音编码 |
| **媒体/保姆** | `/save_media` & `/media/playlist` | `POST` | 音乐播放目标、网络电台收藏、SMB、定时信标、播放/暂停/切歌（`action=snapshot|status|play|pause|next|prev`） |
| **串口/GPS** | `/save_serial` | `POST` | 配置 UART1（SCI 透传）与 UART2（GPS NMEA）引脚/波特率 |
| **射频模块** | `/radio/status` & `/save_radio` | `GET`/`POST` | 仅 `bh4tdv_rf`：读取/配置 SR-110U 频点、亚音、静噪、功率、RSSI |
| **传感器** | `/sensors/status` & `/sensors/i2c-scan` | `GET`/`POST` | 仅 `bh4tdv_rf`：AHT20 温湿度、磁罗盘与 I2C 总线扫描 |
| **OTA 升级** | `/ota/status` | `GET` | 返回当前版本、远端最新版本、下载进度与错误状态 |
| **OTA 升级** | `/ota/config` / `/ota/check` / `/ota/install` | `POST` | 配置 OTA 地址与令牌、检查更新、安装指定 `version` |
| **本地刷机** | `/update` | `POST` | `multipart/form-data` 上传 `.bin` 固件包直刷 |

---

## 8. 第三方集成示例

### 8.1 `curl` 命令行速查
```bash
# 1. 查询全局状态与当前来话呼号
curl -s http://192.168.31.210/api/status | jq '{mode: .comm_mode, rx: .rx, cellular: .cellular}'

# 2. 切换主通联模式为 DMR
curl -X POST http://192.168.31.210/api/comm_mode -d "mode=dmr"

# 3. 切换 4G 优先（不走 Wi-Fi）
curl -X POST http://192.168.31.210/save_4g -d "cellular_enabled=1&cellular_prefer_wifi=0&cellular_keep_ap=1"

# 4. 触发软重启
curl -X POST http://192.168.31.210/api/system -d "action=reboot"
```

### 8.2 极简第三方“来话大屏看板”（单文件 HTML，直接双击打开可用）
```html
<!doctype html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <title>NRL-ESP32 实时来话看板</title>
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
    <div id="state">守听中...</div>
    <div class="call" id="call">--</div>
    <div class="meta" id="meta">等待设备连接</div>
  </div>
  <script>
    const DEVICE = 'http://192.168.31.210'; // 改成你的设备 IP 或 .local 域名
    async function poll() {
      try {
        const s = await (await fetch(DEVICE + '/api/status', { cache: 'no-store' })).json();
        const rx = s.rx || {};
        document.getElementById('card').classList.toggle('live', !!rx.active);
        document.getElementById('state').textContent = rx.active ? '● 正在来话 (' + rx.source + ')' : '最近来话 · 本机 ' + s.active_callsign;
        document.getElementById('call').textContent = rx.callsign || '--';
        document.getElementById('meta').textContent =
          [rx.source, rx.dmr_id ? 'ID ' + rx.dmr_id : '', rx.tg_id ? 'TG ' + rx.tg_id : '', rx.codec].filter(Boolean).join(' · ') || ('模式: ' + s.comm_mode);
      } catch (e) {
        document.getElementById('meta').textContent = '连接失败: ' + e.message;
      }
    }
    poll();
    setInterval(poll, 1000);
  </script>
</body>
</html>
```
