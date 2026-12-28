# 第 7 章：带屏按键操作与串口 / 远程 AT 指令大全

[← 第 6 章：APRS、信令、媒体与 ESP-NOW](06-aprs-signaling-media.md) | [返回总纲](README.md) | [第 8 章：排障指南与二次开发 →](08-troubleshooting-api.md)

---

## 1. 带屏板卡界面解读与实体按键操作

以 `gezipai` / `gezipai_4g`（240×240 ST7789 彩屏）为例：

### 1.1 主界面元素一览
- **顶部状态栏**：
  - 最左：Wi-Fi 信号强度与信道（如 `-55dB 9`），未连路由器时显示 `AP <信道>`；
  - 左中（`gezipai_4g` 专属）：**独立常驻 4G 状态与信号**（`4G -71dB` 绿/黄/红、`4G REG`、`4G DIAL`、`4G SIM?`、`4G ERR`、`4G OFF`）；
  - 右侧：当前音量百分比 + 电池电量百分比。
- **中部核心区**：
  - 顶部模式状态（`NRL STANDBY` / `DMR ONLINE` / `FMO` / `TX` / `RX`）；
  - 大号呼号显示（待机显示本机呼号，来话时高亮显示对方呼号 + DMR ID / TG）；
  - 实时网络时间（支持 Wi-Fi SNTP 与 4G LTE `+CCLK` 自动授时）。
- **底部信息栏**：当前活跃 IP（走 4G 时显示 `4G 10.x.x.x`）、GPS 状态图标与双核 CPU 占用率（`core0/core1`）。

### 1.2 四键盲操菜单指南
| 按键 | 主界面功能 | 菜单内功能 |
|---|---|---|
| **`BOOT`（IO0）** | 短按打开配置菜单；开机长按 5 秒清 Wi-Fi | 返回上一级 / 退出菜单 |
| **`VOL+`（4G: IO18 / 普通: IO1）** | 增大音量 | 向上移动光标 |
| **`VOL-`（4G: IO8 / 普通: IO2）** | 减小音量 | 向下移动光标 |
| **`PTT`（4G: IO2 / 普通: IO18）** | 按住发射（NRL/DMR/FMO 跟随当前模式） | 确认选择 / 切换开关 / 切换 DMR 通话组 |

> **DMR 快速切组**：在 DMR 模式下按 `BOOT` 进入菜单 → 选择 **DMR TG** → 用 `VOL+`/`VOL-` 在内置组（`TG91`/`46001`/`46025`/`4601`）及自定义组间切换 → 按 `PTT` 生效，无需掏手机！

---

## 2. 专家控制台：全量 AT 指令速查手册

连接设备 USB 串口（**115200 bps, 8N1, CR+LF**），或通过 Web `POST /api/at`，即可用标准 `AT+<CMD>=<VAL>` 读写所有参数（查询一律用 `=?`）。

### 2.1 基础与系统管理
| 指令 | 示例 | 说明 | 远程 NRL AT 允许? |
|---|---|---|---|
| `AT` | `AT` | 列出设备当前支持的全部 AT 指令 | ✅ |
| `AT+READ=123` | `AT+READ=123` | 导出全部关键配置快照 | ✅ |
| `AT+REBOOT=1` | `AT+REBOOT=1` | 软重启设备 | ✅ |
| `AT+FACTORY_RESET=1` | `AT+FACTORY_RESET=1` | 恢复全部出厂默认设置并重启 | ❌ **仅本地串口** |

### 2.2 Wi-Fi 与 4G 蜂窝网络
| 指令 | 示例 | 说明 |
|---|---|---|
| `AT+WIFI_SSID` / `AT+WIFI_PASS` | `AT+WIFI_SSID=MyWiFi` | 设置/查询 Wi-Fi 名称与密码 |
| `AT+WIFI_EN` | `AT+WIFI_EN=1` / `0` | 启用或关闭 Wi-Fi STA |
| `AT+4G` | `AT+4G=?` / `AT+4G=RECONNECT` | 查询 4G 完整状态（IP/CSQ/RSSI/运营商/型号/IMEI/ICCID）或立即重拨 |
| `AT+4G_EN` | `AT+4G_EN=1` / `0` | 启用/关闭板载 ML307R 4G 模组 |
| `AT+4G_PREFER_WIFI` | `AT+4G_PREFER_WIFI=1` / `0` | `1`=Wi-Fi 优先（断网切 4G）；`0`=强制 4G 优先 |
| `AT+4G_KEEP_AP` | `AT+4G_KEEP_AP=1` / `0` | 纯 4G 在线无 Wi-Fi 时是否保持管理热点 |
| `AT+4G_APN` | `AT+4G_APN=ctnet` / `AUTO` | 配置自定义 APN 或恢复自动 |
| `AT+4G_AT` | `AT+4G_AT=AT+CSQ` | **仅本地串口**：向 ML307R 模组透传诊断 AT 指令 |

### 2.3 主通联模式、NRL、DMR 与 FMO
| 指令 | 示例 | 说明 |
|---|---|---|
| `AT+PTT_MODE` | `AT+PTT_MODE=NRL\|DMR\|FMO\|ESPNOW` | 切换主通联模式（同时控制 PTT 目标） |
| `AT+CALLSIGN` / `AT+SSID` | `AT+CALLSIGN=BG4XYZ` | 设置/查询 NRL 呼号与 SSID |
| `AT+SERVER` / `AT+PORT` | `AT+SERVER=m.nrlptt.com` | 设置/查询 NRL 服务器地址与端口 |
| `AT+DMR_SERVER` / `AT+DMR_PASS` | `AT+DMR_SERVER=dmr.nrlptt.com:62031` | 设置 DMR 服务器与密码 |
| `AT+DMR_CALL` / `AT+DMR_ID` / `AT+DMR_ESSID` | `AT+DMR_ID=4601234` | 设置独立 DMR 呼号、7 位 ID 与 2 位 ESSID |
| `AT+DMR_TG` / `AT+DMR_SLOT` / `AT+DMR_CC` | `AT+DMR_TG=46001`（个呼加 `P` 如 `P4601234`） | 设置通话组、时隙（1/2）与色码（1-15） |
| `AT+FMO_BCAST` | `AT+FMO_BCAST=ON\|OFF\|?` | 开关 FMO-V4 STATION 周期广播 |

### 2.4 音频、APRS、媒体与射频扩展
| 指令 | 示例 | 说明 |
|---|---|---|
| `AT+MIC_VOL` / `AT+SPK_VOL` | `AT+SPK_VOL=190` | 调整麦克风/输出音量 |
| `AT+TARGET` | `AT+TARGET=LOCAL\|NET\|BOTH` | 媒体/保姆音频播放目标 |
| `AT+BEACON` | `AT+BEACON=/sdcard/id.wav,30` / `OFF` | 设置或关闭定时语音信标 |
| `AT+RADIO` / `AT+RADIO_RXF` / `AT+RADIO_TXF` | `AT+RADIO_RXF=438.500` | 仅 `bh4tdv_rf`：查询/配置内置 SR-110U 射频参数 |
| `AT+DMO...` | `AT+DMORSSI` | 仅 `bh4tdv_rf`：直通 SR-110U 底层指令 |

---
[← 第 6 章：APRS、信令、媒体与 ESP-NOW](06-aprs-signaling-media.md) | [返回总纲](README.md) | [第 8 章：排障指南与二次开发 →](08-troubleshooting-api.md)
