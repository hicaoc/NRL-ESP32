# 第 2 章：固件安装、Web 刷机与 OTA 在线升级

[← 第 1 章：硬件选型](01-hardware-selection.md) | [返回总纲](README.md) | [第 3 章：快速配网与 4G →](03-quick-setup-network.md)

---

## 1. 新手推荐：浏览器一键 USB 刷机（无需装任何软件）

适用板卡：`gezipai`、`gezipai_4g`、`bi4umd`、`bh4tdv`、`bh4tdv_2900w`、`bh4tdv_rf`（全部 6 款 ESP32-S3 板卡）。

1. 用**带数据传输功能**的 USB-C 数据线将设备连接到电脑。
2. 使用 **Chrome** 或 **Edge** 浏览器打开：`https://ota.nrlptt.com`
3. 在页面中选择**与你硬件完全一致的板卡型号**（例如格子派 4G 必须选 `gezipai_4g`，切勿选成 `gezipai`）。
4. 点击 **刷写固件 / Flash**，在弹出的串口列表中选择新出现的 COM 口（ESP32-S3 内置 USB-Serial/JTAG，Win10/11 免装驱动）。
5. 等待约 30~60 秒进度到达 100%，设备自动重启并亮屏/亮灯即可开始配网！

> **新手小技巧**：如果插上电脑没出现串口，请按住板子上的 **`BOOT` 键不松手 → 再插上 USB（或按一下 RST）→ 松开 `BOOT`**，强行进入下载模式。

---

## 2. 日常升级：Wi-Fi OTA 一键云端升级与本地刷入

设备联网后，无需再插 USB 线，直接打开设备 Web 后台 → 左侧菜单 **固件升级（`/update`）**：
- **云端 OTA 检查升级**：点击 **检查更新** → 发现新版本后点击 **立即安装**，设备自动下载校验并重启到新分区（失败自动回滚，绝不变砖）。
- **本地 `.bin` 离线升级**：在 `/update` 页面直接选择编译好的 `nrl-esp32.bin` 上传刷写（约 20~30 秒）。

---

## 3. 专家深潜：命令行烧录、源码编译与救砖

### 3.1 `esptool` 精准烧录（保留配置 vs 整机首次烧录）

- **仅更新应用固件（保留 Wi-Fi、呼号、DMR 密码与 RadioID 呼号库）**：
  ```powershell
  python -m esptool --chip esp32s3 -p COM14 -b 921600 --before default-reset --after hard-reset write-flash --flash-mode dio --flash-size 16MB --flash-freq 80m 0x20000 build\gezipai_4g\nrl-esp32.bin
  ```
- **新板首次完整烧录（含 Bootloader + 分区表 + OTA Data + App + 语音模型）**：
  ```powershell
  python -m esptool --chip esp32s3 -p COM14 -b 460800 --before default-reset --after hard-reset write-flash "@build/gezipai_4g/flash_args"
  ```

### 3.2 本地原生 ESP-IDF 编译（无 PlatformIO 依赖）
项目使用 ESP-IDF 6.2/6.3 原生构建，通过 [scripts/build.py](../../scripts/build.py) 自动为每块板隔离构建目录（`build/<board>`）与 `sdkconfig`：

```powershell
# 1. 激活 ESP-IDF 环境
& C:\esp\esp-idf\export.ps1

# 2. 编译单个板卡
python scripts/build.py gezipai_4g

# 3. 编译全部 9 款板卡
python scripts/build.py all
```

### 3.3 三种重置与救砖方式对比

| 方式 | 触发途径 | 清除范围 | 适用场景 |
|---|---|---|---|
| **仅清 Wi-Fi（保留呼号/音频）** | 开机后长按 **`BOOT` 键 5 秒**，或 Web `/api/system` `reset_net` | 仅已保存 Wi-Fi 列表 | 搬到新环境、热点死循环 |
| **恢复出厂设置** | Web 概览页 **恢复出厂设置**，或本地串口 `AT+FACTORY_RESET=1` | 全部 NVS + 音频 + 模式 + DMR/FMO/4G 配置 | 配置调乱、转手他人 |
| **全片擦除救砖** | `esptool --chip esp32s3 -p COMx erase-flash` 后重新完整烧录 | 整片 Flash（含 LittleFS） | 分区表变更或严重异常 |

> **安全机制说明**：`AT+FACTORY_RESET=1` 在远程 NRL UDP AT 通道被硬性禁用，仅允许**物理串口**或**局域网 Web 概览页**触发，防止公网恶意擦除设备配置。

---
[← 第 1 章：硬件选型](01-hardware-selection.md) | [返回总纲](README.md) | [第 3 章：快速配网与 4G →](03-quick-setup-network.md)
