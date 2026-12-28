# Chapter 5: Audio Tuning, VOX / AEC & External Radio Wiring

[← Ch. 4: NRL / DMR / FMO Modes](04-comm-modes.md) | [Manual Index](README.md) | [Ch. 6: APRS, Signaling, Media & ESP-NOW →](06-aprs-signaling-media.md)

---

## 1. Beginner Audio Setup (3-Minute Sound Check)

Open **Audio Settings (`/audio`)** and watch the **10 Hz real-time mic VU meter**:

1. Speak normally and adjust **Mic Volume** / **Mic PCM Gain** so speech peaks land in the **`-12 dB to -6 dB`** green zone (clear, punchy, no red clipping).
2. Enable **200 Hz High-Pass Filter (HPF)** to remove wind rumble, fan noise, and AC hum.
3. For handheld speakerphone use, enable **AEC (Echo Cancellation)** (reference: *Network playback*) and **AI Noise Reduction (NSNET2)**.
4. Click **Restore Defaults** anytime if settings get out of hand.
5. **Offline Loopback Test (`bh4tdv_2900w`)**: Hold the onboard **`LOOP` button (`GPIO1`)** even with **no Wi-Fi / no network** — mic audio routes straight from ES8311 ADC to DAC for instant hardware verification!

---

## 2. Expert Deep-Dive: DSP Gain Staging & VOX Tuning

![Audio DSP Gain-Staging Diagram](../assets/audio-dsp-pipeline.en.svg)

### 2.1 Proper Gain-Staging Order
1. **Stage 1 — Analog PGA**: ES8311 `REG14` (`0..10`, `0..+30 dB`) or ES7210 mic gain. When feeding line-level audio from a mobile radio, **reduce PGA first** to prevent ADC front-end clipping.
2. **Stage 2 — ADC Digital Volume**: `mic_volume` (`0..255`, where `191 = 0 dB` on ES8311).
3. **Stage 3 — Software PCM Gain**: `mic_pcm_gain` (`0.1x–5.0x`) to fine-tune speech peaks into `-12 to -6 dB`.
4. **Stage 4 — Output DRC**: Enable ES8311 `DAC DRC` (`REG34/REG35` in Expert Mode) to boost quiet voices without distorting loud peaks.

### 2.2 Hysteresis VOX Best Practices
- **`vox_open_db`**: Set **8–12 dB above room/squelch noise floor** (e.g., `-48 dB` floor → `-34 dB` open).
- **`vox_close_db`**: Set **6–8 dB below open threshold** (e.g., `-42 dB`) for clean hysteresis.
- **`vox_attack_ms`**: `40–80 ms` rejects short clicks; **`vox_hang_ms`**: `500–800 ms` prevents choppy gaps between words.

---

## 3. External Radio Gateway Wiring & Polarity Reference

![External Radio Gateway Wiring](../assets/radio-wiring-guide.en.svg)

| Board | `SQL1` Default Polarity | `SQL2` Default Polarity | `PTT_OUT` / `PTT2_OUT` | Live Override |
|---|---|---|---|---|
| **`bh4tdv` (3188)** | Active-High (`1`) | Active-Low (`0`, pull-up) | `IO8` drives opto/FET | Web `/audio` |
| **`bh4tdv_2900w`** | **Active-Low (`0`)** | **Active-Low (`0`)** | `PTT1=IO39`, `PTT2=IO38` (independent polarity & output select) | Web `/audio` |
| **`gezipai`** | Handheld PTT (`IO18`) | — | `IO14` asserts during inbound voice | Automatic |
| **`gezipai_4g`** | Handheld PTT (`IO2`) | — | 3.5 mm headphone detect (`IO16`) auto-mutes speaker PA (`IO46`) | Automatic |

### RF Immunity Tips
- Use **600Ω:600Ω audio isolation transformers** + 0.1 µF DC-blocking capacitors to eliminate ground-loop hum;
- Add **Type-43 ferrite chokes** on audio/USB leads when keying high-power VHF/UHF transmitters nearby;
- For `bh4tdv_rf` with the built-in SR-110U transceiver, configure frequencies/tones directly in `/radio` (see [bh4tdv-rf.md](../../bh4tdv-rf.md)).

---
[← Ch. 4: NRL / DMR / FMO Modes](04-comm-modes.md) | [Manual Index](README.md) | [Ch. 6: APRS, Signaling, Media & ESP-NOW →](06-aprs-signaling-media.md)
