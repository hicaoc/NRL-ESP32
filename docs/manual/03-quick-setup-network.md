# 第 3 章：首次配网、多 Wi-Fi 管理与 4G 全网通配置

[← 第 2 章：刷机与 OTA](02-flashing-and-ota.md) | [返回总纲](README.md) | [第 4 章：NRL/DMR/FMO 三模式通联 →](04-comm-modes.md)

---

## 1. 新手 3 步手机极速配网

![3 步极速配网示意图](assets/setup-3steps.svg)

1. 设备首次开机（或换了新环境连不上旧 Wi-Fi）时，会自动开启名为 **`NRL-xxxx`** 的开放热点。
2. 用手机连接该热点，系统会自动弹出**手机端精简配网向导**（若未自动弹出，打开手机浏览器手动访问 `http://192.168.4.1/setup`，注意是 `http://` 而非 `https://`）。
3. 按页面顺序完成 3 步：
   - **第 1 步**：选择 NRL 服务器（默认 `m.nrlptt.com`，端口 `60050`）。点击输入框可直接浏览全部内置服务器，输入关键字即可筛选。
   - **第 2 步**：填写你的**业余呼号**与 **SSID**（如 `BG4XYZ` / `1`）。
   - **第 3 步**：在下拉框中选择附近的 **2.4 GHz Wi-Fi 热点**，输入密码后点击 **保存并连接**。
4. 几秒内页面会自动回显设备获取到的局域网 IP（如 `192.168.31.210`），此时设备热点会在 5 秒后自动关闭以节省功耗，即可开始通联！

---

## 2. 多 Wi-Fi 热点列表与优先级（最多保存 5 个）

进入完整 Web 后台 → **WiFi 配置（`/wifi`）**：
- 设备支持保存最多 **5 个常用热点**（家里、办公室、手机个人热点等），列表顺序即为连接优先级；
- 可点击 **上移 / 下移 / 删除** 自由调整顺序；
- 断电重启或离开旧环境后，设备自动扫描并接入优先级最高的可用热点。

---

## 3. 4G 蜂窝网络配置（`gezipai_4g` 专属）

`gezipai_4g` 内置中国移动 OneMO **ML307R-DL** 4G LTE Cat.1 全网通模组（支持电信/移动/联通 4G Nano-SIM 卡）：

1. **插卡开机即用**：断电插入有效 Nano-SIM 卡，上电后约 **7~8 秒**即可完成驻网与拨号，屏幕顶部 Wi-Fi 旁显示绿色 **`4G -71dB`**，并自动通过 LTE 基站校准系统时钟。
2. **双网策略（Web `/wifi` → 4G 蜂窝卡片）**：
   - **启用 4G 模组**：关闭时模组进入 `AT+CFUN=0` 低功耗并释放电源键，显著延长续航。
   - **Wi-Fi 与 4G 同时在线时优先走 Wi-Fi**（默认勾选）：
     - 有 Wi-Fi 时走 Wi-Fi，零流量消耗；
     - 一旦走出 Wi-Fi 覆盖区，NRL / DMR / APRS-IS **自动无缝切到 4G**；回到室内 Wi-Fi 恢复后自动切回。
     - 取消勾选时则**强制 4G 优先**（仍可同时连着局域网 Wi-Fi 访问 Web 控制台）。
   - **纯 4G 在线时保持管理热点开启**（默认勾选）：在户外无路由器环境下，手机仍可连上设备的 `NRL-xxxx` 热点打开 `http://192.168.4.1` 切换房间、改 DMR 通话组或调音量，而语音数据继续走 4G！
   - **APN 设置**：绝大多数公网 SIM 卡留空（自动识别）即可；物联网专网卡可填入运营商指定 APN（如 `cmiot` / `ctnet` / `3gnet`）。

---

## 4. 专家深潜：网络状态机与 4G AT-Socket 路由原理解析

```mermaid
stateDiagram-v2
    [*] --> Boot: 上电启动
    Boot --> DualCheck: 并行启动 Wi-Fi STA + ML307R 4G
    DualCheck --> WifiPrimary: Wi-Fi 连上 & prefer_wifi=1
    DualCheck --> CellPrimary: 无 Wi-Fi 或 prefer_wifi=0 (且 4G ONLINE)
    DualCheck --> ApSetup: Wi-Fi & 4G 均离线 (保持 AP + Captive DNS)
    WifiPrimary --> CellPrimary: Wi-Fi 断开 / 切换 4G 优先
    CellPrimary --> WifiPrimary: Wi-Fi 恢复 & prefer_wifi=1
    CellPrimary --> CellWithAp: 无 Wi-Fi & keep_ap_on_4g=1 (保留 192.168.4.1 管理热点)
```

### 专家排障要点
- **为何在无路由器时手机连上 `192.168.4.1` 后配置了新 Wi-Fi 立刻生效？**  
  新版配网门户使用双层回退机制：保存新凭证后触发 `nrlWifiConnect` 异步重连并清除退避计时器，同时保持 AP 存活直至 `STA_GOT_IP` 成功后延迟 5 秒关闭，防止配置输错密码后失联。
- **ML307R-DL 为何使用 AT-Socket 而非 PPPoS？**  
  实测出厂 `ML307R-DL-MBRH0S01` 固件未实现串口 PPP（`ATD*99#` 返回 `ERROR`），固件直接在 921600 bps `UART1` 上驱动 ML307R 的 6 路并发 HEX Socket（`AT+MIPCALL` / `AT+MIPOPEN` / `AT+MIPSEND` / `+MIPURC`）：
  - HEX 帧模式彻底免疫 `\r\n` 与 `0x00` 二进制粘包，单路吞吐 ~45 KB/s，轻松承载 NRL 8 kHz G.711（~10 KB/s）与 DMR（~1 KB/s）；
  - 全双工异步 URC 泵在 `AT+MIPSEND` 发送期间同步捕获下行 `+MIPURC: "rudp"`，避免语音丢包；
  - 省去 lwIP PPP 约 34 KB Flash 与 RAM 开销；
  - 串口可通过 `AT+4G=?` 查看 IP/CSQ/运营商/IMEI/ICCID，通过 `AT+4G_AT=AT+CSQ` 直接诊断模组底层状态。
- **静态 IP 配置**：固定机房节点可在 `/wifi` 取消勾选 DHCP，手动指定 IP、子网掩码、网关与 DNS（DNS 不可留空，推荐 `223.5.5.5` 或路由器网关 IP）。

---
[← 第 2 章：刷机与 OTA](02-flashing-and-ota.md) | [返回总纲](README.md) | [第 4 章：NRL/DMR/FMO 三模式通联 →](04-comm-modes.md)
