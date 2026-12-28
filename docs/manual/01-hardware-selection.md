# 第 1 章：硬件选型、开箱认识与引脚总览

[← 返回总纲](README.md) | [下一章：刷机与 OTA →](02-flashing-and-ota.md)

---

## 1. 新手选型：我该选哪块板？

NRL-ESP32 一套固件覆盖 **9 款硬件板卡**（6 款 ESP32-S3 + 3 款 ESP32-S31），按使用场景快速定位：

| 使用需求 | 推荐板卡 | 核心理由 |
|---|---|---|
| 便携兜里揣、出门连手机热点/Wi-Fi 通联 | **`gezipai`**（格子派） | 自带 240×240 彩屏、电池、双麦/喇叭与 4 个实体按键 |
| 户外彻底脱离 Wi-Fi，插手机卡即用 | **`gezipai_4g`**（格子派 4G） | 板载 ML307R 4G Cat.1 全网通 + 3.5mm 耳机插入自动静音外放 |
| 想要手持机自带模拟 UHF 射频 + 网络网关 | **`bh4tdv_rf`** | BI4UMD 主板 + 伴侣扩展板 + 内置 SR-110U 射频模块 + 传感器 |
| 家里固定接 Moto 3188 车台做互联中继 | **`bh4tdv`** | 专用 3188 接口、三位频道拨码（0-7）、SCI 串口 |
| 同时接两部电台 + 离线按键环回自检 | **`bh4tdv_2900w`** | 双路 PTT/SQL、独立极性可调、无需联网即可按键测试音频环回 |
| 桌面大屏触控、听网台/蓝牙耳机/AI 语音 | **`s31_korvo`** / **`esp_mosaico`** | ESP32-S31 平台，支持 800×480 RGB 或 480×480 QSPI AMOLED 触屏 |
| 机房有线千兆网口稳如磐石 | **`s31_function_coreboard`** | ESP32-S31 + YT8531 千兆以太网（Wi-Fi 自动作备用） |

### 典型板卡实物一览

<div align="center">
  <img src="../gezipai.jpg" alt="格子派 ESP32-S3 终端" width="31%" />
  <img src="../NRL3188.jpg" alt="BH4TDV NRL-3188 控制板" width="31%" />
  <img src="../main2.jpg" alt="ESP32-S31 Korvo 触控终端" width="31%" />
</div>

<div align="center">
  <img src="../ESP32-S31-Korvo-1.png" alt="ESP32-S31-Korvo-1" width="46%" />
  <img src="../ESP32-S31-Function-CoreBoard-1.png" alt="ESP32-S31-Function-CoreBoard-1" width="46%" />
</div>

---

## 2. 格子派 4G 屏幕与按键接口图解

![格子派 4G 硬件与屏幕图解](assets/gezipai-4g-screen-layout.svg)

### 常见指示灯含义（新手速查）
- **网络蓝灯（NET LED）**：快闪 = 未联网/正在重连或配网热点模式；常亮 = 已连接网络且已链上 NRL/DMR/FMO 服务器。
- **发射红灯（PTT LED）**：点亮 = 本机正在发射（或正在驱动外接电台发射）。
- **接收绿灯（SQL / AUDIO LED）**：点亮 = 正在接收外接电台静噪或网络下行语音。
- **4G 模组绿灯（`gezipai_4g` 板载）**：慢闪 = 已注网 LTE 待机或数据在线；常灭 = 模组未上电或已关闭。

---

## 3. 专家深潜：核心硬件资源与 GPIO 差异表

### 3.1 格子派（`gezipai`）与 格子派 4G（`gezipai_4g`）关键引脚差异
> **专家踩坑提示**：两款板卡虽同为 ESP32-S3 + ES8311/ES7210 + ST7789，但**按键、屏幕 SPI 与 UART 引脚完全不同**，切勿混刷固件！

| 功能 | `gezipai`（Wi-Fi 版） | `gezipai_4g`（ESP32-S3-AI-2E） | 备注 |
|---|---|---|---|
| **PTT 键** | `GPIO18` | **`GPIO2`** | 均低电平有效 |
| **音量 + / 音量 -** | `GPIO1` / `GPIO2` | **`GPIO18`** / **`GPIO8`** | 菜单兼做上/下移 |
| **I2C（音频总线）** | `SCL=47`, `SDA=38` | `SCL=47`, `SDA=38` | ES8311(`0x18`) + ES7210(`0x40`) |
| **I2S 音频** | MCLK=40, BCLK=39, DOUT=48, WS=45, DIN=21 | 完全一致 | 16kHz/8kHz 全双工 |
| **功放使能 PA_EN** | `GPIO46` | `GPIO46` | `gezipai_4g` 插入耳机自动拉低静音 |
| **耳机插入检测** | 无 | **`GPIO16`**（低有效） | 100ms 消抖，插拔动态开关 `GPIO46` |
| **ST7789 屏幕 SPI** | SCLK=7, MOSI=6, DC=16, CS=15, RST=5, BL=4 | **SCLK=4, MOSI=5, DC=6, CS=7, RST=15, BL=9** | SPI 40MHz + 内部 DMA 缓冲防卡顿 |
| **ML307R 4G 模组** | 无 | **UART1 TX=1, RX=42, PWR=17(常高)** | GPIO42 需先 `gpio_reset_pin` 解除 JTAG |
| **电池电压 ADC** | `GPIO3`（1:2 分压） | `GPIO3`（1:2 分压） | 支持 Web `/battery` 万用表校准 |

### 3.2 ESP32-S3 vs ESP32-S31 平台特性对比
- **Web 浏览器直刷（WebSerial）**：6 款 ESP32-S3 板卡均支持直接通过 Chrome/Edge 访问 `https://ota.nrlptt.com` 一键免驱动烧录；ESP32-S31 平台请使用 `esptool` 命令行或官方烧录工具。
- **Flash 与分区布局**：ESP32-S3（16 MB Flash）使用 `part-s3.csv`（双 OTA 分区各 5 MB，保留 LittleFS 配置/呼号库与 `srmodels` 语音模型分区）；ESP32-S31 使用 `part-s31.csv`（单 App 分区 7 MB）。
- **RAM 架构守则**：所有需要写 NVS / LittleFS / SPI Flash 的任务栈均放在**内部 DRAM**，大缓冲区（如音频缓冲、4G Socket 队列、HTTP 表单缓冲）放在 **PSRAM**，确保在语音高并发时绝不触发 Flash Cache 禁用崩溃。

---
[← 返回总纲](README.md) | [下一章：刷机与 OTA →](02-flashing-and-ota.md)
