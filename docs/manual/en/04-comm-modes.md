# Chapter 4: NRL / DMR / FMO Voice Modes & Live Caller Display

[← Ch. 3: Wi-Fi & 4G Setup](03-quick-setup-network.md) | [Manual Index](README.md) | [Ch. 5: Audio Tuning & Radio Wiring →](05-audio-and-rf-wiring.md)

---

## 1. Mutually Exclusive 3-Mode Switcher & Live Caller Panel

At the top of the Web Overview (`/`):
- **Primary Voice Mode Bar**: Pick **NRL**, **DMR**, or **FMO** (mutually exclusive). Switching automatically reveals only the active mode's navigation menu and frees RAM/CPU from inactive stacks.
- **Independent Callsigns**: NRL, DMR, FMO, and APRS each maintain their own callsign settings.
- **Live Caller Card & Header Pill**: Displays the active incoming caller across **NRL / DMR / FMO / ESP-NOW** (callsign, DMR ID, TG/Slot, codec), highlights green while receiving, keeps the **last 5 heard stations**, and pops a global `#pill-rx` badge in the top bar on every sub-page.

| Feature | **NRL Mode** (Default) | **DMR Mode** | **FMO-V4 Mode** |
|---|---|---|---|
| **Protocol** | NRL UDP (default `60050`) | Homebrew MMDVM UDP (`62031`) | FMO-V4 MQTT over TLS |
| **Voice Codec** | G.711 A-law (8 kHz) / Opus (16 kHz) | Open-source `xombe` AMBE+2 | Opus |
| **Identity** | Callsign + SSID (`BG4XYZ-1`) | Independent Callsign + 7-digit DMR ID + ESSID | Device X.509 Certificate |
| **4G Support** | ✅ Native AT-Socket UDP | ✅ Native AT-Socket UDP | Wi-Fi / Ethernet |

---

## 2. NRL Mode (`/nrl`)
1. **Server Picker**: Click the server input to see the full server list (built-in + cloud synced); start typing to filter, or enter any custom host/IP and port.
2. **Callsign & SSID**: Valid amateur callsign (4–6 alphanumeric chars containing at least one digit, auto-uppercased) + SSID `0..255`.
3. **Codec & Tail Suppression**: Use G.711 for universal compatibility or Opus for cleaner audio; set `tail_suppress_ms` (`150–300 ms`) when bridged to an external radio with squelch tail (`0` for standalone handhelds).

---

## 3. DMR Mode (`/dmr` — `xombe` + RadioID Directory)
1. **DMR Identity**: Configure your independent DMR callsign, 7-digit DMR ID, and 2-digit ESSID (`00–99`).
2. **Per-Server Passwords**: Built-in `4602.master.brandmeister.network` and `dmr.nrlptt.com`, plus unlimited custom entries. Each preset stores **Name, Host, Port, and Password** together so switching masters never requires re-entering passwords.
   > **BrandMeister Note**: Enable **Hotspot Security** in BrandMeister SelfCare and save that personal password here.
3. **Talkgroup Presets & TG4000**: Built-in `TG91`, `46001`, `46025`, `4601`, plus custom group/private entries. On screened boards, switch TGs directly from the hardware button menu; click **TG4000** in Web UI to unlink dynamic groups.
4. **Offline RadioID Directory**: Download **China (`460xxxx`)** or **Asia** user database to Flash for instant ID → Callsign resolution on both LCD and Web UI.
5. **`xombe` Codec Options**: Toggle built-in **NS (Noise Suppression)** and **Open-Loop Quantization** (closed-loop = best audio quality; open-loop = lower CPU).

---

## 4. FMO-V4 Mode (`/fmo`)
- Supports online device certificate activation (`/fmo/activate`) or manual PEM upload;
- Lists discovered FMO servers with one-click favorites and P2P QSO control;
- **Own-Server Direct Connect & Broadcast (Expert)**: Connect directly to your own same-callsign FMO server as `super` role and broadcast periodic APRS-IS STATION beacons once MQTT, APRS-IS verified, and SNTP gates pass.

---
[← Ch. 3: Wi-Fi & 4G Setup](03-quick-setup-network.md) | [Manual Index](README.md) | [Ch. 5: Audio Tuning & Radio Wiring →](05-audio-and-rf-wiring.md)
