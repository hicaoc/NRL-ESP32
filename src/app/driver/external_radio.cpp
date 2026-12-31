#include "external_radio.h"

#include "board_pins.h"
#include "audio_passthrough.h"
#include "es7210.h"
#include "vox.h"
#include "es8311.h"
#include "es8389.h"
#include "status_io.h"
#include "../../lib/nrl_audio_config.h"
#include "../../lib/nrl_bt_hfp.h"
#include "../../services/config_notify.h"
#include "../../services/server_list_store.h"
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
#include "aec/aec_processor.h"
#endif

#ifdef ENABLE_OPENCV
#include "../opencv/Arduino.hpp"
#endif

#include <driver/gpio.h>
#include <esp_log.h>
#include <esp_rom_crc.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include <freertos/semphr.h>
#include <nvs.h>
#include <nvs_flash.h>

#include <atomic>
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static const char *TAG = "IO";

namespace {

portMUX_TYPE s_wifi_profile_lock = portMUX_INITIALIZER_UNLOCKED;
StaticSemaphore_t s_persist_mutex_buf;
SemaphoreHandle_t s_persist_mutex = nullptr;

static SemaphoreHandle_t ensurePersistMutex(void)
{
    if (s_persist_mutex == nullptr) {
        s_persist_mutex = xSemaphoreCreateRecursiveMutexStatic(&s_persist_mutex_buf);
    }
    return s_persist_mutex;
}

constexpr const char *kConfigNvsNamespace = "device_config";
constexpr const char *kConfigNvsKey = "config";
// Separate NVS key (NOT part of the versioned config blob) so toggling debug
// logging never perturbs the blob layout/legacy loader.
constexpr const char *kDebugLogNvsKey = "debug_log";
constexpr uint32_t kConfigMagic = 0x58455655U;
constexpr uint8_t kConfigVersion = 10U;
constexpr uint8_t kLegacyConfigVersion1 = 1U;
constexpr uint8_t kLegacyConfigVersion2 = 2U;
constexpr uint8_t kLegacyConfigVersion3 = 3U;
constexpr uint8_t kLegacyConfigVersion4 = 4U;
constexpr uint8_t kLegacyConfigVersion5 = 5U;
constexpr uint8_t kLegacyConfigVersion6 = 6U;
constexpr uint8_t kLegacyConfigVersion7 = 7U;
constexpr uint8_t kLegacyConfigVersion8 = 8U;
constexpr uint8_t kLegacyConfigVersion9 = 9U;
constexpr uint8_t kMinChannel = 0U;
constexpr uint8_t kMaxChannel = 7U;
// ES8311 REG17 ADC_VOLUME covers full 0..255 (-95.5 dB .. +32.0 dB, 0xBF = 0 dB).
//
// ES8311 REG16 ADC_SCALE: at ADC_OSR=0x10 (our 16 kHz clock table), the
// datasheet (Rev 16.0 p.22) recommends ADC_SCALE=4 (+24 dB, REG16=0x24) as
// unity-gain compensation for the CIC decimator.
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311 && !NRL_HAS_ES7210
#define NRL_ES8311_MIC_ADC 1
#else
#define NRL_ES8311_MIC_ADC 0
#endif
#if NRL_BOARD == NRL_BOARD_BH4TDV || NRL_BOARD == NRL_BOARD_BH4TDV_2900W
constexpr uint8_t kDefaultMicVolume = 0xBFU; // 191 = 0.0 dB unity digital gain
constexpr uint8_t kDefaultLineOutVolume = 0xBFU; // 191 = 0 dB unity DAC gain
// Radio line-level input: radios drive the speaker/line output hot enough
// that a high PGA clips the ADC (peak=32768), and the clipped/erratic level
// then chatters the VOX uplink gate. Keep the analog PGA low (+6 dB) and let
// ADC_SCALE=4 stay as the unity CIC compensation (REG16=0x24).
constexpr uint8_t kDefaultAdcPgaGain = 2U;
constexpr uint8_t kDefaultAdcScale = 4U;
#elif NRL_ES8311_MIC_ADC
constexpr uint8_t kDefaultMicVolume = 0xBFU; // 191 = 0.0 dB unity digital gain
// REG32 DAC volume: 0xBF == 0 dB (unity digital gain). The FM8002E BTL power
// amp then adds ~6 dB (typical Rf/Ri = 20k/20k in the BI4UMD / BH4TDV-RF
// schematic) for a loud-but-headroomed speaker level.
constexpr uint8_t kDefaultLineOutVolume = 0xBFU;
// Onboard analog MEMS/electret mic: +24 dB PGA + ADC_SCALE=4 (unity for
// ADC_OSR=0x10) gives strong sensitivity without the +48 dB pre-ALC digital
// clipping seen with PGA=10/SCALE=7.
constexpr uint8_t kDefaultAdcPgaGain = 8U;
constexpr uint8_t kDefaultAdcScale = 4U;
#else
constexpr uint8_t kDefaultMicVolume = 0xFFU;
constexpr uint8_t kDefaultLineOutVolume = 0xBFU;
constexpr uint8_t kDefaultAdcPgaGain = 4U;
constexpr uint8_t kDefaultAdcScale = 4U;
#endif
constexpr uint16_t kDefaultMicPcmGainMilli = 1000U;
constexpr uint16_t kMinMicPcmGainMilli = 100U;
constexpr uint16_t kMaxMicPcmGainMilli = 5000U;
constexpr uint8_t kPersistedHpDriveOff = 1U;
constexpr uint8_t kPersistedHpDriveOn = 2U;
constexpr uint8_t kPersistedFlagOff = 1U;
constexpr uint8_t kPersistedFlagOn = 2U;
constexpr uint8_t kPersistedAecRefNetwork = 1U;
constexpr uint8_t kPersistedAecRefMic = 2U;
// Fast DRC attack/release so transient speech peaks get compressed before the
// FM8002E output stage clips. Mirrors the ADC-side ALC winsize.
constexpr uint8_t kDefaultDrcWinsize = 2U;
// Target peak -7.8 dBFS: 8 dB headroom below 0 dBFS so full-scale network
// frames never clip the FM8002E BTL output.
constexpr uint8_t kDefaultDrcMaxlevel = 12U;
// Target floor -16.1 dBFS: DRC lifts quiet packets back up to this level so
// nothing arrives so quiet the user can't hear it.
constexpr uint8_t kDefaultDrcMinlevel = 4U;
// Soft volume ramp: 0.25 dB / 32 LRCK ~= 2 ms at 16 kHz -- kills the zipper
// noise that used to happen when the user tapped AT+VOLUME.
constexpr uint8_t kDefaultDacRamprate = 4U;
constexpr uint32_t kDacEqCoefficientMask = 0x3FFFFFFFUL;
constexpr uint32_t kAdcEqCoefficientMask = 0x3FFFFFFFUL;
constexpr uint32_t kDefaultSciBaud = 9600U;
constexpr uint8_t kDefaultSciDataBits = 8U;
constexpr char kDefaultSciParity = 'N';
constexpr uint8_t kDefaultSciStopBits = 1U;
constexpr uint16_t kDefaultPttTimeoutS = 300U;  // 5 minutes
constexpr uint16_t kMinPttTimeoutS = 5U;
constexpr uint16_t kMaxPttTimeoutS = 3600U;
constexpr uint16_t kDefaultBatteryCalMilli = 1000U;  // 1.000x: no correction
constexpr uint16_t kMinBatteryCalMilli = 500U;       // 0.5x
constexpr uint16_t kMaxBatteryCalMilli = 2000U;      // 2.0x
constexpr uint16_t kDefaultVoicePayloadBytes = 160U; // 20 ms G.711 A-law
constexpr uint16_t kMinVoicePayloadBytes = 160U;
constexpr uint16_t kMaxVoicePayloadBytes = 500U;
constexpr uint16_t kDefaultTailSuppressMs = 0U;       // disabled
constexpr uint16_t kMaxTailSuppressMs = 5000U;

constexpr int kMinVoxOpenDb = -80;
constexpr int kMaxVoxOpenDb = -10;
constexpr int kMinVoxCloseDb = -90;
constexpr int kMaxVoxCloseDb = -15;
constexpr int kDefaultVoxOpenDb = -40;
constexpr int kDefaultVoxCloseDb = -48;
constexpr uint16_t kDefaultVoxAttackMs = 30U;
constexpr uint16_t kMaxVoxAttackMs = 500U;
constexpr uint16_t kDefaultVoxHangMs = 600U;
constexpr uint16_t kMinVoxHangMs = 100U;
constexpr uint16_t kMaxVoxHangMs = 3000U;

struct PersistedExternalRadioConfig {
    uint32_t magic;
    uint8_t version;
    uint8_t channel;
    uint16_t server_port;
    uint16_t local_port;
    uint8_t callsign_ssid;
    uint8_t device_mode;
    uint8_t mic_volume;
    uint8_t line_out_volume;
    char wifi_ssid[33];
    char wifi_password[65];
    char server_host[65];
    char callsign[7];
    uint8_t reserved[8];
    uint8_t drc_enabled;
    uint8_t drc_winsize;
    uint8_t drc_maxlevel;
    uint8_t drc_minlevel;
    uint8_t dac_ramprate;
    uint8_t dac_eq_bypass;
    uint8_t reserved2[6];
    uint32_t daceq_b0;
    uint32_t daceq_b1;
    uint32_t daceq_a1;
    uint32_t wifi_ip;
    uint32_t wifi_netmask;
    uint32_t wifi_gateway;
    uint32_t wifi_dns;
    uint8_t wifi_dhcp_enabled;
    uint8_t reserved3[7];
    uint8_t adc_reg14;
    uint8_t adc_reg15;
    uint8_t adc_reg16;
    uint8_t adc_reg18;
    uint8_t adc_reg19;
    uint8_t adc_reg1a;
    uint8_t adc_reg1b;
    uint8_t adc_reg1c;
    uint32_t adceq_b0;
    uint32_t adceq_a1;
    uint32_t adceq_a2;
    uint32_t adceq_b1;
    uint32_t adceq_b2;
    uint8_t reserved4[4];
    ExternalWifiProfile wifi_extra[EXTERNAL_RADIO_MAX_WIFI_PROFILES - 1U];
    // Software VOX extension, appended without a config version bump. Blobs
    // written before these fields existed are kPersistedVoxExtensionBytes
    // shorter; loadPersistedConfig() accepts both sizes and substitutes the
    // defaults when the extension is absent.
    uint8_t vox_enabled;
    int8_t vox_open_db;
    int8_t vox_close_db;
    uint16_t vox_attack_ms;
    uint16_t vox_hang_ms;
    // Repurposed from the unused vox_reserved byte to avoid changing the NVS
    // blob size or breaking historical migrations. Older blobs wrote 0 here,
    // which reads as default OFF under kPersistedFlagOff=1 / kPersistedFlagOn=2.
    uint8_t speaker_hpf_enabled;
    // Squelch-polarity extension, appended after the VOX extension without a
    // config version bump. bit0 = sql1_active_level, bit1 = sql2_active_level.
    // Blobs written before this byte existed are one byte shorter and load
    // with the board's NRL_SQLx_ACTIVE_LEVEL defaults.
    uint8_t sql_active_levels;
    // Second-PTT polarity extension. Older blobs omit this byte and load the
    // board default (active HIGH).
    uint8_t ptt2_active_level;
    // PTT output-port selection extension. Older blobs omit this byte and
    // load EXTERNAL_RADIO_PTT_OUTPUT_BOTH, preserving the pre-selector
    // behaviour where both ports key together.
    uint8_t ptt_output_select;
    uint32_t crc32;
} __attribute__((packed));

static_assert(sizeof(PersistedExternalRadioConfig) <= 1024U,
              "device configuration must remain a small NVS blob");

// Historical layout sizes: the VOX extension is 8 bytes (vox_enabled ..
// vox_reserved), followed by one-byte SQL and second-PTT extensions.
constexpr size_t kPersistedVoxExtensionBytes = 8U;
constexpr size_t kPersistedSqlExtensionBytes = 1U;
constexpr size_t kPersistedPtt2ExtensionBytes = 1U;
constexpr size_t kPersistedPttSelectExtensionBytes = 1U;
static_assert(offsetof(PersistedExternalRadioConfig, sql_active_levels) -
                  offsetof(PersistedExternalRadioConfig, vox_enabled) ==
                  kPersistedVoxExtensionBytes,
              "VOX extension layout changed");

ExternalRadioConfig s_config = {};
bool s_loaded = false;
// Master switch for chatty INFO-level logging (serial/console). Persisted
// under kDebugLogNvsKey; OFF drops the global level to WARN so the audio
// bridge and FMO/NRL chatter stops flooding the UART on headless boards.
bool s_debug_log_enabled = true;

static void applyDebugLogLevel()
{
    esp_log_level_set("*", s_debug_log_enabled ? ESP_LOG_INFO : ESP_LOG_WARN);
}
#if NRL_BOARD == NRL_BOARD_BH4TDV
uint8_t s_last_channel_encoded = 0xFFu;
#endif

static uint8_t defaultAecReferenceSource(void)
{
#if NRL_HAS_ES7210
    return EXTERNAL_RADIO_AEC_REF_MIC;
#else
    return EXTERNAL_RADIO_AEC_REF_NETWORK;
#endif
}

static uint8_t normalizeAecReferenceSource(const uint8_t source)
{
#if NRL_HAS_ES7210
    if (source == EXTERNAL_RADIO_AEC_REF_MIC) {
        return EXTERNAL_RADIO_AEC_REF_MIC;
    }
#endif
    return EXTERNAL_RADIO_AEC_REF_NETWORK;
}

static void copyBounded(char *dst, const size_t dst_size, const char *src)
{
    if (dst == nullptr || dst_size == 0U) {
        return;
    }

    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }

    // snprintf, not strncpy: always NUL-terminates and keeps gcc's -O2
    // stringop-truncation analysis quiet about the intentional truncation.
    snprintf(dst, dst_size, "%s", src);
}

static void trimTrailingWhitespace(char *text)
{
    if (text == nullptr) {
        return;
    }

    size_t len = strlen(text);
    while (len > 0U) {
        const char ch = text[len - 1U];
        if (ch != '\r' && ch != '\n' && ch != ' ' && ch != '\t') {
            break;
        }
        text[--len] = '\0';
    }
}

static bool isPrintableAscii(const char ch)
{
    const unsigned char value = static_cast<unsigned char>(ch);
    return value >= 32U && value <= 126U;
}

static void sanitizeString(char *text)
{
    if (text == nullptr) {
        return;
    }

    trimTrailingWhitespace(text);
    for (size_t i = 0; text[i] != '\0'; ++i) {
        if (!isPrintableAscii(text[i])) {
            text[i] = '_';
        }
    }
}

// Wi-Fi SSIDs and passphrases can legitimately contain UTF-8 bytes (e.g.
// Chinese AP names or iOS smart apostrophes) and spaces. Only strip ASCII
// control characters instead of clobbering non-ASCII bytes into '_'.
static void sanitizeWifiString(char *text)
{
    if (text == nullptr) {
        return;
    }

    size_t out = 0U;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const unsigned char value = static_cast<unsigned char>(text[i]);
        if (value < 32U || value == 127U) {
            continue;
        }
        text[out++] = text[i];
    }
    text[out] = '\0';
}

static void sanitizeCallsign(char *callsign)
{
    if (callsign == nullptr) {
        return;
    }

    sanitizeString(callsign);

    char compact[7] = {};
    size_t out = 0U;
    for (size_t i = 0; callsign[i] != '\0' && out < 6U; ++i) {
        const unsigned char ch = static_cast<unsigned char>(callsign[i]);
        if (isspace(ch)) {
            continue;
        }
        compact[out++] = static_cast<char>(toupper(ch));
    }
    compact[out] = '\0';
    copyBounded(callsign, 7U, compact);

    if (callsign[0] == '\0') {
        copyBounded(callsign, 7U, NRL_AUDIO_CALLSIGN);
    }
}

// Validates a raw callsign input BEFORE any normalization (trim / uppercase /
// truncation). Rules: base 4-6 letters or digits (lowercase is accepted and
// auto-uppercased on store), at least one digit, optional numeric "-N" SSID
// suffix. Anything else (e.g. the 7-char "BII1LUI") is rejected at save time
// instead of being silently truncated. `why` receives a static bilingual
// reason string on failure.
static bool validateCallsign(const char *raw, const char **why)
{
    *why = nullptr;
    if (raw == nullptr) {
        *why = "呼号不能为空 / callsign required";
        return false;
    }

    char text[24] = {};
    copyBounded(text, sizeof(text), raw);
    trimTrailingWhitespace(text);
    size_t start = 0U;
    while (text[start] == ' ' || text[start] == '\t') {
        ++start;
    }
    if (start > 0U) {
        memmove(text, text + start, strlen(text + start) + 1U);
    }

    // Optional numeric SSID suffix "-N" (the suffix itself is stored via
    // EXTERNAL_RADIO_SetCallsignSsid; here it only needs to be well-formed).
    size_t base_len = strlen(text);
    const char *dash = strchr(text, '-');
    if (dash != nullptr) {
        base_len = static_cast<size_t>(dash - text);
        const size_t suffix_len = strlen(dash + 1);
        if (suffix_len == 0U || suffix_len > 2U) {
            *why = "SSID 后缀须为 1-2 位数字 / SSID suffix must be 1-2 digits";
            return false;
        }
        for (size_t i = 0U; i < suffix_len; ++i) {
            if (!isdigit(static_cast<unsigned char>(dash[1U + i]))) {
                *why = "SSID 后缀须为 1-2 位数字 / SSID suffix must be 1-2 digits";
                return false;
            }
        }
    }
    if (base_len < 4U || base_len > 6U) {
        *why = "呼号须为 4-6 位 / callsign must be 4-6 characters";
        return false;
    }
    bool has_digit = false;
    for (size_t i = 0U; i < base_len; ++i) {
        const unsigned char ch = static_cast<unsigned char>(text[i]);
        if (!isalnum(ch)) {
            *why = "呼号只能包含字母和数字 / only letters and digits allowed";
            return false;
        }
        if (isdigit(ch)) {
            has_digit = true;
        }
    }
    if (!has_digit) {
        *why = "呼号至少包含一位数字 / callsign needs at least one digit";
        return false;
    }
    return true;
}

static uint8_t clampChannel(const uint8_t channel)
{
    if (channel < kMinChannel) {
        return kMinChannel;
    }
    if (channel > kMaxChannel) {
        return kMaxChannel;
    }
    return channel;
}

static char normalizeParity(const char parity)
{
    const char upper = static_cast<char>(toupper(static_cast<unsigned char>(parity)));
    if (upper == 'N' || upper == 'E' || upper == 'O') {
        return upper;
    }
    return '\0';
}

static bool isValidSciConfig(const uint32_t baud,
                             const uint8_t data_bits,
                             const char parity,
                             const uint8_t stop_bits)
{
    return baud >= 300U &&
           baud <= 921600U &&
           data_bits >= 5U &&
           data_bits <= 8U &&
           normalizeParity(parity) != '\0' &&
           (stop_bits == 1U || stop_bits == 2U);
}

static void applyDefaultSciConfig(void)
{
    s_config.sci.baud = kDefaultSciBaud;
    s_config.sci.data_bits = kDefaultSciDataBits;
    s_config.sci.parity = kDefaultSciParity;
    s_config.sci.stop_bits = kDefaultSciStopBits;
}

static void applyDefaultDrcConfig(void)
{
    // Keep DAC-side DRC off by default so AT+VOLUME remains a linear control
    // the user can reason about. The speaker link is:
    //   ES8311 DAC -> FM8002E BTL (+6 dB typical) -> 8 ohm speaker
    // At REG32 = 0 dB (the new default line_out_volume below), a 0 dBFS
    // network frame drives ES8311 at ~0.9 Vrms diff -> FM8002E output at
    // ~1.8 Vrms -> 0.4 W into 8 ohm, safely under the FM8002E 1.1 W (THD<1%)
    // power limit at VDD=5V. No peak limiting is therefore required for
    // normal use.
    //
    // The winsize/levels below are tuned for if/when the user flips DRC on
    // via the audio portal: symmetric behaviour with the ADC ALC (same
    // -7.8 dBFS peak ceiling, -16.1 dBFS floor, fast response).
    //
    // dac_ramprate is always-on regardless of DRC: it soft-steps REG32
    // volume changes and removes the zipper pop noise that used to come
    // from AT+VOLUME taps or startup unmute.
    s_config.drc_enabled = false;
    s_config.drc_winsize = kDefaultDrcWinsize;
    s_config.drc_maxlevel = kDefaultDrcMaxlevel;
    s_config.drc_minlevel = kDefaultDrcMinlevel;
    s_config.dac_ramprate = kDefaultDacRamprate;
    s_config.dac_eq_bypass = true;
    s_config.daceq_b0 = 0U;
    s_config.daceq_b1 = 0U;
    s_config.daceq_a1 = 0U;
}

static uint8_t adcReg14(void)
{
    return static_cast<uint8_t>((s_config.adc_dmic_enabled ? 0x40U : 0x00U) |
                                (s_config.adc_linsel ? 0x10U : 0x00U) |
                                (s_config.adc_pga_gain & 0x0FU));
}

static uint8_t adcReg15(void)
{
    return static_cast<uint8_t>(((s_config.adc_ramprate & 0x0FU) << 4) |
                                (s_config.adc_dmic_sense ? 0x01U : 0x00U));
}

static uint8_t adcReg16(void)
{
    return static_cast<uint8_t>((s_config.adc_sync ? 0x20U : 0x00U) |
                                (s_config.adc_inv ? 0x10U : 0x00U) |
                                (s_config.adc_ramclr ? 0x08U : 0x00U) |
                                (s_config.adc_scale & 0x07U));
}

static uint8_t adcReg18(void)
{
    return static_cast<uint8_t>((s_config.alc_enabled ? 0x80U : 0x00U) |
                                (s_config.adc_automute_enabled ? 0x40U : 0x00U) |
                                (s_config.alc_winsize & 0x0FU));
}

static uint8_t adcReg19(void)
{
    return static_cast<uint8_t>(((s_config.alc_maxlevel & 0x0FU) << 4) |
                                (s_config.alc_minlevel & 0x0FU));
}

static uint8_t adcReg1a(void)
{
    return static_cast<uint8_t>(((s_config.adc_automute_winsize & 0x0FU) << 4) |
                                (s_config.adc_automute_noise_gate & 0x0FU));
}

static uint8_t adcReg1b(void)
{
    return static_cast<uint8_t>(((s_config.adc_automute_volume & 0x07U) << 5) |
                                (s_config.adc_hpfs1 & 0x1FU));
}

static uint8_t adcReg1c(void)
{
    return static_cast<uint8_t>((s_config.adc_eq_bypass ? 0x40U : 0x00U) |
                                (s_config.adc_hpf ? 0x20U : 0x00U) |
                                (s_config.adc_hpfs2 & 0x1FU));
}

static void applyDefaultAdcConfig(void)
{
    s_config.adc_dmic_enabled = false;
    s_config.adc_linsel = true;
    s_config.adc_pga_gain = kDefaultAdcPgaGain;
    s_config.adc_ramprate = 4U;
    s_config.adc_dmic_sense = false;
    s_config.adc_sync = true;
    s_config.adc_inv = false;
    s_config.adc_ramclr = false;
    s_config.adc_scale = kDefaultAdcScale;
    // ALC off by default (mirroring DAC DRC): with ALC_EN=1, ES8311 REG17
    // becomes ALC MAXGAIN instead of a linear volume control, so the mic_volume
    // slider appears unresponsive once input exceeds ALC_MINLEVEL. ALC remains
    // available in Expert Mode.
    s_config.alc_enabled = false;
    s_config.adc_automute_enabled = false;
    s_config.alc_winsize = 2U;        // 0.25 dB / 8 LRCK (~0.5 ms @ 16 kHz)
    s_config.alc_maxlevel = 12U;       // target peak -7.8 dBFS (8 dB headroom)
    s_config.alc_minlevel = 4U;        // target floor -16.1 dBFS
    s_config.adc_automute_winsize = 0U;
    s_config.adc_automute_noise_gate = 0U;
    s_config.adc_automute_volume = 0U;
    s_config.adc_hpfs1 = 10U;
    s_config.adc_eq_bypass = true;
    // Enable the codec-side dynamic HPF (DC blocker). Was disabled, which let
    // mic DC offset eat into the ALC headroom.
    s_config.adc_hpf = true;
    s_config.adc_hpfs2 = 10U;
    s_config.adceq_b0 = 0U;
    s_config.adceq_a1 = 0U;
    s_config.adceq_a2 = 0U;
    s_config.adceq_b1 = 0U;
    s_config.adceq_b2 = 0U;
}

static void applyDefaultAudioConfig(void)
{
    s_config.mic_volume = kDefaultMicVolume;
    s_config.mic_pcm_gain_milli = kDefaultMicPcmGainMilli;
    s_config.line_out_volume = kDefaultLineOutVolume;
    s_config.hp_drive_enabled = false;
    applyDefaultDrcConfig();
    applyDefaultAdcConfig();
    s_config.aec_enabled = false;
    s_config.aec_reference_source = defaultAecReferenceSource();
    s_config.ai_noise_enabled = false;
    s_config.mic_hpf_enabled = true;
    s_config.speaker_hpf_enabled = false;
    s_config.voice_mix_enabled = false;
    s_config.bt_enabled = false;
    s_config.wifi_enabled = true;
    s_config.vox_enabled = false;
    s_config.vox_open_db = kDefaultVoxOpenDb;
    s_config.vox_close_db = kDefaultVoxCloseDb;
    s_config.vox_attack_ms = kDefaultVoxAttackMs;
    s_config.vox_hang_ms = kDefaultVoxHangMs;
    s_config.sql1_active_level = NRL_SQL1_ACTIVE_LEVEL;
    s_config.sql2_active_level = NRL_SQL2_ACTIVE_LEVEL;
    s_config.ptt2_active_level = NRL_PTT2_ACTIVE_LEVEL;
    s_config.ptt_output_select = EXTERNAL_RADIO_PTT_OUTPUT_1;
}

static void loadAdcRegisters(const uint8_t reg14,
                             const uint8_t reg15,
                             const uint8_t reg16,
                             const uint8_t reg18,
                             const uint8_t reg19,
                             const uint8_t reg1a,
                             const uint8_t reg1b,
                             const uint8_t reg1c)
{
    s_config.adc_dmic_enabled = (reg14 & 0x40U) != 0U;
    s_config.adc_linsel = (reg14 & 0x10U) != 0U;
    s_config.adc_pga_gain = reg14 & 0x0FU;
    s_config.adc_ramprate = (reg15 >> 4) & 0x0FU;
    s_config.adc_dmic_sense = (reg15 & 0x01U) != 0U;
    s_config.adc_sync = (reg16 & 0x20U) != 0U;
    s_config.adc_inv = (reg16 & 0x10U) != 0U;
    s_config.adc_ramclr = (reg16 & 0x08U) != 0U;
    s_config.adc_scale = reg16 & 0x07U;
    s_config.alc_enabled = (reg18 & 0x80U) != 0U;
    s_config.adc_automute_enabled = (reg18 & 0x40U) != 0U;
    s_config.alc_winsize = reg18 & 0x0FU;
    s_config.alc_maxlevel = (reg19 >> 4) & 0x0FU;
    s_config.alc_minlevel = reg19 & 0x0FU;
    s_config.adc_automute_winsize = (reg1a >> 4) & 0x0FU;
    s_config.adc_automute_noise_gate = reg1a & 0x0FU;
    s_config.adc_automute_volume = (reg1b >> 5) & 0x07U;
    s_config.adc_hpfs1 = reg1b & 0x1FU;
    s_config.adc_eq_bypass = (reg1c & 0x40U) != 0U;
    s_config.adc_hpf = (reg1c & 0x20U) != 0U;
    s_config.adc_hpfs2 = reg1c & 0x1FU;
}

static void applyAudioConfigToCodec(void)
{
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
    ES8311_ApplyAudioConfig(s_config.mic_volume,
                            s_config.line_out_volume,
                            s_config.hp_drive_enabled,
                            s_config.drc_enabled,
                            s_config.drc_winsize,
                            s_config.drc_maxlevel,
                            s_config.drc_minlevel,
                            s_config.dac_ramprate,
                            s_config.dac_eq_bypass,
                            s_config.daceq_b0,
                            s_config.daceq_b1,
                            s_config.daceq_a1,
                            s_config.adc_dmic_enabled,
                            s_config.adc_linsel,
                            s_config.adc_pga_gain,
                            s_config.adc_ramprate,
                            s_config.adc_dmic_sense,
                            s_config.adc_sync,
                            s_config.adc_inv,
                            s_config.adc_ramclr,
                            s_config.adc_scale,
                            s_config.alc_enabled,
                            s_config.adc_automute_enabled,
                            s_config.alc_winsize,
                            s_config.alc_maxlevel,
                            s_config.alc_minlevel,
                            s_config.adc_automute_winsize,
                            s_config.adc_automute_noise_gate,
                            s_config.adc_automute_volume,
                            s_config.adc_hpfs1,
                            s_config.adc_eq_bypass,
                            s_config.adc_hpf,
                            s_config.adc_hpfs2,
                            s_config.adceq_b0,
                            s_config.adceq_a1,
                            s_config.adceq_a2,
                            s_config.adceq_b1,
                            s_config.adceq_b2);
#endif
#if defined(NRL_AUDIO_CODEC_ES8389) && NRL_AUDIO_CODEC_ES8389
    ES8389_SetOutputVolume(s_config.line_out_volume);
    ES8389_SetInputGain(s_config.mic_volume);
#endif
    ES7210_SetMicVolume(s_config.mic_volume);
    // The mic HPF is a pure-software filter (no I2C registers involved), so
    // it is pushed to the codec driver separately from ES8311_ApplyAudioConfig.
    AUDIO_SetMicHpfEnabled(s_config.mic_hpf_enabled);
    AUDIO_SetSpeakerHpfEnabled(s_config.speaker_hpf_enabled);
    AUDIO_SetMicPcmGain(s_config.mic_pcm_gain_milli);
}

// Drives the BH4TDV radio's channel-select GPIOs. 格子派 has no channel-
// select hardware, so this is compiled out there (40/39/38 are its I2S/I2C).
static void applyChannelOutputs(void)
{
#if NRL_BOARD == NRL_BOARD_BH4TDV
    const uint8_t encoded = clampChannel(s_config.channel);
    gpio_set_level((gpio_num_t)NRL_PIN_CHANNEL_BIT0, (encoded & 0x01U) ? 1 : 0);
    gpio_set_level((gpio_num_t)NRL_PIN_CHANNEL_BIT1, (encoded & 0x02U) ? 1 : 0);
    gpio_set_level((gpio_num_t)NRL_PIN_CHANNEL_BIT2, (encoded & 0x04U) ? 1 : 0);

    if (encoded != s_last_channel_encoded) {
        ESP_LOGI(TAG, "channel=%u bits ch0=%u ch1=%u ch2=%u",
                 static_cast<unsigned>(s_config.channel),
                 static_cast<unsigned>((encoded & 0x01U) ? 1u : 0u),
                 static_cast<unsigned>((encoded & 0x02U) ? 1u : 0u),
                 static_cast<unsigned>((encoded & 0x04U) ? 1u : 0u));
        s_last_channel_encoded = encoded;
    }
#endif
}

static void applyDefaults(void)
{
    memset(&s_config, 0, sizeof(s_config));
    s_config.channel = 0U;
    s_config.server_port = static_cast<uint16_t>(NRL_AUDIO_SERVER_PORT);
    s_config.local_port = s_config.server_port;
    s_config.callsign_ssid = static_cast<uint8_t>(NRL_AUDIO_CALLSIGN_SSID);
    s_config.device_mode = static_cast<uint8_t>(NRL_AUDIO_DEVICE_MODE);
    applyDefaultAudioConfig();
    applyDefaultSciConfig();
    s_config.wifi_ssid[0] = '\0';
    s_config.wifi_password[0] = '\0';
    s_config.wifi_ip = 0U;
    s_config.wifi_netmask = 0U;
    s_config.wifi_gateway = 0U;
    s_config.wifi_dns = 0U;
    s_config.wifi_dhcp_enabled = true;
    s_config.ptt_timeout_s = kDefaultPttTimeoutS;
    s_config.battery_cal_milli = kDefaultBatteryCalMilli;
    s_config.voice_payload_bytes = kDefaultVoicePayloadBytes;
    s_config.tail_suppress_ms = kDefaultTailSuppressMs;
    copyBounded(s_config.server_host, sizeof(s_config.server_host), NRL_AUDIO_SERVER_HOST);
    copyBounded(s_config.callsign, sizeof(s_config.callsign), NRL_AUDIO_CALLSIGN);
    sanitizeCallsign(s_config.callsign);
}

static void applyNetworkDefaults(void)
{
    memset(s_config.wifi_profiles, 0, sizeof(s_config.wifi_profiles));
    s_config.wifi_ssid[0] = '\0';
    s_config.wifi_password[0] = '\0';
    s_config.wifi_ip = 0U;
    s_config.wifi_netmask = 0U;
    s_config.wifi_gateway = 0U;
    s_config.wifi_dns = 0U;
    s_config.wifi_dhcp_enabled = true;
    copyBounded(s_config.server_host, sizeof(s_config.server_host), NRL_AUDIO_SERVER_HOST);
    s_config.server_port = static_cast<uint16_t>(NRL_AUDIO_SERVER_PORT);
    s_config.local_port = s_config.server_port;
}

static void normalizeConfig(void)
{
    s_config.channel = clampChannel(s_config.channel);
    sanitizeWifiString(s_config.wifi_ssid);
    sanitizeWifiString(s_config.wifi_password);
    for (size_t i = 0; i < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
        sanitizeWifiString(s_config.wifi_profiles[i].ssid);
        sanitizeWifiString(s_config.wifi_profiles[i].password);
    }
    // Keep entry 0 as the legacy primary credentials, then compact and
    // de-duplicate the remaining profiles while preserving priority order.
    portENTER_CRITICAL(&s_wifi_profile_lock);
    copyBounded(s_config.wifi_profiles[0].ssid,
                sizeof(s_config.wifi_profiles[0].ssid), s_config.wifi_ssid);
    copyBounded(s_config.wifi_profiles[0].password,
                sizeof(s_config.wifi_profiles[0].password), s_config.wifi_password);
    ExternalWifiProfile compact[EXTERNAL_RADIO_MAX_WIFI_PROFILES] = {};
    size_t used = 0U;
    for (size_t i = 0; i < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
        const ExternalWifiProfile &candidate = s_config.wifi_profiles[i];
        if (candidate.ssid[0] == '\0') continue;
        bool duplicate = false;
        for (size_t j = 0; j < used; ++j) {
            if (strcmp(compact[j].ssid, candidate.ssid) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) compact[used++] = candidate;
    }
    memcpy(s_config.wifi_profiles, compact, sizeof(compact));
    if (used > 0U) {
        copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid), compact[0].ssid);
        copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password), compact[0].password);
    } else {
        s_config.wifi_ssid[0] = '\0';
        s_config.wifi_password[0] = '\0';
    }
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    sanitizeString(s_config.server_host);
    sanitizeCallsign(s_config.callsign);
    s_config.device_mode = static_cast<uint8_t>(NRL_AUDIO_DEVICE_MODE);

    if (s_config.server_port == 0U) {
        s_config.server_port = static_cast<uint16_t>(NRL_AUDIO_SERVER_PORT);
    }
    if (s_config.local_port == 0U) {
        s_config.local_port = s_config.server_port;
    }
    s_config.sci.parity = normalizeParity(s_config.sci.parity);
    if (!isValidSciConfig(s_config.sci.baud,
                          s_config.sci.data_bits,
                          s_config.sci.parity,
                          s_config.sci.stop_bits)) {
        applyDefaultSciConfig();
    }
    s_config.drc_winsize &= 0x0FU;
    s_config.drc_maxlevel &= 0x0FU;
    s_config.drc_minlevel &= 0x0FU;
    s_config.dac_ramprate &= 0x0FU;
    s_config.daceq_b0 &= kDacEqCoefficientMask;
    s_config.daceq_b1 &= kDacEqCoefficientMask;
    s_config.daceq_a1 &= kDacEqCoefficientMask;
    if (s_config.adc_pga_gain > 10U) {
        s_config.adc_pga_gain = 10U;
    }
    s_config.adc_ramprate &= 0x0FU;
    s_config.adc_scale &= 0x07U;
    s_config.alc_winsize &= 0x0FU;
    s_config.alc_maxlevel &= 0x0FU;
    s_config.alc_minlevel &= 0x0FU;
    s_config.adc_automute_winsize &= 0x0FU;
    s_config.adc_automute_noise_gate &= 0x0FU;
    s_config.adc_automute_volume &= 0x07U;
    s_config.sql1_active_level &= 0x01U;
    s_config.sql2_active_level &= 0x01U;
    s_config.ptt2_active_level &= 0x01U;
    if (s_config.ptt_output_select > EXTERNAL_RADIO_PTT_OUTPUT_BOTH) {
        s_config.ptt_output_select = EXTERNAL_RADIO_PTT_OUTPUT_1;
    }
    s_config.adc_hpfs1 &= 0x1FU;
    s_config.adc_hpfs2 &= 0x1FU;
    s_config.adceq_b0 &= kAdcEqCoefficientMask;
    s_config.adceq_a1 &= kAdcEqCoefficientMask;
    s_config.adceq_a2 &= kAdcEqCoefficientMask;
    s_config.adceq_b1 &= kAdcEqCoefficientMask;
    s_config.adceq_b2 &= kAdcEqCoefficientMask;
    if (s_config.ptt_timeout_s < kMinPttTimeoutS || s_config.ptt_timeout_s > kMaxPttTimeoutS) {
        s_config.ptt_timeout_s = kDefaultPttTimeoutS;
    }
    if (s_config.battery_cal_milli < kMinBatteryCalMilli ||
        s_config.battery_cal_milli > kMaxBatteryCalMilli) {
        s_config.battery_cal_milli = kDefaultBatteryCalMilli;
    }
    if (s_config.mic_pcm_gain_milli < kMinMicPcmGainMilli ||
        s_config.mic_pcm_gain_milli > kMaxMicPcmGainMilli) {
        s_config.mic_pcm_gain_milli = kDefaultMicPcmGainMilli;
    }
    if (s_config.voice_payload_bytes < kMinVoicePayloadBytes ||
        s_config.voice_payload_bytes > kMaxVoicePayloadBytes) {
        s_config.voice_payload_bytes = kDefaultVoicePayloadBytes;
    }
    // 0 is a valid value (suppression off), so only the upper bound is clamped.
    if (s_config.tail_suppress_ms > kMaxTailSuppressMs) {
        s_config.tail_suppress_ms = kMaxTailSuppressMs;
    }
#if !defined(NRL_ENABLE_AEC) || !NRL_ENABLE_AEC
    s_config.aec_enabled = false;
#endif
    s_config.aec_reference_source = normalizeAecReferenceSource(s_config.aec_reference_source);
    if (s_config.vox_open_db < kMinVoxOpenDb || s_config.vox_open_db > kMaxVoxOpenDb) {
        s_config.vox_open_db = kDefaultVoxOpenDb;
    }
    if (s_config.vox_close_db < kMinVoxCloseDb || s_config.vox_close_db > kMaxVoxCloseDb) {
        s_config.vox_close_db = kDefaultVoxCloseDb;
    }
    if (s_config.vox_close_db > s_config.vox_open_db - 2) {
        s_config.vox_close_db = static_cast<int8_t>(s_config.vox_open_db - 2);
    }
    if (s_config.vox_attack_ms > kMaxVoxAttackMs) {
        s_config.vox_attack_ms = kDefaultVoxAttackMs;
    }
    if (s_config.vox_hang_ms < kMinVoxHangMs || s_config.vox_hang_ms > kMaxVoxHangMs) {
        s_config.vox_hang_ms = kDefaultVoxHangMs;
    }
#if !defined(NRL_ENABLE_AUDIO_AFE) || !NRL_ENABLE_AUDIO_AFE
    s_config.ai_noise_enabled = false;
#endif
}

static bool savePersistedConfig(void);

// Deferred NVS persist for hot paths (rotary-encoder / touch volume / SSID
// sweeps). Flushed from mainLoopTask (8 KB internal stack) via
// EXTERNAL_RADIO_PollDeferredSave() rather than inside esp_timer (3.5 KB stack),
// avoiding timer stack overflow and MSPI stalls on the timer dispatcher.
static std::atomic<bool> s_deferred_save_pending{false};
static std::atomic<uint32_t> s_deferred_save_due_ms{0u};

static bool savePersistedConfigDebounced(void) {
    const uint32_t due = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL) + 2000u;
    s_deferred_save_due_ms.store(due, std::memory_order_relaxed);
    s_deferred_save_pending.store(true, std::memory_order_release);
    CONFIG_NOTIFY_Bump();
    return true;
}

static bool loadPersistedConfig(void)
{
    PersistedExternalRadioConfig persisted = {};
    nvs_handle_t nvs = 0;
    if (nvs_open(kConfigNvsNamespace, NVS_READONLY, &nvs) != ESP_OK)
        return false;
    size_t size = sizeof(persisted);
    const esp_err_t read_error = nvs_get_blob(
        nvs, kConfigNvsKey, &persisted, &size);
    nvs_close(nvs);
    // The trailing CRC sits at size-4 in every layout. Missing extensions
    // retain their defaults, so all historical blob sizes remain readable.
    if (read_error != ESP_OK ||
        (size != sizeof(persisted) &&
         size != sizeof(persisted) - kPersistedPttSelectExtensionBytes &&
         size != sizeof(persisted) - kPersistedPttSelectExtensionBytes -
                      kPersistedPtt2ExtensionBytes &&
         size != sizeof(persisted) - kPersistedPttSelectExtensionBytes -
                      kPersistedPtt2ExtensionBytes - kPersistedSqlExtensionBytes &&
         size != sizeof(persisted) - kPersistedPttSelectExtensionBytes -
                      kPersistedPtt2ExtensionBytes - kPersistedSqlExtensionBytes -
                      kPersistedVoxExtensionBytes) ||
        persisted.magic != kConfigMagic ||
        (persisted.version != kConfigVersion &&
         persisted.version != kLegacyConfigVersion9 &&
         persisted.version != kLegacyConfigVersion8 &&
         persisted.version != kLegacyConfigVersion7 &&
         persisted.version != kLegacyConfigVersion6 &&
         persisted.version != kLegacyConfigVersion5 &&
         persisted.version != kLegacyConfigVersion4 &&
         persisted.version != kLegacyConfigVersion3 &&
         persisted.version != kLegacyConfigVersion2 &&
         persisted.version != kLegacyConfigVersion1)) {
        return false;
    }
    const bool has_vox_extension =
        size >= sizeof(persisted) - kPersistedPttSelectExtensionBytes -
                    kPersistedPtt2ExtensionBytes - kPersistedSqlExtensionBytes;
    const bool has_sql_extension =
        size >= sizeof(persisted) - kPersistedPttSelectExtensionBytes -
                    kPersistedPtt2ExtensionBytes;
    const bool has_ptt2_extension =
        size >= sizeof(persisted) - kPersistedPttSelectExtensionBytes;
    const bool has_ptt_select_extension = size == sizeof(persisted);
    const size_t crc_offset = size - sizeof(uint32_t);
    uint32_t stored_crc = 0U;
    memcpy(&stored_crc, reinterpret_cast<const uint8_t *>(&persisted) + crc_offset,
           sizeof(stored_crc));
    const uint32_t expected_crc = esp_rom_crc32_le(
        0u, reinterpret_cast<const uint8_t *>(&persisted), crc_offset);
    if (stored_crc != expected_crc) {
        return false;
    }

    s_config.channel = persisted.channel;
    s_config.server_port = persisted.server_port;
    s_config.local_port = persisted.local_port;
    s_config.callsign_ssid = persisted.callsign_ssid;
    s_config.device_mode = persisted.device_mode;
    s_config.mic_volume = persisted.mic_volume;
    s_config.line_out_volume = persisted.line_out_volume;
    // Legacy configs carried suboptimal speaker/mic defaults:
    //   v1..v7: line_out_volume = 180 (0xB4 = -5.5 dB, speaker too quiet)
    //   v1..v7: dac_ramprate = 0 (zipper/pop on AT+VOLUME / unmute)
    //   v1..v8 (ES8311 mic boards): REG17 > 0xBA (ADC zero-output erratum) and
    //     ADC_SCALE mismatched with ADC_OSR=0x10 (0 or 7 instead of 4).
    //   v9: ALC_EN defaulted to 1, overriding REG17 mic_volume as ALC MAXGAIN.
    // Preserve v8+ speaker volume/DRC and v9 mic_volume while migrating ADC defaults.
    if (persisted.version < kLegacyConfigVersion8) {
        s_config.mic_volume = kDefaultMicVolume;
        s_config.line_out_volume = kDefaultLineOutVolume;
    } else if (persisted.version == kLegacyConfigVersion8) {
#if NRL_ES8311_MIC_ADC
        s_config.mic_volume = kDefaultMicVolume;
#endif
    }
    s_config.hp_drive_enabled = persisted.reserved[0] == kPersistedHpDriveOn;
    s_config.sci.data_bits = persisted.reserved[1];
    s_config.sci.parity = static_cast<char>(persisted.reserved[2]);
    s_config.sci.stop_bits = persisted.reserved[3];
    s_config.sci.baud = static_cast<uint32_t>(persisted.reserved[4]) |
                        (static_cast<uint32_t>(persisted.reserved[5]) << 8) |
                        (static_cast<uint32_t>(persisted.reserved[6]) << 16) |
                        (static_cast<uint32_t>(persisted.reserved[7]) << 24);
    copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid), persisted.wifi_ssid);
    copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password), persisted.wifi_password);
    copyBounded(s_config.wifi_profiles[0].ssid, sizeof(s_config.wifi_profiles[0].ssid),
                persisted.wifi_ssid);
    copyBounded(s_config.wifi_profiles[0].password, sizeof(s_config.wifi_profiles[0].password),
                persisted.wifi_password);
    if (persisted.version >= kLegacyConfigVersion6) {
        for (size_t i = 1; i < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
            copyBounded(s_config.wifi_profiles[i].ssid,
                        sizeof(s_config.wifi_profiles[i].ssid), persisted.wifi_extra[i - 1U].ssid);
            copyBounded(s_config.wifi_profiles[i].password,
                        sizeof(s_config.wifi_profiles[i].password), persisted.wifi_extra[i - 1U].password);
        }
    }
    copyBounded(s_config.server_host, sizeof(s_config.server_host), persisted.server_host);
    copyBounded(s_config.callsign, sizeof(s_config.callsign), persisted.callsign);
    // Only v8+ configs carry DRC/dac_ramprate values worth restoring.
    // Earlier layouts stored dac_ramprate=0 and all-zero DRC levels.
    if (persisted.version >= kLegacyConfigVersion8) {
        s_config.drc_enabled = persisted.drc_enabled == kPersistedFlagOn;
        s_config.drc_winsize = persisted.drc_winsize;
        s_config.drc_maxlevel = persisted.drc_maxlevel;
        s_config.drc_minlevel = persisted.drc_minlevel;
        s_config.dac_ramprate = persisted.dac_ramprate;
        s_config.dac_eq_bypass = persisted.dac_eq_bypass != kPersistedFlagOff;
    } else {
        applyDefaultDrcConfig();
    }
    if (persisted.version >= kLegacyConfigVersion5) {
        s_config.daceq_b0 = persisted.daceq_b0;
        s_config.daceq_b1 = persisted.daceq_b1;
        s_config.daceq_a1 = persisted.daceq_a1;
    } else {
        s_config.daceq_b0 = 0U;
        s_config.daceq_b1 = 0U;
        s_config.daceq_a1 = 0U;
    }
    if (persisted.version >= kLegacyConfigVersion4) {
        s_config.wifi_ip = persisted.wifi_ip;
        s_config.wifi_netmask = persisted.wifi_netmask;
        s_config.wifi_gateway = persisted.wifi_gateway;
        s_config.wifi_dns = persisted.wifi_dns;
        s_config.wifi_dhcp_enabled = persisted.wifi_dhcp_enabled != kPersistedFlagOff;
        // reserved3[0] holds the AEC flag; 0 (configs written before the flag
        // existed) reads as "default on".
#if defined(NRL_ENABLE_AEC) && NRL_ENABLE_AEC
        s_config.aec_enabled = persisted.reserved3[0] != kPersistedFlagOff;
#else
        s_config.aec_enabled = false;
#endif
        // reserved3[2] holds the esp-sr speech-enhancement / AI denoise flag.
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
        s_config.ai_noise_enabled = persisted.reserved3[2] != kPersistedFlagOff;
#else
        s_config.ai_noise_enabled = false;
#endif
        // reserved3[1] holds the software mic HPF flag (~200 Hz). Same
        // "0 == not written yet, treat as default" pattern as AEC above.
        s_config.mic_hpf_enabled = persisted.reserved3[1] != kPersistedFlagOff;
        // reserved3[4] holds the Bluetooth-headset enable flag. Defaults OFF, so
        // (unlike the flags above) an unwritten 0 must read as false -- match the
        // explicit "on" sentinel instead of "not off".
        s_config.bt_enabled = persisted.reserved3[4] == kPersistedFlagOn;
        // reserved3[5] holds the master Wi-Fi enable flag. Defaults ON, so an
        // unwritten 0 (old configs) must read as true -- match the "off" sentinel.
        s_config.wifi_enabled = persisted.reserved3[5] != kPersistedFlagOff;
        // reserved3[6] holds the voice-mix flag. Defaults OFF (arbitration), so
        // an unwritten 0 reads as false -- same sentinel pattern as BT above.
        s_config.voice_mix_enabled = persisted.reserved3[6] == kPersistedFlagOn;
        if (persisted.reserved3[3] == kPersistedAecRefMic) {
            s_config.aec_reference_source = EXTERNAL_RADIO_AEC_REF_MIC;
        } else if (persisted.reserved3[3] == kPersistedAecRefNetwork) {
            s_config.aec_reference_source = EXTERNAL_RADIO_AEC_REF_NETWORK;
        } else {
            s_config.aec_reference_source = defaultAecReferenceSource();
        }
    } else {
        s_config.wifi_ip = 0U;
        s_config.wifi_netmask = 0U;
        s_config.wifi_gateway = 0U;
        s_config.wifi_dns = 0U;
        s_config.wifi_dhcp_enabled = true;
        s_config.aec_enabled = false;
        s_config.aec_reference_source = defaultAecReferenceSource();
        s_config.ai_noise_enabled = false;
        s_config.mic_hpf_enabled = true;
        s_config.speaker_hpf_enabled = false;
        s_config.bt_enabled = false;
    }
    // Restore ADC registers for v9+ (which already migrated to ADC_SCALE=4 and
    // safe PGA gain). For v9 specifically, turn ALC off so REG17 acts as a
    // linear mic_volume control instead of ALC MAXGAIN; older v1..v8 layouts
    // reset to applyDefaultAdcConfig().
    if (persisted.version >= kLegacyConfigVersion9) {
        loadAdcRegisters(persisted.adc_reg14,
                         persisted.adc_reg15,
                         persisted.adc_reg16,
                         persisted.adc_reg18,
                         persisted.adc_reg19,
                         persisted.adc_reg1a,
                         persisted.adc_reg1b,
                         persisted.adc_reg1c);
        s_config.adceq_b0 = persisted.adceq_b0;
        s_config.adceq_a1 = persisted.adceq_a1;
        s_config.adceq_a2 = persisted.adceq_a2;
        s_config.adceq_b1 = persisted.adceq_b1;
        s_config.adceq_b2 = persisted.adceq_b2;
        if (persisted.version == kLegacyConfigVersion9) {
            s_config.alc_enabled = false;
        }
    } else {
        applyDefaultAdcConfig();
    }
    // PTT timeout lives in reserved4[0..1] and battery calibration in
    // reserved4[2..3] (both added without a config version bump). Configs
    // written before these features have the bytes as 0, which normalizeConfig()
    // maps back to the default.
    if (persisted.version >= kLegacyConfigVersion5) {
        s_config.ptt_timeout_s = static_cast<uint16_t>(persisted.reserved4[0]) |
                                 (static_cast<uint16_t>(persisted.reserved4[1]) << 8);
        s_config.battery_cal_milli = static_cast<uint16_t>(persisted.reserved4[2]) |
                                     (static_cast<uint16_t>(persisted.reserved4[3]) << 8);
        // voice_payload_bytes shares the version-5 layout: reserved2[0..1] were
        // unused before this field was added, so old saves read 0 here and
        // normalizeConfig() promotes that to kDefaultVoicePayloadBytes.
        s_config.voice_payload_bytes = static_cast<uint16_t>(persisted.reserved2[0]) |
                                       (static_cast<uint16_t>(persisted.reserved2[1]) << 8);
        // tail_suppress_ms shares the version-5 layout in reserved2[2..3]. Old
        // saves read 0 here, which is the default (suppression disabled).
        s_config.tail_suppress_ms = static_cast<uint16_t>(persisted.reserved2[2]) |
                                    (static_cast<uint16_t>(persisted.reserved2[3]) << 8);
        // Software mic PCM gain uses the final two version-5 reserved bytes.
        // An older saved config reads zero and is normalized to 1.0x.
        s_config.mic_pcm_gain_milli = static_cast<uint16_t>(persisted.reserved2[4]) |
                                      (static_cast<uint16_t>(persisted.reserved2[5]) << 8);
    } else {
        s_config.ptt_timeout_s = 0U;
        s_config.battery_cal_milli = 0U;
        s_config.voice_payload_bytes = 0U;
        s_config.tail_suppress_ms = 0U;
        s_config.mic_pcm_gain_milli = 0U;
    }
    if (has_vox_extension) {
        s_config.vox_enabled = persisted.vox_enabled == kPersistedFlagOn;
        s_config.vox_open_db = persisted.vox_open_db;
        s_config.vox_close_db = persisted.vox_close_db;
        s_config.vox_attack_ms = persisted.vox_attack_ms;
        s_config.vox_hang_ms = persisted.vox_hang_ms;
        s_config.speaker_hpf_enabled = persisted.speaker_hpf_enabled == kPersistedFlagOn;
    } else {
        s_config.vox_enabled = false;
        s_config.vox_open_db = kDefaultVoxOpenDb;
        s_config.vox_close_db = kDefaultVoxCloseDb;
        s_config.vox_attack_ms = kDefaultVoxAttackMs;
        s_config.vox_hang_ms = kDefaultVoxHangMs;
        s_config.speaker_hpf_enabled = false;
    }
    if (has_sql_extension) {
        s_config.sql1_active_level = persisted.sql_active_levels & 0x01U;
        s_config.sql2_active_level = (persisted.sql_active_levels >> 1) & 0x01U;
    } else {
        s_config.sql1_active_level = NRL_SQL1_ACTIVE_LEVEL;
        s_config.sql2_active_level = NRL_SQL2_ACTIVE_LEVEL;
    }
    s_config.ptt2_active_level = has_ptt2_extension
                                     ? persisted.ptt2_active_level
                                     : NRL_PTT2_ACTIVE_LEVEL;
    // Legacy blobs predate the port selector: keep both ports keying (the
    // behaviour those units were deployed with). Factory default is PTT1.
    s_config.ptt_output_select = has_ptt_select_extension
                                     ? persisted.ptt_output_select
                                     : EXTERNAL_RADIO_PTT_OUTPUT_BOTH;
    normalizeConfig();
    // Rewrite the NVS blob at the new config version after a legacy load so
    // the next boot keeps the migrated speaker/mic defaults without wiping
    // network identity settings.
    if (persisted.version != kConfigVersion) {
        savePersistedConfig();
    }
    return true;
}

static bool savePersistedConfig(void)
{
    SemaphoreHandle_t mtx = ensurePersistMutex();
    const bool locked = (mtx != nullptr) && (xSemaphoreTakeRecursive(mtx, portMAX_DELAY) == pdTRUE);
    s_deferred_save_pending.store(false, std::memory_order_relaxed);
    normalizeConfig();
    PersistedExternalRadioConfig persisted = {};
    persisted.magic = kConfigMagic;
    persisted.version = kConfigVersion;
    persisted.channel = s_config.channel;
    persisted.server_port = s_config.server_port;
    persisted.local_port = s_config.local_port;
    persisted.callsign_ssid = s_config.callsign_ssid;
    persisted.device_mode = s_config.device_mode;
    persisted.mic_volume = s_config.mic_volume;
    persisted.line_out_volume = s_config.line_out_volume;
    persisted.reserved[0] = s_config.hp_drive_enabled ? kPersistedHpDriveOn : kPersistedHpDriveOff;
    persisted.reserved[1] = s_config.sci.data_bits;
    persisted.reserved[2] = static_cast<uint8_t>(s_config.sci.parity);
    persisted.reserved[3] = s_config.sci.stop_bits;
    persisted.reserved[4] = static_cast<uint8_t>(s_config.sci.baud & 0xFFU);
    persisted.reserved[5] = static_cast<uint8_t>((s_config.sci.baud >> 8) & 0xFFU);
    persisted.reserved[6] = static_cast<uint8_t>((s_config.sci.baud >> 16) & 0xFFU);
    persisted.reserved[7] = static_cast<uint8_t>((s_config.sci.baud >> 24) & 0xFFU);
    persisted.drc_enabled = s_config.drc_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.drc_winsize = s_config.drc_winsize & 0x0FU;
    persisted.drc_maxlevel = s_config.drc_maxlevel & 0x0FU;
    persisted.drc_minlevel = s_config.drc_minlevel & 0x0FU;
    persisted.dac_ramprate = s_config.dac_ramprate & 0x0FU;
    persisted.dac_eq_bypass = s_config.dac_eq_bypass ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.daceq_b0 = s_config.daceq_b0 & kDacEqCoefficientMask;
    persisted.daceq_b1 = s_config.daceq_b1 & kDacEqCoefficientMask;
    persisted.daceq_a1 = s_config.daceq_a1 & kDacEqCoefficientMask;
    persisted.wifi_ip = s_config.wifi_ip;
    persisted.wifi_netmask = s_config.wifi_netmask;
    persisted.wifi_gateway = s_config.wifi_gateway;
    persisted.wifi_dns = s_config.wifi_dns;
    persisted.wifi_dhcp_enabled = s_config.wifi_dhcp_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[0] = s_config.aec_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[1] = s_config.mic_hpf_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[2] = s_config.ai_noise_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[4] = s_config.bt_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[5] = s_config.wifi_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[6] = s_config.voice_mix_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.reserved3[3] = (s_config.aec_reference_source == EXTERNAL_RADIO_AEC_REF_MIC)
                                 ? kPersistedAecRefMic
                                 : kPersistedAecRefNetwork;
    persisted.adc_reg14 = adcReg14();
    persisted.adc_reg15 = adcReg15();
    persisted.adc_reg16 = adcReg16();
    persisted.adc_reg18 = adcReg18();
    persisted.adc_reg19 = adcReg19();
    persisted.adc_reg1a = adcReg1a();
    persisted.adc_reg1b = adcReg1b();
    persisted.adc_reg1c = adcReg1c();
    persisted.adceq_b0 = s_config.adceq_b0 & kAdcEqCoefficientMask;
    persisted.adceq_a1 = s_config.adceq_a1 & kAdcEqCoefficientMask;
    persisted.adceq_a2 = s_config.adceq_a2 & kAdcEqCoefficientMask;
    persisted.adceq_b1 = s_config.adceq_b1 & kAdcEqCoefficientMask;
    persisted.adceq_b2 = s_config.adceq_b2 & kAdcEqCoefficientMask;
    persisted.reserved4[0] = static_cast<uint8_t>(s_config.ptt_timeout_s & 0xFFU);
    persisted.reserved4[1] = static_cast<uint8_t>((s_config.ptt_timeout_s >> 8) & 0xFFU);
    persisted.reserved4[2] = static_cast<uint8_t>(s_config.battery_cal_milli & 0xFFU);
    persisted.reserved4[3] = static_cast<uint8_t>((s_config.battery_cal_milli >> 8) & 0xFFU);
    persisted.reserved2[0] = static_cast<uint8_t>(s_config.voice_payload_bytes & 0xFFU);
    persisted.reserved2[1] = static_cast<uint8_t>((s_config.voice_payload_bytes >> 8) & 0xFFU);
    persisted.reserved2[2] = static_cast<uint8_t>(s_config.tail_suppress_ms & 0xFFU);
    persisted.reserved2[3] = static_cast<uint8_t>((s_config.tail_suppress_ms >> 8) & 0xFFU);
    persisted.reserved2[4] = static_cast<uint8_t>(s_config.mic_pcm_gain_milli & 0xFFU);
    persisted.reserved2[5] = static_cast<uint8_t>((s_config.mic_pcm_gain_milli >> 8) & 0xFFU);
    copyBounded(persisted.wifi_ssid, sizeof(persisted.wifi_ssid), s_config.wifi_ssid);
    copyBounded(persisted.wifi_password, sizeof(persisted.wifi_password), s_config.wifi_password);
    for (size_t i = 1; i < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
        copyBounded(persisted.wifi_extra[i - 1U].ssid,
                    sizeof(persisted.wifi_extra[i - 1U].ssid), s_config.wifi_profiles[i].ssid);
        copyBounded(persisted.wifi_extra[i - 1U].password,
                    sizeof(persisted.wifi_extra[i - 1U].password), s_config.wifi_profiles[i].password);
    }
    copyBounded(persisted.server_host, sizeof(persisted.server_host), s_config.server_host);
    copyBounded(persisted.callsign, sizeof(persisted.callsign), s_config.callsign);
    persisted.vox_enabled = s_config.vox_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.vox_open_db = s_config.vox_open_db;
    persisted.vox_close_db = s_config.vox_close_db;
    persisted.vox_attack_ms = s_config.vox_attack_ms;
    persisted.vox_hang_ms = s_config.vox_hang_ms;
    persisted.speaker_hpf_enabled = s_config.speaker_hpf_enabled ? kPersistedFlagOn : kPersistedFlagOff;
    persisted.sql_active_levels = (s_config.sql1_active_level & 0x01U) |
                                  ((s_config.sql2_active_level & 0x01U) << 1);
    persisted.ptt2_active_level = s_config.ptt2_active_level & 0x01U;
    persisted.ptt_output_select = s_config.ptt_output_select;
    persisted.crc32 = esp_rom_crc32_le(
        0u, reinterpret_cast<const uint8_t *>(&persisted),
        offsetof(PersistedExternalRadioConfig, crc32));

    nvs_handle_t nvs = 0;
    if (nvs_open(kConfigNvsNamespace, NVS_READWRITE, &nvs) != ESP_OK) {
        ESP_LOGE(TAG, "device config NVS open failed");
        if (locked) xSemaphoreGiveRecursive(mtx);
        return false;
    }
    const esp_err_t write_error = nvs_set_blob(
        nvs, kConfigNvsKey, &persisted, sizeof(persisted));
    const esp_err_t commit_error = write_error == ESP_OK ? nvs_commit(nvs)
                                                         : write_error;
    nvs_close(nvs);
    if (commit_error != ESP_OK) {
        ESP_LOGE(TAG, "device config NVS write failed: %s",
                 esp_err_to_name(commit_error));
        if (locked) xSemaphoreGiveRecursive(mtx);
        return false;
    }
    CONFIG_NOTIFY_Bump(); // let the LCD UI refresh pages showing this config
    if (locked) xSemaphoreGiveRecursive(mtx);
    return true;
}

static bool updateStringField(char *field, const size_t field_size, const char *value, const bool persist)
{
    if (field == nullptr || field_size == 0U || value == nullptr) {
        return false;
    }

    copyBounded(field, field_size, value);
    sanitizeString(field);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

} // namespace

extern "C" void EXTERNAL_RADIO_Init(void)
{
    if (s_loaded) {
        return;
    }

#if NRL_BOARD == NRL_BOARD_BH4TDV
    gpio_reset_pin((gpio_num_t)NRL_PIN_CHANNEL_BIT0);
    gpio_set_direction((gpio_num_t)NRL_PIN_CHANNEL_BIT0, GPIO_MODE_OUTPUT);
    gpio_reset_pin((gpio_num_t)NRL_PIN_CHANNEL_BIT1);
    gpio_set_direction((gpio_num_t)NRL_PIN_CHANNEL_BIT1, GPIO_MODE_OUTPUT);
    gpio_reset_pin((gpio_num_t)NRL_PIN_CHANNEL_BIT2);
    gpio_set_direction((gpio_num_t)NRL_PIN_CHANNEL_BIT2, GPIO_MODE_OUTPUT);
#endif

    applyDefaults();
    if (!loadPersistedConfig()) {
        normalizeConfig();
        savePersistedConfig();
    }

    {
        nvs_handle_t nvs = 0;
        uint8_t debug_log = 0U;
        if (nvs_open(kConfigNvsNamespace, NVS_READONLY, &nvs) == ESP_OK) {
            if (nvs_get_u8(nvs, kDebugLogNvsKey, &debug_log) == ESP_OK) {
                s_debug_log_enabled = debug_log != 0U;
            }
            nvs_close(nvs);
        }
        applyDebugLogLevel();
    }

    applyChannelOutputs();
    AUDIO_SetMicPcmGain(s_config.mic_pcm_gain_milli);
    s_loaded = true;
}

extern "C" uint8_t EXTERNAL_RADIO_GetChannel(void)
{
    EXTERNAL_RADIO_Init();
    return s_config.channel;
}

extern "C" bool EXTERNAL_RADIO_SetChannel(const uint8_t channel, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (channel > kMaxChannel) {
        return false;
    }
    s_config.channel = channel;
    applyChannelOutputs();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

extern "C" bool EXTERNAL_RADIO_SaveConfig(void)
{
    EXTERNAL_RADIO_Init();
    normalizeConfig();
    return savePersistedConfig();
}

extern "C" bool EXTERNAL_RADIO_GetDebugLogEnabled(void)
{
    EXTERNAL_RADIO_Init();
    return s_debug_log_enabled;
}

extern "C" bool EXTERNAL_RADIO_SetDebugLogEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_debug_log_enabled = enabled;
    applyDebugLogLevel();
    if (!persist) {
        return true;
    }
    nvs_handle_t nvs = 0;
    if (nvs_open(kConfigNvsNamespace, NVS_READWRITE, &nvs) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_u8(nvs, kDebugLogNvsKey, enabled ? 1U : 0U);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err == ESP_OK;
}

extern "C" bool EXTERNAL_RADIO_ResetNetworkConfig(void)
{
    EXTERNAL_RADIO_Init();
    applyNetworkDefaults();
    normalizeConfig();
    return savePersistedConfig();
}

extern "C" bool EXTERNAL_RADIO_FactoryReset(void)
{
    ESP_LOGW(TAG, "[FACTORY] erasing all persisted NVS settings and LittleFS files");
    (void)SERVER_LIST_STORE_ClearAll();
    SemaphoreHandle_t mtx = ensurePersistMutex();
    if (mtx != nullptr) {
        (void)xSemaphoreTakeRecursive(mtx, pdMS_TO_TICKS(500));
    }
    (void)nvs_flash_deinit();
    const esp_err_t err = nvs_flash_erase();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "[FACTORY] nvs_flash_erase failed: %d", static_cast<int>(err));
    } else {
        ESP_LOGW(TAG, "[FACTORY] NVS erased; rebooting to factory defaults");
    }
    if (mtx != nullptr) {
        xSemaphoreGiveRecursive(mtx);
    }
    return err == ESP_OK;
}

const ExternalRadioConfig *EXTERNAL_RADIO_GetConfig(void)
{
    EXTERNAL_RADIO_Init();
    return &s_config;
}

bool EXTERNAL_RADIO_SetWifiSsid(const char *value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value == nullptr) {
        return false;
    }
    char clean[sizeof(s_config.wifi_ssid)] = {};
    copyBounded(clean, sizeof(clean), value);
    sanitizeWifiString(clean);
    if (clean[0] == '\0') {
        return false;
    }
    portENTER_CRITICAL(&s_wifi_profile_lock);
    copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid), clean);
    copyBounded(s_config.wifi_profiles[0].ssid, sizeof(s_config.wifi_profiles[0].ssid), clean);
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiPassword(const char *value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value == nullptr) {
        return false;
    }
    char clean[sizeof(s_config.wifi_password)] = {};
    copyBounded(clean, sizeof(clean), value);
    sanitizeWifiString(clean);
    portENTER_CRITICAL(&s_wifi_profile_lock);
    copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password), clean);
    copyBounded(s_config.wifi_profiles[0].password,
                sizeof(s_config.wifi_profiles[0].password), clean);
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return !persist || savePersistedConfig();
}

size_t EXTERNAL_RADIO_GetWifiProfileCount(void)
{
    EXTERNAL_RADIO_Init();
    portENTER_CRITICAL(&s_wifi_profile_lock);
    size_t count = 0U;
    while (count < EXTERNAL_RADIO_MAX_WIFI_PROFILES &&
           s_config.wifi_profiles[count].ssid[0] != '\0') {
        ++count;
    }
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return count;
}

size_t EXTERNAL_RADIO_GetWifiProfilesSnapshot(ExternalWifiProfile *out, const size_t max_count)
{
    EXTERNAL_RADIO_Init();
    if (out == nullptr || max_count == 0U) {
        return 0U;
    }
    portENTER_CRITICAL(&s_wifi_profile_lock);
    size_t count = 0U;
    while (count < EXTERNAL_RADIO_MAX_WIFI_PROFILES &&
           count < max_count &&
           s_config.wifi_profiles[count].ssid[0] != '\0') {
        out[count] = s_config.wifi_profiles[count];
        ++count;
    }
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return count;
}

bool EXTERNAL_RADIO_AddWifiProfile(const char *ssid, const char *password, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (ssid == nullptr || ssid[0] == '\0' || strlen(ssid) > 32U ||
        password == nullptr || strlen(password) > 64U) {
        return false;
    }
    char clean_ssid[33] = {};
    char clean_password[65] = {};
    copyBounded(clean_ssid, sizeof(clean_ssid), ssid);
    copyBounded(clean_password, sizeof(clean_password), password);
    sanitizeWifiString(clean_ssid);
    sanitizeWifiString(clean_password);
    if (clean_ssid[0] == '\0') return false;

    portENTER_CRITICAL(&s_wifi_profile_lock);
    // Always promote the newly configured or updated Wi-Fi to slot 0 (highest
    // priority). If all slots are already occupied by other SSIDs, evict the
    // lowest-priority entry instead of rejecting the new environment's Wi-Fi.
    size_t existing = EXTERNAL_RADIO_MAX_WIFI_PROFILES;
    for (size_t i = 0; i < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
        if (strcmp(s_config.wifi_profiles[i].ssid, clean_ssid) == 0) {
            existing = i;
            break;
        }
    }
    const size_t shift_end = (existing < EXTERNAL_RADIO_MAX_WIFI_PROFILES)
                                 ? existing
                                 : (EXTERNAL_RADIO_MAX_WIFI_PROFILES - 1U);
    for (size_t i = shift_end; i > 0U; --i) {
        s_config.wifi_profiles[i] = s_config.wifi_profiles[i - 1U];
    }
    copyBounded(s_config.wifi_profiles[0].ssid,
                sizeof(s_config.wifi_profiles[0].ssid), clean_ssid);
    copyBounded(s_config.wifi_profiles[0].password,
                sizeof(s_config.wifi_profiles[0].password), clean_password);
    copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid), clean_ssid);
    copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password), clean_password);
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return !persist || savePersistedConfig();
}

bool EXTERNAL_RADIO_RemoveWifiProfile(const size_t index, const bool persist)
{
    EXTERNAL_RADIO_Init();
    portENTER_CRITICAL(&s_wifi_profile_lock);
    size_t count = 0U;
    while (count < EXTERNAL_RADIO_MAX_WIFI_PROFILES &&
           s_config.wifi_profiles[count].ssid[0] != '\0') {
        ++count;
    }
    if (index >= count) {
        portEXIT_CRITICAL(&s_wifi_profile_lock);
        return false;
    }
    for (size_t i = index; i + 1U < EXTERNAL_RADIO_MAX_WIFI_PROFILES; ++i) {
        s_config.wifi_profiles[i] = s_config.wifi_profiles[i + 1U];
    }
    memset(&s_config.wifi_profiles[EXTERNAL_RADIO_MAX_WIFI_PROFILES - 1U], 0,
           sizeof(s_config.wifi_profiles[0]));
    copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid),
                s_config.wifi_profiles[0].ssid);
    copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password),
                s_config.wifi_profiles[0].password);
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return !persist || savePersistedConfig();
}

bool EXTERNAL_RADIO_MoveWifiProfile(const size_t index, const int direction, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (direction != -1 && direction != 1) return false;
    portENTER_CRITICAL(&s_wifi_profile_lock);
    size_t count = 0U;
    while (count < EXTERNAL_RADIO_MAX_WIFI_PROFILES &&
           s_config.wifi_profiles[count].ssid[0] != '\0') {
        ++count;
    }
    if (index >= count ||
        (direction < 0 && index == 0U) ||
        (direction > 0 && index + 1U >= count)) {
        portEXIT_CRITICAL(&s_wifi_profile_lock);
        return false;
    }
    const size_t other = direction < 0 ? index - 1U : index + 1U;
    const ExternalWifiProfile tmp = s_config.wifi_profiles[index];
    s_config.wifi_profiles[index] = s_config.wifi_profiles[other];
    s_config.wifi_profiles[other] = tmp;
    copyBounded(s_config.wifi_ssid, sizeof(s_config.wifi_ssid),
                s_config.wifi_profiles[0].ssid);
    copyBounded(s_config.wifi_password, sizeof(s_config.wifi_password),
                s_config.wifi_profiles[0].password);
    portEXIT_CRITICAL(&s_wifi_profile_lock);
    return !persist || savePersistedConfig();
}

bool EXTERNAL_RADIO_SetWifiIp(const uint32_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_ip = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiNetmask(const uint32_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_netmask = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiGateway(const uint32_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_gateway = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiDns(const uint32_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_dns = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiDhcpEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_dhcp_enabled = enabled;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetServerHost(const char *value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (!updateStringField(s_config.server_host, sizeof(s_config.server_host), value, false) ||
        s_config.server_host[0] == '\0') {
        return false;
    }
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetServerPort(const uint16_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value == 0U) {
        return false;
    }
    s_config.server_port = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetLocalPort(const uint16_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value == 0U) {
        return false;
    }
    s_config.local_port = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetCallsign(const char *value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    const char *why = nullptr;
    if (!validateCallsign(value, &why)) {
        ESP_LOGW(TAG, "callsign rejected: \"%s\" (%s)",
                 value != nullptr ? value : "(null)", why);
        return false;
    }

    // Store only the base; a "-N" suffix belongs to callsign_ssid and is set
    // through EXTERNAL_RADIO_SetCallsignSsid().
    char base[24] = {};
    copyBounded(base, sizeof(base), value);
    trimTrailingWhitespace(base);
    char *dash = strchr(base, '-');
    if (dash != nullptr) {
        *dash = '\0';
    }
    size_t start = 0U;
    while (base[start] == ' ' || base[start] == '\t') {
        ++start;
    }
    copyBounded(s_config.callsign, sizeof(s_config.callsign), base + start);
    sanitizeCallsign(s_config.callsign);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_ValidateCallsign(const char *raw, char *reason, const size_t reason_size)
{
    const char *why = nullptr;
    if (validateCallsign(raw, &why)) {
        return true;
    }
    if (reason != nullptr && reason_size > 0U) {
        copyBounded(reason, reason_size, why);
    }
    return false;
}

bool EXTERNAL_RADIO_SetCallsignSsid(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.callsign_ssid = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetMicVolume(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.mic_volume = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfigDebounced();
    }
    return true;
}

bool EXTERNAL_RADIO_SaveConfigDebounced(void)
{
    EXTERNAL_RADIO_Init();
    return savePersistedConfigDebounced();
}

void EXTERNAL_RADIO_PollDeferredSave(void)
{
    if (!s_deferred_save_pending.load(std::memory_order_acquire)) {
        return;
    }
    const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    const uint32_t due_ms = s_deferred_save_due_ms.load(std::memory_order_relaxed);
    if (static_cast<int32_t>(now_ms - due_ms) >= 0) {
        if (s_deferred_save_pending.exchange(false, std::memory_order_acq_rel)) {
            (void)savePersistedConfig();
        }
    }
}

bool EXTERNAL_RADIO_SetVoxConfig(const bool enabled, const int open_db, const int close_db,
                                 const uint16_t attack_ms, const uint16_t hang_ms,
                                 const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (open_db < kMinVoxOpenDb || open_db > kMaxVoxOpenDb ||
        close_db < kMinVoxCloseDb || close_db > kMaxVoxCloseDb ||
        close_db > open_db - 2 ||
        attack_ms > kMaxVoxAttackMs ||
        hang_ms < kMinVoxHangMs || hang_ms > kMaxVoxHangMs) {
        return false;
    }
    s_config.vox_enabled = enabled;
    s_config.vox_open_db = static_cast<int8_t>(open_db);
    s_config.vox_close_db = static_cast<int8_t>(close_db);
    s_config.vox_attack_ms = attack_ms;
    s_config.vox_hang_ms = hang_ms;
    VOX_Configure(enabled, open_db, close_db, attack_ms, hang_ms);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetSqlActiveLevels(const uint8_t sql1_active_level,
                                       const uint8_t sql2_active_level,
                                       const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (sql1_active_level > 1u || sql2_active_level > 1u) {
        return false;
    }
    s_config.sql1_active_level = sql1_active_level;
    s_config.sql2_active_level = sql2_active_level;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetPtt2ActiveLevel(const uint8_t active_level, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (active_level > 1u) {
        return false;
    }
    s_config.ptt2_active_level = active_level;
#if defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0
    STATUS_IO_RefreshPttOutput();
#endif
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetPttOutputSelect(const uint8_t select, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (select > EXTERNAL_RADIO_PTT_OUTPUT_BOTH) {
        return false;
    }
    s_config.ptt_output_select = select;
#if defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0
    STATUS_IO_RefreshPttOutput();
#endif
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetMicPcmGain(const uint16_t gain_milli, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (gain_milli < kMinMicPcmGainMilli || gain_milli > kMaxMicPcmGainMilli) {
        return false;
    }
    s_config.mic_pcm_gain_milli = gain_milli;
    AUDIO_SetMicPcmGain(gain_milli);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetLineOutVolume(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.line_out_volume = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfigDebounced();
    }
    return true;
}

bool EXTERNAL_RADIO_ResetAudioConfig(const bool persist)
{
    EXTERNAL_RADIO_Init();
    applyDefaultAudioConfig();
    normalizeConfig();
    applyAudioConfigToCodec();
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
    if (!AUDIO_IsAecDeferred()) {
        AEC_Reconfigure(s_config.aec_enabled, s_config.ai_noise_enabled);
    }
#endif
    AUDIO_SetAecReferenceSource(s_config.aec_reference_source);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetHpDriveEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.hp_drive_enabled = enabled;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDrcEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.drc_enabled = enabled;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDrcWinsize(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value > 15U) {
        return false;
    }
    s_config.drc_winsize = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDrcMaxlevel(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value > 15U) {
        return false;
    }
    s_config.drc_maxlevel = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDrcMinlevel(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value > 15U) {
        return false;
    }
    s_config.drc_minlevel = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDacRamprate(const uint8_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value > 15U) {
        return false;
    }
    s_config.dac_ramprate = value;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDacEqBypass(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.dac_eq_bypass = enabled;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetDacEqCoefficients(const uint32_t b0,
                                         const uint32_t b1,
                                         const uint32_t a1,
                                         const bool persist)
{
    EXTERNAL_RADIO_Init();
    if ((b0 & ~kDacEqCoefficientMask) != 0U ||
        (b1 & ~kDacEqCoefficientMask) != 0U ||
        (a1 & ~kDacEqCoefficientMask) != 0U) {
        return false;
    }
    s_config.daceq_b0 = b0;
    s_config.daceq_b1 = b1;
    s_config.daceq_a1 = a1;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcSystemConfig(const bool dmic_enabled,
                                       const bool linsel,
                                       const uint8_t pga_gain,
                                       const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (pga_gain > 10U) {
        return false;
    }
    s_config.adc_dmic_enabled = dmic_enabled;
    s_config.adc_linsel = linsel;
    s_config.adc_pga_gain = pga_gain;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcRampConfig(const uint8_t ramprate,
                                     const bool dmic_sense,
                                     const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (ramprate > 15U) {
        return false;
    }
    s_config.adc_ramprate = ramprate;
    s_config.adc_dmic_sense = dmic_sense;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcScaleConfig(const bool sync,
                                      const bool inv,
                                      const bool ramclr,
                                      const uint8_t scale,
                                      const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (scale > 7U) {
        return false;
    }
    s_config.adc_sync = sync;
    s_config.adc_inv = inv;
    s_config.adc_ramclr = ramclr;
    s_config.adc_scale = scale;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAlcConfig(const bool enabled,
                                 const bool automute_enabled,
                                 const uint8_t winsize,
                                 const uint8_t maxlevel,
                                 const uint8_t minlevel,
                                 const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (winsize > 15U || maxlevel > 15U || minlevel > 15U) {
        return false;
    }
    s_config.alc_enabled = enabled;
    s_config.adc_automute_enabled = automute_enabled;
    s_config.alc_winsize = winsize;
    s_config.alc_maxlevel = maxlevel;
    s_config.alc_minlevel = minlevel;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcAutomuteConfig(const uint8_t winsize,
                                         const uint8_t noise_gate,
                                         const uint8_t volume,
                                         const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (winsize > 15U || noise_gate > 15U || volume > 7U) {
        return false;
    }
    s_config.adc_automute_winsize = winsize;
    s_config.adc_automute_noise_gate = noise_gate;
    s_config.adc_automute_volume = volume;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcHpfConfig(const uint8_t hpfs1,
                                    const bool eq_bypass,
                                    const bool hpf,
                                    const uint8_t hpfs2,
                                    const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (hpfs1 > 31U || hpfs2 > 31U) {
        return false;
    }
    s_config.adc_hpfs1 = hpfs1;
    s_config.adc_eq_bypass = eq_bypass;
    s_config.adc_hpf = hpf;
    s_config.adc_hpfs2 = hpfs2;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAdcEqCoefficients(const uint32_t b0,
                                         const uint32_t a1,
                                         const uint32_t a2,
                                         const uint32_t b1,
                                         const uint32_t b2,
                                         const bool persist)
{
    EXTERNAL_RADIO_Init();
    if ((b0 & ~kAdcEqCoefficientMask) != 0U ||
        (a1 & ~kAdcEqCoefficientMask) != 0U ||
        (a2 & ~kAdcEqCoefficientMask) != 0U ||
        (b1 & ~kAdcEqCoefficientMask) != 0U ||
        (b2 & ~kAdcEqCoefficientMask) != 0U) {
        return false;
    }
    s_config.adceq_b0 = b0;
    s_config.adceq_a1 = a1;
    s_config.adceq_a2 = a2;
    s_config.adceq_b1 = b1;
    s_config.adceq_b2 = b2;
    applyAudioConfigToCodec();
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetSciConfig(const uint32_t baud,
                                 const uint8_t data_bits,
                                 const char parity,
                                 const uint8_t stop_bits,
                                 const bool persist)
{
    EXTERNAL_RADIO_Init();
    const char normalized_parity = normalizeParity(parity);
    if (!isValidSciConfig(baud, data_bits, normalized_parity, stop_bits)) {
        return false;
    }

    s_config.sci.baud = baud;
    s_config.sci.data_bits = data_bits;
    s_config.sci.parity = normalized_parity;
    s_config.sci.stop_bits = stop_bits;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAecEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.aec_enabled = enabled;
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
    AEC_SetRuntimeEnabled(s_config.aec_enabled, s_config.ai_noise_enabled);
#endif
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAecReferenceSource(const uint8_t source, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.aec_reference_source = normalizeAecReferenceSource(source);
    AUDIO_SetAecReferenceSource(s_config.aec_reference_source);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetAiNoiseEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    const bool changed = (s_config.ai_noise_enabled != enabled);
    s_config.ai_noise_enabled = enabled;
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
    // afe_ns_mode (NSNET2 vs NONE) is baked at AFE create time, so a runtime
    // routing flag alone cannot stop the RNN. Re-create the AFE so the
    // toggle has real effect; expect ~100 ms of audio dropout while it
    // happens.
    if (changed) {
        if (!AUDIO_IsAecDeferred()) {
            AEC_Reconfigure(s_config.aec_enabled, s_config.ai_noise_enabled);
        }
    } else {
        AEC_SetRuntimeEnabled(s_config.aec_enabled, s_config.ai_noise_enabled);
    }
#endif
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetMicHpfEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.mic_hpf_enabled = enabled;
    AUDIO_SetMicHpfEnabled(enabled);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetSpeakerHpfEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.speaker_hpf_enabled = enabled;
    AUDIO_SetSpeakerHpfEnabled(enabled);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetVoiceMixEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.voice_mix_enabled = enabled;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetBtEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.bt_enabled = enabled;
    NRL_BtHfp_SetEnabled(enabled);
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetWifiEnabled(const bool enabled, const bool persist)
{
    EXTERNAL_RADIO_Init();
    s_config.wifi_enabled = enabled;
    // The audio-bridge task owns the Wi-Fi state machine; it polls this flag in
    // ensureWifiAndUdp() and brings Wi-Fi down (freeing the shared radio for
    // Bluetooth/A2DP) or back up accordingly, so nothing else is done here.
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetPttTimeout(const uint16_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value < kMinPttTimeoutS || value > kMaxPttTimeoutS) {
        return false;
    }
    s_config.ptt_timeout_s = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetBatteryCalibration(const uint16_t scale_milli, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (scale_milli < kMinBatteryCalMilli || scale_milli > kMaxBatteryCalMilli) {
        return false;
    }
    s_config.battery_cal_milli = scale_milli;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetVoicePayloadBytes(const uint16_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value < kMinVoicePayloadBytes || value > kMaxVoicePayloadBytes) {
        return false;
    }
    s_config.voice_payload_bytes = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}

bool EXTERNAL_RADIO_SetTailSuppressMs(const uint16_t value, const bool persist)
{
    EXTERNAL_RADIO_Init();
    if (value > kMaxTailSuppressMs) {
        return false;
    }
    s_config.tail_suppress_ms = value;
    if (persist) {
        return savePersistedConfig();
    }
    return true;
}
