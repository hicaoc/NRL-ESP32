# 第 8 章：故障排障决策树、性能优化与第三方 Web 二次开发

[← 第 7 章：带屏操作与 AT 指令大全](07-screen-and-at-console.md) | [返回总纲](README.md)

---

## 1. 新手排障决策树（按症状 30 秒定位）

```mermaid
flowchart TD
    S["遇到问题?"] --> Q1{"设备能正常开机亮屏/亮灯吗?"}
    Q1 -- "不能" --> F1["检查 USB 5V 供电线（换粗线）或电池电量；确认刷对了对应板卡固件"]
    Q1 -- "能" --> Q2{"网络正常吗? (Wi-Fi有IP 或 4G显示 -xxdB)"}
    Q2 -- "Wi-Fi 连不上" --> F2["确认是 2.4GHz 热点非 5GHz；长按 BOOT 5 秒重置后走 /setup 重配"]
    Q2 -- "4G 显示 SIM?/REG/ERR" --> F3["断电重插 Nano-SIM；检查天线与卡余额；串口看 AT+4G=? 与 AT+4G_AT=AT+CSQ"]
    Q2 -- "网络正常" --> Q3{"能听到别人讲话吗?"}
    Q3 -- "听不到" --> F4["检查当前主模式 (NRL/DMR/FMO) 是否选对；查服务器在线绿点；gezipai_4g 检查耳机口是否误触发静音"]
    Q3 -- "能听但对方听不到我" --> F5["进 /audio 看实时电平表说话是否跳动；调大 mic_volume / mic_pcm_gain；检查 PTT 键或电台 SQL 极性"]
    Q3 -- "都有声但有回声/卡顿" --> F6["开启 AEC + 200Hz HPF；降低喇叭音量；DMR 确认 RadioID 库未在同步中"]
```

---

## 2. 高频疑难杂症 12 问（专家深度解答）

| # | 症状 | 根因分析 | 解决方案 |
|---|---|---|---|
| 1 | **手机连上热点后配置新 Wi-Fi，保存后仍不联网** | 旧版本存在热点模式退避计时未清空或密码输入含空格 | 升级至 `v0.8.130+`；核对 2.4GHz 频段；通过串口看 `WiFi: last_reason`（15=密码错，201=找不到 SSID） |
| 2 | **DMR 模式连不上 BrandMeister（`AUTH_FAIL`）** | BrandMeister 已弃用公共默认密码，必须使用 SelfCare 独立 Hotspot 密码 | 登录 BM SelfCare 设 Hotspot Security 密码，填入 Web `/dmr` 对应服务器条目并保存 |
| 3 | **DMR 语音期间 SPI 屏幕冻屏但声音还在** | 旧版把 SPI LCD DMA 显存放在 PSRAM，高并发语音+Flash 写入时发生 Octal PSRAM/Cache 总线争抢 | `v0.8.132+` 已将 SPI LCD 显存迁回内部 DMA SRAM（11.25 KB）并降频至 40 MHz + 缓存延迟落盘，彻底根治 |
| 4 | **DMR 来话只显示 `ID 460xxxx` 不显示呼号** | 本地尚未下载 RadioID 离线目录 | 在 Web `/dmr` 点击 **更新中国区呼号库**（约数秒完成，自动存 LittleFS） |
| 5 | **开启 APRS 射频转发后 NRL 断网** | 旧版本 APRS 高频任务/锁争抢导致网络心跳超时 | 升级至 `v0.8.130+`；同时按需只开启真实使用的转发方向 |
| 6 | **2900W 离线按 Loop 键无声音** | 旧固件需先连网启动音频桥接 | `v0.8.120+` 已改为完全不依赖网络，上电即可按 `IO1` 直接测试 ADC→DAC 环回 |
| 7 | **`gezipai_4g` 找不到 4G 或 `4G ERR`** | 刷错了普通 `gezipai` 固件（缺少 ML307R 驱动与引脚定义），或模组电源/SIM 异常 | 务必刷写 **`gezipai_4g`** 专用固件；串口执行 `AT+4G=?` 核验 `MODEL=ML307R` |
| 8 | **`gezipai_4g` 插入 3.5mm 耳机后外放依然出声** | 耳机插头未完全插到底导致 `GPIO16` 检测触点未拉低 | 确认插到底；串口观察 `IO: earphone inserted -> speaker PA muted` 日志 |
| 9 | **外接电台一直处于长发或完全不发射** | 电台 SQL 有效电平（高/低）与固件配置相反 | 进入 Web `/audio` 翻转 `SQL1`/`SQL2` 或 `PTT2` 有效电平即可实时生效 |
| 10 | **开启多个功能后内部堆内存（Heap）紧张** | TLS/MQTT、FMO、DMR、ESP-SR 均为内存大户 | 善用概览页的 **扩展功能模块开关**，不需要的 APRS/信令/媒体保持关闭即可常驻充裕内存 |
| 11 | **Web 后台 `http://192.168.x.x` 偶发打不开** | 同时打开太多浏览器标签页耗尽嵌入式 HTTP 的 3 个并发 socket | 关闭多余标签页，或等待几秒 LRU 自动回收旧连接；第三方轮询保持单路串行 |
| 12 | **串口查看日志时每次打开串口设备就重启** | 串口工具默认拉动了 USB-Serial/JTAG 的 `DTR`/`RTS` 线 | 在串口助手/Python `pyserial` 中关闭 `DTR=False, RTS=False` 再打开端口 |

---

## 3. 第三方自定义 Web 界面 & 二次开发入口

如果你希望打造自己的**俱乐部大屏看板、移动端控制 App、桌面监控工具或 Home Assistant 集成**：

1. **零门槛直接调设备 HTTP/JSON API**：  
   完整接口字段、参数与可直接双击运行的“实时来话大屏看板”单文件代码，请直接查阅 **[docs/web-api.md](../web-api.md)**！
2. **核心开发提示**：
   - 所有 `application/json` 响应均已开启 `Access-Control-Allow-Origin: *`，前端可直连跨域；
   - 实时来话信息已聚合在 `GET /api/status` 的 `rx` 对象中（`active`, `source`, `callsign`, `dmr_id`, `tg_id`, `slot`, `codec`），1 秒轮询即可；
   - 设备发现支持 mDNS（`http://<呼号>-<ssid>.local`）及局域网 UDP 发现。
3. **固件架构深入参考**：
   - 系统软件架构：[architecture.md](../architecture.md)
   - FMO 设备证书激活接口：[fmo-device-activate-api.md](../fmo-device-activate-api.md)
   - BH4TDV-RF 射频伴侣说明：[bh4tdv-rf.md](../bh4tdv-rf.md)
   - 单元测试指南：[testing.md](../testing.md)

---
[← 第 7 章：带屏操作与 AT 指令大全](07-screen-and-at-console.md) | [返回总纲](README.md)
