# NRL-ESP32 完整使用与专家指南（规划总纲 + 图文手册）

> **Language / 语言**：**中文** | [English](en/README.md)  
> **设计原则：双轨制分层阅读**  
> - **新手轨道（快速上手）**：5 分钟完成刷机 → 手机配网 → 设呼号 → 按下 PTT 通联，零术语负担。  
> - **专家轨道（深度原理与排障）**：直击音频增益分级、ES8311/ES7210 寄存器、VOX/AEC 声学回环、4G AT-Socket 路由、DMR 声码器与 BrandMeister 协议、APRS iGate 转发防环路、内存/DMA 架构与串口 AT 自动化。

---

## 一、文档体系规划（全套 8 章蓝图）

| 章节 | 文件链接 | 新手内容（必读） | 专家内容（深度） | 配套图解 |
|---|---|---|---|---|
| **第 1 章** | [01-hardware-selection.md](01-hardware-selection.md) | 9 款板卡选型对比、开箱配件、按键与指示灯含义 | ESP32-S3 vs S31 硬件资源差异、GPIO 冲突表、耳机检测电路 | 实物图 + [格子派 4G 屏幕/引脚图](assets/gezipai-4g-screen-layout.svg) |
| **第 2 章** | [02-flashing-and-ota.md](02-flashing-and-ota.md) | 浏览器一键 Web 刷机（`ota.nrlptt.com`）、OTA 在线升级 | `esptool` 命令行烧录、原生 ESP-IDF 编译、三种重置与救砖 | 刷机参数与重置矩阵 |
| **第 3 章** | [03-quick-setup-network.md](03-quick-setup-network.md) | 手机连热点 3 步首次配网、多 Wi-Fi 自动切换、4G 插卡即用 | Captive DNS、静态 IP、4G AT-Socket 路由状态机、AP 保活 | [3 步手机配网图](assets/setup-3steps.svg) + 状态机 |
| **第 4 章** | [04-comm-modes.md](04-comm-modes.md) | **NRL / DMR / FMO 三模式切换**与独立呼号、网页实时来话呼号 | NRL UDP、DMR Homebrew + `xombe` + RadioID 呼号库、FMO 证书 | 三模式协议对比表 |
| **第 5 章** | [05-audio-and-rf-wiring.md](05-audio-and-rf-wiring.md) | 实时电平表调音、VOX 上手、2900W 离线环回自检 | ES8311/ES7210 增益分级、AEC/NSNET2、3188/2900W 极性与隔离 | [音频 DSP 链路图](assets/audio-dsp-pipeline.svg) + [电台接线图](assets/radio-wiring-guide.svg) |
| **第 6 章** | [06-aprs-signaling-media.md](06-aprs-signaling-media.md) | 开启 APRS 上报、信令解码、听网台/保姆、ESP-NOW 直通 | APRS 6 向网关防环路、RF AFSK + VOX 发射、AudioFocus 机制 | APRS 6 向拓扑图 |
| **第 7 章** | [07-screen-and-at-console.md](07-screen-and-at-console.md) | 带屏板卡界面元素解读、四键盲操菜单与 DMR 快速切组 | 全量串口 AT 与远程 NRL AT 速查、安全隔离策略 | 屏幕与按键速查表 |
| **第 8 章** | [08-troubleshooting-api.md](08-troubleshooting-api.md) | 30 秒排障决策树、高频 12 问速查 | 内存/DMA 调优、防串口复位、第三方 Web 二次开发（[web-api.md](../web-api.md)） | 排障决策树流程图 |

> 离线单文件图文阅读版：[NRL-ESP32-Manual.html](NRL-ESP32-Manual.html)（由 `python scripts/render_manual_html.py` 自动生成，含全部内嵌 SVG 图解与 API 参考）。

---

## 二、快速入门实战（新手 5 分钟通联）

### 2.1 全系列支持板卡速览
| 板卡名（`board`） | 主控 | 屏幕 | 音频 Codec | 特色硬件 | 典型用途 |
|---|---|---|---|---|---|
| `gezipai` | ESP32-S3 | 240×240 SPI | ES8311 + ES7210 | 便携电池 + 4 键 | 便携 Wi-Fi 手咪/通联机 |
| `gezipai_4g` | ESP32-S3-AI-2E | 240×240 SPI | ES8311 + ES7210 | **板载 ML307R 4G** + 耳机检测 | 户外无 Wi-Fi 4G 全网通便携机 |
| `bi4umd` | ESP32-S3 | 240×240 SPI | ES8311 | GPS + 扩展外设 | 便携/车载多模终端 |
| `bh4tdv_rf` | ESP32-S3 | 240×240 SPI | ES8311 | **内置 SR-110U 射频模块** + 温湿度/罗盘 | 射频中继/手持一体化网关 |
| `bh4tdv` | ESP32-S3 | 无屏 | ES8311 | 紧凑盒子形态 | 固定节点 / 外接电台网关 |
| `bh4tdv_2900w` | ESP32-S3 | 无屏 | ES8311 | 2900W 专用接口 + 离线 Loop 自检 | 车台/基地台网关 |
| `s31_korvo` | ESP32-S31 | SPI LCD | ES8311 + ES7210 | 新一代 S31 平台 | 桌面交互式终端 |
| `s31_function_coreboard` | ESP32-S31 | 无屏 | ES8311 | S31 核心底板 | 嵌入式评估/定制网关 |
| `esp_mosaico` | ESP32-S31 | AMOLED 触屏 | ES8311 + ES7210 | 触控屏 + 多传感器 | 旗舰触屏多模对讲机 |

### 2.2 首次刷机与 3 步手机配网流程

```mermaid
flowchart TD
    A["1. 上电或浏览器访问 ota.nrlptt.com 刷入固件"] --> B["2. 手机连接设备热点 NRL-xxxx"]
    B --> C{"是否自动弹出配网向导?"}
    C -- "是" --> D["进入 3 步精简配网页 /setup"]
    C -- "否" --> E["浏览器手动输入 http://192.168.4.1/setup"] --> D
    D --> F["第 1 步: 选择 NRL 服务器与端口 (默认 m.nrlptt.com:60050)"]
    F --> G["第 2 步: 填写业余呼号与 SSID (如 BG4XYZ / 1)"]
    G --> H["第 3 步: 下拉选择 Wi-Fi 热点并输入密码 → 保存并连接"]
    H --> I{"Wi-Fi 连接成功?"}
    I -- "成功" --> J["显示局域网 IP, 按 PTT 即可开始通联!"]
    I -- "户外无 Wi-Fi (4G 板)" --> K["插入 Nano-SIM, 等待顶部栏出现 4G -xxdB 即可通联"]
```

> **新手提示**：
> - 忘记密码或更换环境连不上时，开机后**长按 `BOOT` 键 5 秒**即可清除 Wi-Fi 回到热点配网模式；或在 Web 概览页点击**恢复出厂设置**。
> - `gezipai_4g` 手机插卡即用（无需配网即可通过 4G 联网），且默认开启**纯 4G 时保留管理热点**，手机随时可连热点改呼号、换服务器或切 DMR 组。

---

## 三、系统核心架构与信号流（高手必读）

### 3.1 系统总架构（三主模式互斥 + 独立扩展模块）

```mermaid
flowchart LR
    subgraph Input["音频与控制输入"]
        MIC["麦克风 / 电台 RX<br/>ES7210 / ES8311 ADC"]
        PTT["实体 PTT (IO2) / SQL / VOX / 网页 PTT"]
    end

    subgraph DSP["实时音频 DSP (Core 1)"]
        HPF["200Hz HPF"] --> AEC["esp-sr AEC + NSNET2 AI降噪"] --> GAIN["PCM Gain / VOX 状态机"]
    end

    subgraph Modes["主通联模式 (三选一互斥)"]
        NRL["NRL 模式<br/>G.711 / Opus UDP:60050"]
        DMR["DMR 模式<br/>xombe AMBE + Homebrew UDP"]
        FMO["FMO-V4 模式<br/>MQTT/TLS + Opus"]
    end

    subgraph Ext["可选扩展模块 (默认关闭按需开启)"]
        APRS["APRS / AFSK / iGate"]
        SIG["CW / MDC1200 / DTMF / CTCSS"]
        NOW["ESP-NOW 无网直通"]
    end

    subgraph Net["多路网络承载"]
        WIFI["Wi-Fi STA (lwIP)"]
        CELL["ML307R 4G (921600bps AT-Socket)"]
    end

    MIC --> DSP
    PTT --> Modes
    DSP --> Modes
    DSP --> Ext
    Modes --> Net
    APRS --> Net
    Modes --> SPK["ES8311 DAC → 功放/耳机 (GPIO16 自动切换)"]
```

### 3.2 为什么这样设计？（解决专家常见困惑）

1. **为什么 NRL / DMR / FMO 设计为三选一互斥且各配独立呼号？**
   - **内存与算力确定性**：FMO（TLS/MQTT + Opus）约占 44 KB 内部任务栈，`xombe` AMBE 编解码与 `esp-sr` AFE 需稳定实时算力。互斥切换保证运行任一模式时内部 DRAM 富余 ≥ 45 KB，避免碎片化导致 OOM 或语音卡顿。
   - **业余法规与习惯匹配**：NRL 使用 `呼号-SSID`，DMR 使用 `呼号 + 7位 DMR ID + ESSID`，FMO 绑定 `身份证书呼号`，三者独立存储互不干扰。

2. **为什么 `gezipai_4g` 采用原生 AT-Socket 而不是 PPPoS？**
   - 实测板载 `ML307R-DL-MBRH0S01` 固件未开放串口 PPP 拨号（`ATD*99#` 返回 `ERROR`），但其内置 TCP/UDP 协议栈（`AT+MIPCALL`/`AT+MIPOPEN`/`AT+MIPSEND`/`+MIPURC`）在 **921600 bps HEX 帧模式**下吞吐达 ~45 KB/s（NRL 语音仅需 10 KB/s、DMR 仅需 1 KB/s），且省去 lwIP PPP 约 34 KB Flash 与 RAM，同时支持 `+CCLK` 4G 基站自动授时。
   - **路由切换逻辑**：`prefer_wifi = 1` 时 Wi-Fi 断线自动无缝切到 4G，Wi-Fi 恢复后自动切回；设为 `0` 时强制走 4G（此时局域网 Wi-Fi 仍可用于访问 Web 管理后台，互不冲突）。

3. **音频啸叫、底噪大、声音闷或 VOX 误触发怎么精准调校？（增益分级法则）**
   ```text
   拾音头/电台输入 → [1] 硬件 PGA (ES8311 REG14 / ES7210) → [2] ADC 音量 (mic_volume)
                  → [3] 软件 PCM 增益 (mic_pcm_gain) → [4] 200Hz HPF + AI 降噪 / AEC → 编码发送
   ```
   - **专家黄金口诀**：先调硬件级（避免削波失真），再调软件 `mic_pcm_gain`（目标正常说话时 Web 电平表峰值落在 **`-12 dB ~ -6 dB`**），最后开启 `HPF` 滤除低频风噪/电源哼声。
   - **VOX 滞回防抖**：`vox_open_db`（开启阈值，如 `-32 dB`）应比环境底噪高 `8~12 dB`，`vox_close_db`（关闭阈值，如 `-40 dB`）比开启低 `6~8 dB`，配合 `vox_hang_ms`（如 `600 ms`）防止字间断续。
   - **外接电台尾音抑制**：若中继/对讲机松手有静噪尾音，开启 `tail_suppress_ms`（推荐 `150~300 ms`），避免回传尾音触发死循环。

4. **APRS 射频转发（AFSK）与 VOX 共存要点**
   - 发送 APRS 信标/消息时支持分别投递到 **APRS-IS 网络**、**NRL 网络语音通路** 和 **扬声器射频通路（AFSK）**；射频发射会自动拉高 PTT（或通过带前导静音/音调的音频触发电台 VOX）。
   - 使用 6 向网关转发（RF ↔ IS ↔ NRL）时，建议只开实际需要的单向或双边路径，并确保 `RF Receive` 与 `RF Transmit` 电平合理，防止同一包反复环回。

5. **DMR 常见问题专家速查**
   - **连不上 BrandMeister（`AUTH_FAIL`）**：必须在 BrandMeister SelfCare 设置 **Hotspot Security Password**，并在 Web `/dmr` 对应服务器条目中保存该密码（不同服务器独立保存密码，切换无需重输）。
   - **呼号只显示数字 ID 不显示呼号**：前往 Web `/dmr` 点击更新 **RadioID 呼号库**（推荐中国区 `460xxxx` 体积小、更新快，毫秒级离线检索并自动缓存到 Flash）。
   - **带屏板卡快速切组**：通过实体按键菜单可直接切换内置及自定义的常用 TG（如 `TG91`、`46001`、`46025`、`4601`）。

---

## 四、带屏操作与串口 AT 速查

### 4.1 格子派 / 格子派 4G 按键映射
| 按键 | 引脚 (`gezipai_4g`) | 短按 / 长按功能 |
|---|---|---|
| **PTT** | `GPIO2` | 按住发射（NRL / DMR / FMO 跟随当前模式）；菜单中确认 |
| **音量 +** | `GPIO18` | 增大音量；菜单中上移 |
| **音量 -** | `GPIO8` | 减小音量；菜单中下移 |
| **BOOT** | `GPIO0` | 打开/退出菜单；开机后长按 5 秒重置 Wi-Fi |

### 4.2 高频串口 AT 指令速查（115200 8N1）
| 指令 | 作用 |
|---|---|
| `AT` | 列出所有支持的 AT 指令 |
| `AT+READ=123` | 导出当前全部配置摘要 |
| `AT+WIFI_SSID=xxx` / `AT+WIFI_PASS=yyy` | 串口直接配置 Wi-Fi |
| `AT+4G=?` / `AT+4G=RECONNECT` | 查询 4G 详细状态（IP/CSQ/运营商/IMEI/ICCID）或立即重拨 |
| `AT+4G_EN=1\|0` / `AT+4G_PREFER_WIFI=1\|0` / `AT+4G_APN=ctnet\|AUTO` | 4G 开关、路由优先级与 APN 设置 |
| `AT+4G_AT=<模组AT>` | 仅本地串口：向板载 ML307R 透传原始诊断指令 |
| `AT+DMR_TG=46001` / `AT+DMR_SLOT=2` | 快速切换 DMR 通话组与时隙 |
| `AT+REBOOT=1` / `AT+FACTORY_RESET=1` | 软重启 / 恢复出厂设置（恢复出厂仅限本地串口） |

---

## 五、常见问题快速排障（FAQ）

| 现象 | 新手排查 | 专家深查 |
|---|---|---|
| **连上热点后没自动弹配网页** | 手动浏览器打开 `http://192.168.4.1/setup`（勿用 `https://`） | 关闭手机蜂窝数据自动切换，确认 Captive DNS 端口 53 未被代理拦截 |
| **配置新 Wi-Fi 后蓝灯仍快闪** | 检查 2.4 GHz 频段（ESP32 不支持 5 GHz）与密码 | 串口看 `WiFi:` 日志 `last_reason`（15=密码错，201=未找到 SSID） |
| **4G 顶部显示 `4G SIM?`** | 确认断电插卡、金属触点方向正确、卡未欠费/未锁 PIN | 串口 `AT+4G_AT=AT+CPIN?` 与 `AT+4G_AT=AT+CSQ` 排查 SIM 与天线 |
| **插入 3.5mm 耳机仍外放** | 仅 `gezipai_4g` 支持硬件插入检测，确认插头完全插到底 | 串口查看 `IO: earphone inserted -> speaker PA muted` 日志（检测脚 `GPIO16` 低有效） |
| **语音通联有明显回声** | 降低喇叭音量或拉开麦克风距离 | 在 `/audio` 开启 **AEC 回声消除** 并选择正确的参考源 |
| **第三方 Web 界面拉取数据报 CORS** | 升级设备至 `v0.8.133+` | 确认请求使用 `GET` 或 `POST application/x-www-form-urlencoded`，详见 [web-api.md](../web-api.md) |

---

## 六、后续图文扩充建议清单

如需继续完善本套文档为可对外发布的正式图文手册（含 HTML/PDF 导出），建议按以下优先级补齐配图与分章：
1. **实物与界面截图（建议优先）**：配网 3 步手机截图、概览页（含实时来话呼号 + 3 模式切换）截图、格子派 4G 屏幕（Wi-Fi + 4G 并排状态栏）实拍图。
2. **接线矢量图（SVG）**：`bh4tdv_2900w` / 通用 K 头电台 PTT+SQL+音频接线图、电池与耳机检测原理简图。
3. **分章展开**：按第一章规划逐一拆分为 `docs/manual/01-*.md` ~ `08-*.md`，并复用 `scripts/render_readme_html.py` 一键渲染离线单文件 HTML 手册。
