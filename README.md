# NRL ESP32 Radio Bridge

[English manual](README.en.md)

HTML 阅读版：[中文](README.html) / [English](README.en.html)

- **完整图文使用与专家手册**：[docs/manual/README.md](docs/manual/README.md)（含 8 章分册与离线 HTML 版 [NRL-ESP32-Manual.html](docs/manual/NRL-ESP32-Manual.html)）
- **第三方 Web 界面 HTTP/JSON API 文档**：[docs/web-api.md](docs/web-api.md)

当前固件版本：`0.8.134`

完整构建矩阵包含 `gezipai`、`gezipai_4g`、`bi4umd`、`bh4tdv`、`bh4tdv_2900w`、`bh4tdv_rf`、`s31_korvo`、`s31_function_coreboard` 和 `esp_mosaico`。其中 `gezipai_4g` 在保留格子派音频与屏幕功能的基础上增加 ML307R 硬件映射；`bi4umd` 保留其触摸屏和 TF 卡扩展，`bh4tdv_rf` 增加伴侣扩展板、SR-110U 射频、实体键及环境传感器；`esp_mosaico` 适配 ESP-Mosaico 的 480×480 QSPI AMOLED、BMI270/BMM150 传感器与 BQ27220 电量计。

本项目是以 ESP32-S31 为主要目标平台、兼容 ESP32-S3 板卡的 NRL 网络语音电台桥接固件，用于把电台音频、PTT、SQL、频道选择、串口透明传输和网络配置集中到一个嵌入式应用中。不同板卡分别适配 ES8311 或 ES8389 等音频编解码器，当前工程覆盖 Moto3188/NRL 硬件及 ESP32-S31 开发板。

## 支持的板卡

所有板卡均使用同一套 NRL 网络语音、Wi-Fi 配网门户、远程 AT 命令和 Wi-Fi OTA 固件升级功能；请选择与硬件一致的构建目标。BLE 配网适用于 ESP32-S3，ESP32-S31 使用触控配置界面（Korvo）或 SoftAP 配置门户。板级差异如下。

| 构建目标 | 板卡 / 芯片 | 板载与已适配功能 | 适用场景 |
| --- | --- | --- | --- |
| `gezipai` | 格子派，ESP32-S3 | ES7210 麦克风 ADC + ES8311 DAC、240×240 ST7789 彩屏、电池电压检测、音量+/音量-/PTT 三按键、三色状态灯、SCI 串口 | 带小屏幕和实体 PTT 的便携式网络语音终端 |
| `bh4tdv` | BH4TDV NRL-3188 / Moto3188 控制板，ESP32-S3 | ES8311 全双工音频、PTT/SQL/三色状态灯、三位频道选择（0–7）、SCI 串口；无板载屏幕 | 连接 3188 电台的网络桥接与频道控制 |
| `bh4tdv_2900w` | BH4TDV 2900W 控制板，ESP32-S3 | ES8311 全双工音频、双路 PTT/SQL、红/绿/蓝三状态灯、电池电压检测、语音环路测试按钮；无板载屏幕、无 SCI 串口 | 连接两部电台的网络桥接 |
| `bh4tdv_rf` | BH4TDV-RF（BI4UMD 主板 + NRL 伴侣扩展板），ESP32-S3 | ILI9341 触摸屏、ES8311、GPS、TF 卡、PCA9555 实体键、SR-110U 射频模块 | 带本机 UHF 收发与实体键交互的网络电台终端 |
| `s31_korvo` | ESP32-S31-Korvo-1，ESP32-S31 | ES8389 音频、800×480 RGB 触摸屏、ADC 按键（音量、模式、PTT）、TF 卡、USB-OTG 主机、板载 RGB 状态灯 | 带触控界面的多媒体/网络语音终端；UART1/SCI 与 UART2/GPS 默认关闭，可通过 Web/AT 启用 |
| `s31_function_coreboard` | ESP32-S31-Function-CoreBoard-1，ESP32-S31 | ES8311 音频、YT8531 千兆以太网、USB-A 主机、WS2812 RGB 状态灯、SCI 串口；无屏幕、无实体音量/PTT 键 | 需要有线网络或 USB 存储的功能核心板方案 |
| `esp_mosaico` | ESP-Mosaico，ESP32-S31 | ES8311 音频 + NS4150B 功放、480×480 QSPI AMOLED 触摸屏（CO5300 + CST9220）、BMI270 六轴 IMU、双 BMM150 磁力计、BQ27220 电量计、振动马达、功能按键；无 SD 卡（128MB SPI NAND） | 方形 AMOLED 触控的便携智能交互终端 |

### 板卡实物与界面

<div align="center">
  <img src="docs/gezipai.jpg" alt="格子派 ESP32-S3 终端" width="31%" />
  <img src="docs/NRL3188.jpg" alt="BH4TDV NRL-3188 控制板" width="31%" />
  <img src="docs/main2.jpg" alt="ESP32-S31 Korvo 触控界面" width="31%" />
</div>

从左至右：格子派 ESP32-S3 终端、BH4TDV NRL-3188 控制板、ESP32-S31-Korvo 触控终端界面。图片均来自本仓库的 `docs/` 目录。

### ESP32-S31 板卡实物

<div align="center">
  <img src="docs/ESP32-S31-Korvo-1.png" alt="ESP32-S31-Korvo-1 板卡" width="48%" />
  <img src="docs/ESP32-S31-Function-CoreBoard-1.png" alt="ESP32-S31-Function-CoreBoard-1 板卡" width="48%" />
</div>

左图为 `s31_korvo` 使用的 ESP32-S31-Korvo-1，提供屏幕、触摸、TF 卡、USB 主机及音频外设；右图为 `s31_function_coreboard` 使用的 ESP32-S31-Function-CoreBoard-1，提供 RJ45 千兆以太网、USB-A 主机、板载音频和 RGB 状态灯。

> 注意：由 NRL-OTA 提供的网页 USB 刷机支持六块 ESP32-S3 板：`gezipai`、`gezipai_4g`、`bi4umd`、`bh4tdv`、`bh4tdv_2900w` 和 `bh4tdv_rf`；两块 ESP32-S31 板请使用串口烧录。Korvo 的 UART1/SCI 与 UART2/GPS 使用 DVP 摄像头接口 GPIO，默认关闭，可通过 Web/AT 启用；启用后不能同时使用并口摄像头。

## 扩展功能与适用范围

以下能力已在当前代码中实现；其中标注“ESP32-S31”的功能主要面向 `s31_korvo`，会按板卡外设自动裁剪。

- **触控 UI 与统一配置（ESP32-S31 Korvo）**
  - 800×480 触摸界面可显示 NRL 通话、网络与音频状态，并提供 PTT、音量、配网及媒体控制。
  - 触摸界面、Wi-Fi 配置门户和 AT 命令使用统一的配置项，修改后立即保存并应用。
  - 提供中文字体显示、媒体封面/元数据显示和触控俄罗斯方块小游戏。

- **本地音乐、网络收音机与定时保姆（ESP32-S31）**
  - 支持从 TF 卡、USB 存储和 SMB 网络共享浏览并播放 WAV、MP3、FLAC、M4A、AAC 媒体，提供播放列表、目录浏览、收藏、循环和上下曲控制。
  - 可读取歌曲标题、艺术家、专辑和内嵌 JPEG/PNG 封面；NRL 下行语音开始时会优先中断本地媒体播放，保障对讲可用。
  - 支持 HTTP 网络收音机及电台收藏；媒体可输出到本地扬声器、NRL 网络或两者同时输出。
  - 可按设定间隔播放本地信标/音频，作为“保姆”定时播报。

- **蓝牙耳机（ESP32-S31）**
  - 支持经典蓝牙 HFP Audio Gateway：NRL 下行语音可播放到耳机，耳机麦克风可回传至语音链路。
  - 支持耳机扫描、配对记录、重连与音量控制；音乐可选择通过 A2DP 输出到蓝牙耳机。

- **ESP-NOW 脱网对讲**
  - 附近设备无需接入 AP 或 NRL 服务器即可进行广播式语音对讲，并可与常规 NRL 语音并行使用。
  - 发送端可选 G.711 8 kHz 或 Opus 16 kHz 宽带语音；接收端自动识别两种编码，收发开关和 PTT 目标可独立配置。

- **小智 AI 语音助手（ESP32-S31）**
  - 兼容小智开放协议，可连接公有或自建 WebSocket 服务；支持按键开始/结束聆听、Opus 语音上行及 TTS 回放。

- **NRL 视频通话（ESP32-S31 Korvo，需兼容 DVP 摄像头）**
  - 摄像头 JPEG 帧通过 NRL 协议分片发送，远端画面在触摸屏预览；音频继续复用现有 NRL 语音链路。

- **音频处理与链路增强**
  - 音频路由器将板载麦克风、NRL 下行、蓝牙耳机、ESP-NOW 与 AI 语音统一接入，并在 8 kHz / 16 kHz 语音域自动重采样和按路由调节增益。
  - 提供 AEC 回声消除、AI 降噪、麦克风高通滤波、尾音抑制及可持久化的编解码器增益/均衡等配置。
  - ESP32-S31 Function CoreBoard 还可使用板载 YT8531 千兆以太网；Wi-Fi 仍可作为回退连接。

- **版本 OTA 与发布服务**
  - OTA 管理系统已拆分到独立的 [`NRL-OTA`](https://github.com/hicaoc/NRL-OTA) 仓库：Go 服务端配合 Vue 管理界面，使用 SQLite 保存按板卡、版本和发布通道（如 `stable` / `beta`）划分的固件发布记录与更新说明。
  - 管理后台提供板卡介绍、各板卡固件历史与变更说明、USB 刷机入口，以及设备管理面板。设备在检查更新时会上报板卡型号、固件版本、呼号、SSID、IP 和最后在线时间，后台可识别有可用更新的设备。
  - 发布流程以**完整刷机包**为唯一来源：一次上传包含 bootloader、分区表、OTA data、应用及所需资源镜像。服务端从其中登记应用镜像作为设备 OTA 版本，并为 ESP32-S3 板生成其刷机页面所需的 manifest，避免两套固件来源不一致。
  - 所有九个构建目标均可接入 OTA 管理系统；六块 ESP32-S3 板还可通过 NRL-OTA 在 Chrome/Edge 中首次全量安装，`s31_korvo`、`s31_function_coreboard` 和 `esp_mosaico` 保持串口首次烧录，后续可使用设备 OTA。
  - 设备端保存 OTA 服务 URL 与设备令牌，定时或按需拉取兼容版本清单，可安装最新版本或指定历史版本；生产 OTA 下载仅接受 HTTPS。可通过本地串口 AT 命令 `AT+OTAURL`、`AT+OTACHECK`、`AT+OTALIST`、`AT+OTA` 管理和执行更新。
  - 管理员可通过网页登录或管理令牌维护发布；构建环境设置 `OTA_SERVER_URL`、`OTA_UPLOAD_TOKEN` 等变量后，`scripts/build.py` 会在构建成功后自动上传发布包。
  - 推荐使用 `scripts/publish_ota_mcp.py` 进行需要审核确认的正式发布。脚本通过 MCP 创建一次性上传会话，上传完整刷机包后校验状态，再显式确认发布；重复执行时会核对应用镜像大小和 SHA-256，不会重复创建相同版本。

```powershell
$env:OTA_SERVER_URL = 'https://ota.nrlptt.com/nrlota/api'
$env:OTA_ADMIN_TOKEN = '<管理员令牌>'
python scripts/publish_ota_mcp.py --version 0.8.59 --notes 'release notes'
# 仅核验服务器上的七板发布包：
python scripts/publish_ota_mcp.py --version 0.8.59 --verify-only
```

## 支持功能

- NRL UDP 网络语音桥接
  - 电台 SQL 有效时，采集板载音频编解码器的麦克风音频并通过 UDP 发送到 NRL 服务器。
  - 收到服务器下行语音时，拉起 PTT 输出，并通过 ES8311 或 ES8389 播放到电台或板载扬声器。
  - 默认使用 G.711 A-law 8 kHz；可切换为 Opus 16 kHz 宽带语音，接收端可自动识别两种编码。

- FMO-V4 网络通联（所有板卡）
  - 兼容 Open FMO 的 MQTT/SAS 认证、Ed25519 身份证书链、`FMO/RAW` 语音帧，以及 Opus 8 kHz/40 ms 和 IMA-ADPCM 下行解码。
  - 通过 APRS-IS 自动发现 FMO 中继服务器；FMO 下行复用现有扬声器/PTT，发射可在 NRL 与 FMO 间显式切换，避免麦克风同时发往两个网络。
  - NRL 与 FMO 的完整服务器列表统一缓存在 Flash 末尾的 LittleFS 分区（ESP32-S3 为 1152 KiB，ESP32-S31 为 896 KiB，旧 4 MB 布局为 640 KiB）；FMO 最多保存 256 台服务器，NRL 最多接受 512 台且单份 JSON 不超过 64 KiB。刷入新分区表后，设备会在首次启动阶段自动格式化空白文件系统，无需用户手工初始化。
  - 运行中的 FMO 服务器数组以及 NRL/FMO 列表读写缓冲均放在 PSRAM；PSRAM 分配失败时保留现有列表并返回错误，不回退占用内部 SRAM。
  - 在配置门户打开 `/fmo`，依次上传同一身份的 `userCert`、`intermediateCert`、`deviceKey` JSON，等待服务器列表出现后选择服务器并启用连接。证书与服务器列表保存在同一 LittleFS，网页不提供私钥读回接口。
  - FMO SAS 密码带有实时时间戳；设备需先完成 NTP 校时。页面中的“可用”身份状态和“已连接”状态均正常后，才会开始通联。
  - 物理 PTT 目标统一支持 `NRL`、`ESP-NOW`、`FMO` 三档，可从格子派/BI4UMD 菜单、Web“PTT 模式”或 `AT+PTT_MODE=NRL|ESPNOW|FMO` 切换并保存到 NVS。
  - S31 触屏主页在 FMO 发射启用后显示上下两个独立按钮（`NRL PTT` / `FMO PTT`）；FMO 来电呼号使用琥珀色，并在呼号上方显示来源、右上角显示实际语音编码。格子派和 BI4UMD 来电标题同样显示来源与编码。

- WiFi 和服务器配置门户
  - 设备启动后提供配置 AP 和 Web 页面。
  - 默认配置入口 IP 为 `192.168.4.1`。
  - 所有板卡启用 mDNS 与统一 DHCP 主机名：`<呼号>-<SSID>`（小写）；未配置时为 `nocall-0`，可通过 `http://nocall-0.local/` 访问。多台设备须使用不同的呼号或 SSID，避免名称冲突。
  - 在端口 80 发布 `_http._tcp` 和 `_nrl._tcp` 服务，TXT 记录包含呼号、SSID、固件版本和路径；可使用支持 mDNS/Bonjour 的工具发现设备。
  - 支持扫描附近 WiFi、配置 WiFi SSID/密码、服务器地址、端口、频道、呼号、音量等参数。
  - 支持在 `/update` 页面通过 WiFi 上传 `firmware.bin` 进行 OTA 刷机。
  - 长按 BOOT 键 5 秒可重置网络相关配置。

- BLE 蓝牙配置（ESP32-S3）
  - 设备启动后广播 BLE 设备名 `NRL-ESP32-CFG`。
  - 使用 Nordic UART 风格的 BLE 服务，通过手机或电脑 BLE 工具写入文本命令。
  - 支持配置 WiFi SSID/密码、服务器地址、端口、频道和呼号。
  - 配置保存后会自动重启 WiFi/UDP 连接。
  - ESP32-S31 因使用经典蓝牙耳机栈，不启用该 BLE 配网服务；请使用触控界面或 Wi-Fi 配置门户。

- 电台控制 IO
  - PTT 输出控制电台发射。
  - SQL1/SQL2 输入检测电台接收状态。
  - BH4TDV 提供三位频道选择输出，支持 `0..7` 共 8 个频道。
  - 状态灯按板卡提供三色 LED 或 WS2812 RGB 状态提示。

- PTT 按键发射控制（格子派）
  - 短按 PTT 键开启发射，再短按一次关闭发射（锁定式）。
  - 长按 PTT 键为即时发射（按住发射），松开按键立即停止发送。
  - 发射超时：发射持续超过设定时间后自动强制关闭（短按锁定和长按均受此限制）。
  - 超时时间默认 5 分钟，范围 `5..3600` 秒，可通过 `AT+PTT_TIMEOUT` 或 Web 配置页调节。

- 板载音频编解码与语音处理
  - ESP32-S3 / Function CoreBoard 使用 ES8311，Korvo 使用 ES8389；格子派另配 ES7210 麦克风 ADC。
  - 支持麦克风输入增益、线路输出音量、HP Drive 输出模式及接收模式下的下行播放队列。
  - BH4TDV 3188 与 2900W 的默认值：麦克风音量 220、线路输出音量 190、ADC PGA 增益 8、ADC 增益缩放 0；已保存的用户配置不会因固件升级被覆盖。

- 尾音消除（防回波激发）
  - ESP32 把网络语音播放给电台结束后，会在一段时间内丢弃电台返回的语音，不再转发到网络。
  - 用于抑制电台所接中继台的应答回波，避免网络上 2 台以上设备相互激发。
  - 默认 `0`（不抑制），范围 `0..5000` 毫秒，可通过 `AT+TAIL_SUPPRESS` 或 Web 配置页调节。

- 屏幕显示（格子派）
  - 板载 ST7789 240x240 SPI 彩屏，使用 LVGL 渲染，简洁现代科技风格深色界面。
  - 中间主区域显示呼号（接收语音时为呼叫方，待机/发送时为本机配置的呼号），呼号下方是较小的 SSID，再下面一行是当前时间。
  - 顶部状态栏左侧显示 WiFi 信号强度（dB 值），右侧显示电池电压。
  - 底部显示设备获取到的局域网 IP 地址；WiFi 连接失败进入配网状态时，改为显示配置热点的 IP 地址。
  - 时间通过 NTP 同步（CST-8 时区），未联网时显示 `--:--:--`。

- SCI 串口透明传输
  - 支持通过 NRL 数据包转发 SCI 串口数据。
  - 默认 SCI 配置为 `9600,8,N,1`。
  - SCI 参数可通过 AT 命令更新。

- 远程 AT 命令配置
  - 支持查询和设置频道、服务器、呼号、SSID、音量、SCI 参数等。
  - 支持远程重启命令。
  - 常用命令包括 `AT+CH`、`AT+D_IP`、`AT+D_PORT`、`AT+CALL`、`AT+SSID`、`AT+PTT_TIMEOUT`、`AT+TAIL_SUPPRESS`、`AT+MIC_GAIN`、`AT+MIC_PCM_GAIN`（`0.1`–`5.0`）、`AT+VOLUME`、`AT+HP_DRIVE`、`AT+SCI`、`AT+REBOOT`。

- 参数持久化
  - Wi-Fi、NRL、音频、串口及板卡运行参数以带版本和 CRC 的 Blob 保存到 64 KiB NVS。
  - 首次启动会写入默认配置，之后从持久化配置恢复。

## 默认配置

默认参数定义在 `src/lib/nrl_audio_config.h`：

| 项目 | 默认值 |
| --- | --- |
| WiFi SSID | `NRL-ESP32` |
| WiFi 密码 | `12345678` |
| 服务器地址 | `101.133.166.204` |
| 服务器端口 | `60050` |
| 本地端口 | `60050` |
| 呼号 | `NOCALL` |
| 呼号 SSID | `0` |
| 设备模式 | `22` |
| 下行语音超时 | `120 ms` |
| 心跳间隔 | `2000 ms` |

## BLE 配置命令

可使用 nRF Connect、LightBlue 等 BLE 工具连接 `NRL-ESP32-CFG`。

| 项目 | UUID |
| --- | --- |
| Service | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
| RX Write | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
| TX Notify | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

向 RX 特征写入以换行结尾的文本命令：

```text
HELP
GET
SET WIFI_SSID=your_ssid
SET WIFI_PASS=your_password
SET SERVER_HOST=101.133.166.204
SET SERVER_PORT=60050
SET CHANNEL=0
SET CALLSIGN=NOCALL
SAVE
APPLY
RESET_NET
REBOOT
```

`SET` 命令会立即保存配置；如果改动了 WiFi 或服务器参数，会自动让网络桥重新连接。`GET` 会通过 TX Notify 返回当前主要配置。

## 主要管脚

管脚集中定义在 `src/app/driver/board_pins.h`，各板卡的引脚表在 `board_pins_<board>.h`。

### BH4TDV NRL-3188（`bh4tdv`）

| 功能 | GPIO |
| --- | --- |
| PTT 输出 | `8` |
| SQL1 输入 | `17` |
| SQL2 输入 | `18` |
| 网络/心跳状态灯 | `1` |
| SQL 状态灯 | `2` |
| PTT 红灯 | `42` |
| 频道 bit0 | `40` |
| 频道 bit1 | `39` |
| 频道 bit2 | `38` |
| SCI RX | `6` |
| SCI TX | `7` |
| I2C SCL | `14` |
| I2C SDA | `21` |
| PA EN | `46` |
| I2S MCLK | `9` |
| I2S BCLK | `10` |
| I2S DOUT | `13` |
| I2S LRCLK | `12` |
| I2S DIN | `11` |
| BOOT 按键 | `0` |

频道输出为三位二进制编码，例如频道 `0` 输出 `000`，频道 `7` 输出 `111`。

### BH4TDV 2900W（`bh4tdv_2900w`）

| 功能 | GPIO |
| --- | --- |
| PTT1 输出 | `39`（固定高电平触发） |
| PTT2 输出 | `38`（与 PTT1 同步，Web 可配置高/低电平触发，默认高电平） |
| SQL1 输入 | `41` |
| SQL2 输入 | `40` |
| 网络/心跳状态灯（蓝） | `6` |
| SQL 状态灯（绿） | `5` |
| PTT 红灯 | `4` |
| 语音环路测试按钮 | `1`（按下时麦克风声音经 ES8311 ADC → ESP32 → ES8311 DAC 本地环回） |
| 电池电压 ADC | `7`（ADC1 通道 6） |
| I2C SCL | `14` |
| I2C SDA | `21` |
| I2S MCLK | `13` |
| I2S BCLK | `12` |
| I2S DOUT | `9` |
| I2S LRCLK | `10` |
| I2S DIN | `11` |
| BOOT 按键 | `0` |

SQL1/SQL2 触发电平可配置（低/高触发），通过 `AT+SQL1_POL=LOW|HI`、`AT+SQL2_POL=LOW|HI` 或 Web 配置门户的“SQL 触发极性”修改；任意一路触发即向网络发送语音，未接线的输入悬空时不会误触发。低电平触发时内部上拉，高电平触发时内部下拉。

## 屏幕显示（格子派）

格子派板载一块 ST7789 240x240 SPI 彩屏，管脚与小智（xiaozhi）格子派板一致。屏幕驱动位于 `src/app/driver/display.cpp`，面板用 IDF 内置的 `esp_lcd` ST7789 驱动，界面用 LVGL 渲染。

| 功能 | GPIO |
| --- | --- |
| LCD SCLK | `7` |
| LCD MOSI | `6` |
| LCD DC | `16` |
| LCD CS | `15` |
| LCD RST | `5` |
| LCD 背光 | `4` |
| 电池电压 ADC | `3`（ADC1 通道 2，1:2 分压） |

由于 LCD 占用 GPIO 4-7/15/16，格子派的 SCI 串口已从默认的 GPIO 4/5 移到 GPIO 9（RX）/ 8（TX），以避让 LCD 背光（4）与复位（5）。BH4TDV 板没有屏幕，SCI 仍为 GPIO 4/5。

界面布局：

- 顶部状态栏：左侧 WiFi 信号强度（dB），中间输出音量（百分比），右侧电池电压。
- 中间主区域：呼号上方的英文状态标题、呼号（大号字体）、SSID（小号）、当前时间。接收语音时显示呼叫方的呼号/SSID，待机或发送时显示本机配置的呼号/SSID（仅语音包参与判断，心跳包不影响）。
- 状态标题随收发实时变化：`STANDBY`（待机）、`RECEIVING`（接收中）、`TRANSMITTING`（发送中）、`FULL DUPLEX`（同时收发）。
- 底部：局域网 IP；进入配网（AP）状态时显示配置热点 IP（琥珀色）；**发送或接收语音时改为显示 NRL 服务器 host —— 发送为红色、接收为青色，显示配置的 host 字符串而非解析后的 IP**。

LVGL 以**本地组件**形式放在 `components/lvgl`。LVGL 与 esp_lcd 的对接（缓冲区、刷新、tick）直接写在显示驱动中；相关 Kconfig 只存在于带屏板卡自己的 defaults 文件中，无屏板卡不加载 LVGL。

## 启动流程

固件入口在 `src/app/main.cpp`：

1. 初始化串口日志。
2. 初始化外部电台配置和频道选择 IO。
3. 应用已保存的音频配置。
4. 初始化 PTT、SQL 和状态灯 IO。
5. 初始化屏幕（带屏板卡：格子派 ST7789 或 S31 Korvo RGB 触控屏）。
6. 启动 WiFi 配置门户。
7. 初始化 ES8311 音频编解码器并进入接收模式。
8. 启动 NRL 音频桥接任务。

收到网络下行语音时，固件会拉高 PTT 并开始向电台输出音频；语音包超时后释放 PTT。

## 构建和烧录

工程使用原生 ESP-IDF（≥6.1，含 ESP32-S31 支持），不再使用 PlatformIO。共有九个构建目标：
`gezipai`、`gezipai_4g`、`bi4umd`、`bh4tdv`、`bh4tdv_2900w`、`bh4tdv_rf`、`s31_korvo`、`s31_function_coreboard` 和 `esp_mosaico`。

首次需安装 ESP-IDF 工具链（一次性）：

```powershell
C:\esp\esp-idf\install.ps1 esp32s3,esp32s31
```

之后每开一个终端，先激活 ESP-IDF 环境：

```powershell
C:\esp\esp-idf\export.ps1        # Linux/macOS 用: . export.sh
```

用构建助手按板名编译/烧录/监视（第一个参数是板名，其余原样透传给 idf.py）：

```powershell
python scripts/build.py gezipai build                     # 编译格子派
python scripts/build.py bh4tdv build                      # 编译 BH4TDV
python scripts/build.py bh4tdv_rf build                   # 编译 BH4TDV-RF
python scripts/build.py s31_korvo flash monitor -p COM5   # S31: 编译+烧录+监视
python scripts/build.py s31_function_coreboard build      # S31 功能核心板
python scripts/build.py gezipai menuconfig                # 修改配置
```

每块板有独立的 `build/<board>/` 目录、`sdkconfig` 和一份完整的
`sdkconfig.<board>.defaults`，可随意切换且互不叠加配置。`NRL_BOARD` 由脚本通过
`-DNRL_BOARD_ID` 传入。

GitHub Actions 会在每次 push、pull request 或手动触发时，用官方 ESP-IDF 镜像原生构建
七块板，并上传各板的 `firmware` / `partition-table` / `bootloader` 作为构建产物，
打 tag 时发布到 Release。

## 固件刷机

### USB 网页刷机（由 NRL-OTA 提供）

本仓库不再包含 USB 网页刷机页面、静态资源或打包脚本。本项目仍会构建和上传包含 bootloader、分区表、OTA data、应用固件及资源镜像的完整刷机包；刷机页面和 manifest 由独立的 [`NRL-OTA`](https://github.com/hicaoc/NRL-OTA) 项目提供。

> NRL-OTA 支持六块 ESP32-S3 板（`gezipai`、`gezipai_4g`、`bi4umd`、`bh4tdv`、`bh4tdv_2900w` 和 `bh4tdv_rf`）的首次 USB 安装或恢复。ESP32-S31 因浏览器刷机工具不支持，`s31_korvo` 和 `s31_function_coreboard` 需使用串口烧录。

### WiFi 网页刷机

设备已经运行双 OTA 分区表后，可通过配置门户刷机：

1. 连接设备配置 AP，或访问设备在局域网中的 IP。
2. 打开 `http://192.168.4.1/update`，或从配置首页点击 `Firmware update`。
3. 上传对应板子的应用固件 `build/<板名>/nrl-esp32.bin`（例如格子派 `build/gezipai/nrl-esp32.bin`、BH4TDV `build/bh4tdv/nrl-esp32.bin`、Korvo `build/s31_korvo/nrl-esp32.bin`、功能核心板 `build/s31_function_coreboard/nrl-esp32.bin`）。
4. 上传完成后设备会自动重启到新固件。

注意：WiFi OTA 需要 `part.csv` 中的 `app0/app1` 双 OTA 分区布局。旧分区布局设备应先用 NRL-OTA 提供的 USB 网页刷机或串口刷机更新分区表。

## 目录结构

```text
src/app/main.cpp                  固件入口
src/app/driver/board_pins.h       板级管脚定义
src/app/driver/external_radio.*   电台配置、频道和持久化
src/app/driver/status_io.*        PTT、SQL、状态灯
src/app/driver/es8311.*           ES8311/I2S 音频驱动
src/app/driver/display.*          ST7789 LCD + LVGL 界面（仅格子派）
src/app/driver/sci_serial.*       SCI 串口
src/lib/nrl_audio_bridge.*        NRL UDP 音频桥接
src/lib/nrl_at_commands.*         远程 AT 命令
src/lib/ble_config.*              BLE 蓝牙配置
src/lib/wifi_config_portal.*      Web 配置门户
src/lib/nrl_audio_config.h        默认网络和音频参数
scripts/                          构建辅助脚本
```

## 许可证

本项目使用 MIT License，详见 `LICENSE`。
