# Chapter 3: First-Time Setup, Multi-Wi-Fi & 4G Cellular

[← Ch. 2: Flashing & OTA](02-flashing-and-ota.md) | [Manual Index](README.md) | [Ch. 4: NRL / DMR / FMO Modes →](04-comm-modes.md)

---

## 1. Beginner 3-Step Phone Setup (`/setup`)

![3-Step Phone Setup](../assets/setup-3steps.en.svg)

1. Power on the device. If no saved Wi-Fi is reachable, it creates an open hotspot named **`NRL-xxxx`**.
2. Connect your phone to `NRL-xxxx`. A mobile-optimized setup page pops up automatically (otherwise open `http://192.168.4.1/setup` in your browser using `http://`, not `https://`).
3. Complete the 3 steps in order:
   - **Step 1**: Choose an NRL server (default `m.nrlptt.com`, port `60050`). Click the box to browse all servers; type to filter.
   - **Step 2**: Enter your **Callsign** and **SSID** (e.g., `BG4XYZ` / `1`).
   - **Step 3**: Pick a **2.4 GHz Wi-Fi** network from the dropdown, enter its password, and tap **Save & Connect**.
4. Once connected, the page displays the LAN IP (e.g., `192.168.31.210`), the SoftAP turns off after 5 seconds, and you are ready to talk!

---

## 2. Multi-Wi-Fi Profiles (Up to 5 Saved Networks)

Open **Wi-Fi Config (`/wifi`)**:
- Store up to **5 Wi-Fi networks** (home, office, mobile hotspot) in priority order;
- Reorder with **Up / Down** or **Delete** any entry;
- On boot or roaming, the device automatically joins the highest-priority reachable network.

---

## 3. 4G LTE Cellular (`gezipai_4g`)

`gezipai_4g` includes an onboard OneMO **ML307R-DL** 4G LTE Cat.1 modem:

1. **Plug-and-Play SIM**: Power off, insert an active Nano-SIM, power on. Within **7–8 seconds**, the top bar displays green **`4G -71dB`** and the system clock syncs automatically from the LTE network (`+CCLK`).
2. **Dual-Link Controls (Web `/wifi` → 4G Card)**:
   - **Enable 4G Modem**: Disabling puts ML307R into `AT+CFUN=0` low-power mode to extend battery life.
   - **Prefer Wi-Fi when both online** (default ON): Uses Wi-Fi at home and seamlessly fails over to 4G outdoors, switching back automatically when Wi-Fi returns. Uncheck to force 4G priority while still accessing the Web UI over LAN Wi-Fi.
   - **Keep Config AP active on 4G-only** (default ON): Outdoors without a router, your phone can still connect to `NRL-xxxx` (`http://192.168.4.1`) to change servers, DMR TGs, or audio settings while voice flows over 4G.
   - **Custom APN**: Leave blank for automatic carrier provisioning, or set an IoT SIM APN (e.g., `cmiot`, `ctnet`).

---

## 4. Expert Deep-Dive: Routing State Machine & ML307R AT-Socket Engine

```mermaid
stateDiagram-v2
    [*] --> Boot
    Boot --> DualCheck: Start Wi-Fi STA + ML307R 4G
    DualCheck --> WifiPrimary: Wi-Fi OK & prefer_wifi=1
    DualCheck --> CellPrimary: No Wi-Fi or prefer_wifi=0 (4G ONLINE)
    DualCheck --> ApSetup: Both offline (SoftAP + Captive DNS)
    WifiPrimary --> CellPrimary: Wi-Fi lost / switch to 4G priority
    CellPrimary --> WifiPrimary: Wi-Fi restored & prefer_wifi=1
    CellPrimary --> CellWithAp: 4G-only & keep_ap_on_4g=1 (192.168.4.1 stays up)
```

### Why Native AT-Socket Instead of PPPoS on ML307R-DL?
Hardware verification on factory `ML307R-DL-MBRH0S01` confirmed that serial PPPoS (`ATD*99#`) is disabled in modem firmware. Instead, `cellular_ml307_service` drives the modem's native **6-socket TCP/UDP stack** (`AT+MIPCALL`, `AT+MIPOPEN`, `AT+MIPSEND`, `+MIPURC`) at **921600 bps in HEX framing mode**:
- 100% immune to `\r\n` / `0x00` framing corruption, delivering ~45 KB/s (NRL voice needs ~10 KB/s, DMR ~1 KB/s);
- Full-duplex URC dispatcher captures incoming `+MIPURC: "rudp"` voice packets even mid-`AT+MIPSEND`;
- Saves ~34 KB Flash & RAM compared to lwIP PPPoS;
- Local serial diagnostics: `AT+4G=?`, `AT+4G=RECONNECT`, `AT+4G_AT=AT+CSQ`.

---
[← Ch. 2: Flashing & OTA](02-flashing-and-ota.md) | [Manual Index](README.md) | [Ch. 4: NRL / DMR / FMO Modes →](04-comm-modes.md)
