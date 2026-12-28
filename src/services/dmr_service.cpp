#include "services/dmr_service.h"

#include "audio/audio_focus.h"
#include "audio/audio_router.h"
#include "driver/audio_passthrough.h"
#include "driver/board_pins.h"
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
#include "driver/es8311.h"
#endif
#include "driver/external_radio.h"
#include "driver/status_io.h"
#include "lib/nrl_bt_hfp.h"
#include "lib/nrl_net_compat.h"
#include "cellular_ml307_service.h"
#include "lib/nrl_psram.h"
#include "lib/nrl_version.h"
#include "lib/nrl_wifi.h"
#include "services/aprs_service.h"
#include "services/config_notify.h"
#include "services/dmr_directory.h"
#include "services/dmr_protocol.h"
#include "services/espnow_link.h"

#include <xombe.h>

#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_random.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <nvs.h>

#include <atomic>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

namespace {

constexpr const char *TAG = "DMR";
constexpr const char *kNvsNamespace = "dmr";
constexpr const char *kNvsKeyBlob = "cfg";
constexpr const char *kNvsKeySrvs = "srvs";
constexpr const char *kNvsKeyTgs  = "tgs";
constexpr uint32_t kPersistMagic = 0x444D5231u; // 'DMR1'
constexpr uint32_t kSrvPresetMagic = 0x44535232u; // 'DSR2' (includes per-server passwords)
constexpr uint32_t kTgPresetMagic  = 0x44544753u; // 'DTGS'
constexpr uint8_t kPersistVersion = 1u;
constexpr size_t kBuiltinServerCount = 2u;
constexpr size_t kCustomServerMax = DMR_SERVER_PRESET_MAX - kBuiltinServerCount;
constexpr size_t kBuiltinTgCount = 4u;
constexpr size_t kCustomTgMax = DMR_TG_PRESET_MAX - kBuiltinTgCount;

struct CustomServerEntry {
    char name[DMR_SERVER_NAME_MAX + 1];
    char host[DMR_HOST_MAX + 1];
    uint16_t port;
    char password[DMR_PASSWORD_MAX + 1];
} __attribute__((packed));

struct CustomServerBlob {
    uint32_t magic;
    uint8_t count;
    char builtin_passwords[kBuiltinServerCount][DMR_PASSWORD_MAX + 1];
    CustomServerEntry items[kCustomServerMax];
} __attribute__((packed));

struct CustomTgEntry {
    uint32_t tg_id;
    uint8_t private_call;
    char name[DMR_TG_NAME_MAX + 1];
} __attribute__((packed));

struct CustomTgBlob {
    uint32_t magic;
    uint8_t count;
    CustomTgEntry items[kCustomTgMax];
} __attribute__((packed));

const DmrServerPreset kBuiltinServers[kBuiltinServerCount] = {
    {"BM 4602", "4602.master.brandmeister.network", 62031u, "passw0rd", true},
    {"NRL DMR", "dmr.nrlptt.com",                   62031u, "passw0rd", true},
};

const DmrTgPreset kBuiltinTgs[kBuiltinTgCount] = {
    {91u,    false, "WW 91",   true},
    {46001u, false, "CN 46001", true},
    {46025u, false, "TG 46025", true},
    {4601u,  false, "TG 4601",  true},
};

bool s_presets_loaded = false;
char s_builtin_srv_pass[kBuiltinServerCount][DMR_PASSWORD_MAX + 1] = {};
size_t s_custom_srv_count = 0u;
CustomServerEntry s_custom_srvs[kCustomServerMax] = {};
size_t s_custom_tg_count = 0u;
CustomTgEntry s_custom_tgs[kCustomTgMax] = {};

constexpr size_t kFrameSamples = 160u;     // 20 ms @ 8 kHz
constexpr size_t kTxRingSamples = 4096u;   // 512 ms PSRAM TX ring
constexpr uint32_t kPingIntervalMs = 5000u;
constexpr uint32_t kPingTimeoutMs = 20000u;
constexpr uint32_t kAuthTimeoutMs = 4000u;
constexpr uint32_t kReconnectDelayMs = 5000u;
constexpr uint32_t kRxHangMs = 450u;
constexpr uint32_t kTaskStackBytes = 24576u; // encode() needs ~13.3 KB local stack

struct PersistBlob {
    uint32_t magic;
    uint8_t version;
    char host[DMR_HOST_MAX + 1];
    uint16_t port;
    char password[DMR_PASSWORD_MAX + 1];
    uint32_t dmr_id;
    uint8_t essid;
    uint32_t tg_id;
    uint8_t private_call;
    uint8_t slot;
    uint8_t color_code;
    uint32_t rx_freq_hz;
    uint32_t tx_freq_hz;
    char options[DMR_OPTIONS_MAX + 1];
    uint8_t open_quant;
    uint8_t ns_enabled;
    char callsign[16];      // appended: independent DMR callsign
} __attribute__((packed));

enum class LinkState : uint8_t {
    Idle = 0,
    Connecting,
    WaitLoginAck,
    WaitAuthAck,
    WaitCfgAck,
    Online,
    AuthFailed,
};

// All heavy buffers live in PSRAM: 0 bytes of internal DRAM for xombe state.
NRL_PSRAM_BSS xombe_enc_mem s_enc_mem;
NRL_PSRAM_BSS xombe_dec_mem s_dec_mem;
NRL_PSRAM_BSS int16_t s_tx_ring[kTxRingSamples];
volatile size_t s_tx_ring_head = 0u;
volatile size_t s_tx_ring_tail = 0u;

SemaphoreHandle_t s_cfg_mutex = nullptr;
StaticSemaphore_t s_cfg_mutex_buf;
TaskHandle_t s_task = nullptr;
bool s_initialized = false;
bool s_cfg_loaded = false;

DmrConfig s_cfg = {};
std::atomic<bool> s_runtime_active{false};
std::atomic<bool> s_soft_ptt_held{false};
std::atomic<bool> s_reconnect_req{false};
std::atomic<bool> s_tg4000_req{false};

// Live status (written by dmrTask, read under s_cfg_mutex or atomics)
LinkState s_link_state = LinkState::Idle;
bool s_rx_active = false;
bool s_tx_active = false;
uint32_t s_rx_src_id = 0u;
uint32_t s_rx_dst_id = 0u;
uint8_t s_rx_slot = 0u;
bool s_rx_private = false;
uint32_t s_rx_stream_id = 0u;
uint8_t s_rx_last_seq = 0u;
bool s_rx_have_seq = false;
uint32_t s_rx_last_pkt_ms = 0u;
uint32_t s_rx_frames = 0u;
uint32_t s_tx_frames = 0u;
uint32_t s_rx_lost = 0u;
uint32_t s_enc_last_us = 0u;
uint32_t s_enc_max_us = 0u;
uint32_t s_dec_last_us = 0u;
uint32_t s_dec_max_us = 0u;

int s_sock = -1;
bool s_sock_via_4g = false;
struct sockaddr_in s_server_addr = {};
bool s_server_resolved = false;
uint32_t s_state_since_ms = 0u;
uint32_t s_last_ping_tx_ms = 0u;
uint32_t s_last_pong_rx_ms = 0u;
uint32_t s_last_attempt_ms = 0u;
uint8_t s_auth_salt[4] = {};

xombe_enc *s_enc = nullptr;
xombe_dec *s_dec = nullptr;
uint8_t s_tx_ambe_buf[3][DMR_AMBE_BYTES];
uint8_t s_tx_ambe_count = 0u;
uint8_t s_tx_seq = 0u;
uint8_t s_tx_voice_seq = 0u;
uint32_t s_tx_stream_id = 0u;

inline uint32_t nowMs()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

inline bool elapsedAtLeast(const uint32_t now, const uint32_t since, const uint32_t limit_ms)
{
    return static_cast<int32_t>(now - since) >= static_cast<int32_t>(limit_ms);
}

void ensureMutex()
{
    if (s_cfg_mutex == nullptr) {
        s_cfg_mutex = xSemaphoreCreateMutexStatic(&s_cfg_mutex_buf);
    }
}

void lockCfg()
{
    ensureMutex();
    if (s_cfg_mutex != nullptr) {
        xSemaphoreTake(s_cfg_mutex, portMAX_DELAY);
    }
}

void unlockCfg()
{
    if (s_cfg_mutex != nullptr) {
        xSemaphoreGive(s_cfg_mutex);
    }
}

void normalizeDmrCallsign(const char *src, char *dst, const size_t dst_size)
{
    if (dst == nullptr || dst_size == 0u) return;
    size_t n = 0u;
    if (src != nullptr) {
        for (size_t i = 0u; src[i] != '\0' && n + 1u < dst_size && n < 8u; ++i) {
            const unsigned char ch = static_cast<unsigned char>(src[i]);
            if (isalnum(ch)) {
                dst[n++] = static_cast<char>(toupper(ch));
            }
        }
    }
    dst[n] = '\0';
}

void defaultConfig(DmrConfig &cfg)
{
    memset(&cfg, 0, sizeof(cfg));
    const ExternalRadioConfig *radio = EXTERNAL_RADIO_GetConfig();
    if (radio != nullptr && radio->callsign[0] != '\0' &&
        strcasecmp(radio->callsign, "NOCALL") != 0) {
        normalizeDmrCallsign(radio->callsign, cfg.callsign, sizeof(cfg.callsign));
    }
    snprintf(cfg.host, sizeof(cfg.host), "4602.master.brandmeister.network");
    cfg.port = 62031u;
    snprintf(cfg.password, sizeof(cfg.password), "passw0rd");
    cfg.dmr_id = 0u;
    cfg.essid = 1u;
    cfg.tg_id = 46001u;
    cfg.private_call = false;
    cfg.slot = 2u;
    cfg.color_code = 1u;
    cfg.rx_freq_hz = 438500000u;
    cfg.tx_freq_hz = 438500000u;
    cfg.options[0] = '\0';
    cfg.open_quant = false;
    cfg.ns_enabled = true;
}

uint32_t computeRepeaterId(const DmrConfig &cfg)
{
    if (cfg.dmr_id == 0u) {
        return 0u;
    }
    if (cfg.essid > 0u && cfg.essid <= 99u && cfg.dmr_id < 10000000u) {
        return cfg.dmr_id * 100u + cfg.essid;
    }
    return cfg.dmr_id;
}

void loadConfig()
{
    if (s_cfg_loaded) {
        return;
    }
    s_cfg_loaded = true;
    defaultConfig(s_cfg);

    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    PersistBlob blob = {};
    size_t len = sizeof(blob);
    if (nvs_get_blob(h, kNvsKeyBlob, &blob, &len) == ESP_OK &&
        len >= offsetof(PersistBlob, callsign) &&
        blob.magic == kPersistMagic &&
        blob.version == kPersistVersion) {
        memcpy(s_cfg.host, blob.host, sizeof(s_cfg.host));
        s_cfg.host[DMR_HOST_MAX] = '\0';
        s_cfg.port = blob.port != 0u ? blob.port : 62031u;
        memcpy(s_cfg.password, blob.password, sizeof(s_cfg.password));
        s_cfg.password[DMR_PASSWORD_MAX] = '\0';
        s_cfg.dmr_id = blob.dmr_id;
        s_cfg.essid = blob.essid <= 99u ? blob.essid : 0u;
        s_cfg.tg_id = blob.tg_id != 0u ? blob.tg_id : 46001u;
        s_cfg.private_call = blob.private_call != 0u;
        s_cfg.slot = (blob.slot == 1u) ? 1u : 2u;
        s_cfg.color_code = (blob.color_code >= 1u && blob.color_code <= 15u) ? blob.color_code : 1u;
        s_cfg.rx_freq_hz = blob.rx_freq_hz != 0u ? blob.rx_freq_hz : 438500000u;
        s_cfg.tx_freq_hz = blob.tx_freq_hz != 0u ? blob.tx_freq_hz : 438500000u;
        memcpy(s_cfg.options, blob.options, sizeof(s_cfg.options));
        s_cfg.options[DMR_OPTIONS_MAX] = '\0';
        s_cfg.open_quant = blob.open_quant != 0u;
        s_cfg.ns_enabled = blob.ns_enabled != 0u;
        if (len >= offsetof(PersistBlob, callsign) + sizeof(blob.callsign)) {
            blob.callsign[sizeof(blob.callsign) - 1u] = '\0';
            normalizeDmrCallsign(blob.callsign, s_cfg.callsign, sizeof(s_cfg.callsign));
        }
    }
    nvs_close(h);
}

void loadPresetsLocked()
{
    if (s_presets_loaded) {
        return;
    }
    s_presets_loaded = true;
    s_custom_srv_count = 0u;
    s_custom_tg_count = 0u;
    for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
        snprintf(s_builtin_srv_pass[i], sizeof(s_builtin_srv_pass[i]), "%s",
                 kBuiltinServers[i].password);
    }
    // Seed matching built-in server password from active config on first upgrade
    for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
        if (strcasecmp(kBuiltinServers[i].host, s_cfg.host) == 0 &&
            kBuiltinServers[i].port == s_cfg.port && s_cfg.password[0] != '\0') {
            snprintf(s_builtin_srv_pass[i], sizeof(s_builtin_srv_pass[i]), "%.*s",
                     DMR_PASSWORD_MAX, s_cfg.password);
        }
    }
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    CustomServerBlob sb = {};
    size_t slen = sizeof(sb);
    if (nvs_get_blob(h, kNvsKeySrvs, &sb, &slen) == ESP_OK &&
        slen >= sizeof(CustomServerBlob) && sb.magic == kSrvPresetMagic) {
        for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
            memcpy(s_builtin_srv_pass[i], sb.builtin_passwords[i], sizeof(s_builtin_srv_pass[i]));
            s_builtin_srv_pass[i][DMR_PASSWORD_MAX] = '\0';
        }
        const size_t n = sb.count <= kCustomServerMax ? sb.count : kCustomServerMax;
        for (size_t i = 0u; i < n; ++i) {
            s_custom_srvs[i] = sb.items[i];
            s_custom_srvs[i].name[DMR_SERVER_NAME_MAX] = '\0';
            s_custom_srvs[i].host[DMR_HOST_MAX] = '\0';
            s_custom_srvs[i].password[DMR_PASSWORD_MAX] = '\0';
            if (s_custom_srvs[i].port == 0u) s_custom_srvs[i].port = 62031u;
        }
        s_custom_srv_count = n;
    }
    CustomTgBlob tb = {};
    size_t tlen = sizeof(tb);
    if (nvs_get_blob(h, kNvsKeyTgs, &tb, &tlen) == ESP_OK &&
        tlen >= sizeof(CustomTgBlob) && tb.magic == kTgPresetMagic) {
        const size_t n = tb.count <= kCustomTgMax ? tb.count : kCustomTgMax;
        for (size_t i = 0u; i < n; ++i) {
            s_custom_tgs[i] = tb.items[i];
            s_custom_tgs[i].name[DMR_TG_NAME_MAX] = '\0';
        }
        s_custom_tg_count = n;
    }
    nvs_close(h);
}

bool persistServerPresetsLocked()
{
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    CustomServerBlob sb = {};
    sb.magic = kSrvPresetMagic;
    sb.count = static_cast<uint8_t>(s_custom_srv_count);
    for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
        memcpy(sb.builtin_passwords[i], s_builtin_srv_pass[i], sizeof(sb.builtin_passwords[i]));
    }
    for (size_t i = 0u; i < s_custom_srv_count && i < kCustomServerMax; ++i) {
        sb.items[i] = s_custom_srvs[i];
    }
    const bool ok = (nvs_set_blob(h, kNvsKeySrvs, &sb, sizeof(sb)) == ESP_OK) &&
                    (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    return ok;
}

bool persistTgPresetsLocked()
{
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    CustomTgBlob tb = {};
    tb.magic = kTgPresetMagic;
    tb.count = static_cast<uint8_t>(s_custom_tg_count);
    for (size_t i = 0u; i < s_custom_tg_count && i < kCustomTgMax; ++i) {
        tb.items[i] = s_custom_tgs[i];
    }
    const bool ok = (nvs_set_blob(h, kNvsKeyTgs, &tb, sizeof(tb)) == ESP_OK) &&
                    (nvs_commit(h) == ESP_OK);
    nvs_close(h);
    return ok;
}

void persistConfigLocked()
{
    nvs_handle_t h = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    PersistBlob blob = {};
    blob.magic = kPersistMagic;
    blob.version = kPersistVersion;
    memcpy(blob.host, s_cfg.host, sizeof(blob.host));
    blob.port = s_cfg.port;
    memcpy(blob.password, s_cfg.password, sizeof(blob.password));
    blob.dmr_id = s_cfg.dmr_id;
    blob.essid = s_cfg.essid;
    blob.tg_id = s_cfg.tg_id;
    blob.private_call = s_cfg.private_call ? 1u : 0u;
    blob.slot = s_cfg.slot;
    blob.color_code = s_cfg.color_code;
    blob.rx_freq_hz = s_cfg.rx_freq_hz;
    blob.tx_freq_hz = s_cfg.tx_freq_hz;
    memcpy(blob.options, s_cfg.options, sizeof(blob.options));
    blob.open_quant = s_cfg.open_quant ? 1u : 0u;
    blob.ns_enabled = s_cfg.ns_enabled ? 1u : 0u;
    memcpy(blob.callsign, s_cfg.callsign, sizeof(blob.callsign));
    if (nvs_set_blob(h, kNvsKeyBlob, &blob, sizeof(blob)) == ESP_OK) {
        (void)nvs_commit(h);
    }
    nvs_close(h);
}

const char *linkStateText(const LinkState st)
{
    switch (st) {
        case LinkState::Connecting:   return "CONNECTING";
        case LinkState::WaitLoginAck: return "LOGIN";
        case LinkState::WaitAuthAck:  return "AUTH";
        case LinkState::WaitCfgAck:   return "CONFIG";
        case LinkState::Online:       return "ONLINE";
        case LinkState::AuthFailed:   return "AUTH_FAIL";
        case LinkState::Idle:
        default:                      return "IDLE";
    }
}

void applyAudioRoutes(const bool active)
{
    const bool bt = NRL_BtHfp_IsConnected();
    AudioRouter_SetRoute(AUDIO_SRC_MIC, AUDIO_SINK_DMR_UPLINK, active);
    AudioRouter_SetRoute(AUDIO_SRC_BT_HFP_MIC, AUDIO_SINK_DMR_UPLINK, active);
    AudioRouter_SetRoute(AUDIO_SRC_DMR_DOWNLINK, AUDIO_SINK_SPEAKER, active && !bt);
    AudioRouter_SetRoute(AUDIO_SRC_DMR_DOWNLINK, AUDIO_SINK_BT_HFP, active && bt);
}

void clearTxRing()
{
    s_tx_ring_head = 0u;
    s_tx_ring_tail = 0u;
}

size_t txRingAvailable()
{
    const size_t h = s_tx_ring_head;
    const size_t t = s_tx_ring_tail;
    return (h >= t) ? (h - t) : (kTxRingSamples - t + h);
}

bool txRingPop(int16_t *dst, const size_t count)
{
    if (txRingAvailable() < count) {
        return false;
    }
    size_t t = s_tx_ring_tail;
    for (size_t i = 0; i < count; ++i) {
        dst[i] = s_tx_ring[t];
        t = (t + 1u) % kTxRingSamples;
    }
    s_tx_ring_tail = t;
    return true;
}

void dmrUplinkSinkWrite(uint8_t source_id,
                        const int16_t *samples,
                        size_t sample_count,
                        void *)
{
    if (samples == nullptr || sample_count == 0u ||
        !s_runtime_active.load(std::memory_order_relaxed)) {
        return;
    }
    const bool bt = NRL_BtHfp_IsConnected();
    if (bt && source_id == AUDIO_SRC_MIC) {
        return;
    }
    if (!DMR_PttActive()) {
        return;
    }
    size_t h = s_tx_ring_head;
    const size_t t = s_tx_ring_tail;
    for (size_t i = 0; i < sample_count; ++i) {
        const size_t next = (h + 1u) % kTxRingSamples;
        if (next == t) {
            break; // ring full; drop excess
        }
        s_tx_ring[h] = samples[i];
        h = next;
    }
    s_tx_ring_head = h;
}

void sendUdp(const uint8_t *data, const size_t len)
{
    if (s_sock < 0 || !s_server_resolved || data == nullptr || len == 0u) {
        return;
    }
    if (s_sock_via_4g) {
        (void)CELLULAR_4G_SocketSend(s_sock, data, len);
    } else {
        (void)sendto(s_sock, data, len, 0,
                     reinterpret_cast<const struct sockaddr *>(&s_server_addr),
                     sizeof(s_server_addr));
    }
}

void stopRxPlayback()
{
    if (!s_rx_active) {
        return;
    }
    s_rx_active = false;
    s_rx_have_seq = false;
    STATUS_IO_SetDmrPttActive(false);
    AudioFocus_NotifyVoiceEnd();
    ESP_LOGI(TAG, "RX end (src=%lu dst=%lu)",
             static_cast<unsigned long>(s_rx_src_id),
             static_cast<unsigned long>(s_rx_dst_id));
}

void closeSocket(const bool send_logout)
{
    stopRxPlayback();
    s_tx_active = false;
    s_tx_ambe_count = 0u;
    if (s_sock >= 0) {
        if (send_logout && s_link_state == LinkState::Online) {
            lockCfg();
            const uint32_t rid = computeRepeaterId(s_cfg);
            unlockCfg();
            if (rid != 0u) {
                uint8_t cl[DMR_RPTCL_SIZE];
                DmrProtocol_BuildRptcl(rid, cl);
                sendUdp(cl, sizeof(cl));
            }
        }
        if (s_sock_via_4g) {
            CELLULAR_4G_SocketClose(s_sock);
        } else {
            close(s_sock);
        }
        s_sock = -1;
        s_sock_via_4g = false;
    }
    s_server_resolved = false;
    s_link_state = LinkState::Idle;
}

void startRxPlayback(const DmrDataPacket &pkt)
{
    if (!s_rx_active) {
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
        if (!ES8311_IsReady() || !AUDIO_IsPassthroughRunning()) {
            (void)ES8311_SetReceiveMode();
        }
#endif
        const bool bt = NRL_BtHfp_IsConnected();
        AudioRouter_SetRoute(AUDIO_SRC_DMR_DOWNLINK, AUDIO_SINK_SPEAKER, !bt);
        AudioRouter_SetRoute(AUDIO_SRC_DMR_DOWNLINK, AUDIO_SINK_BT_HFP, bt);
        AudioFocus_NotifyVoiceStart();
        STATUS_IO_SetDmrPttActive(true);
        s_dec = xombe_dec_init(&s_dec_mem, XOMBE_DMR);
        s_rx_active = true;
        ESP_LOGI(TAG, "RX start src=%lu dst=%lu slot=%u %s",
                 static_cast<unsigned long>(pkt.src_id),
                 static_cast<unsigned long>(pkt.dst_id),
                 static_cast<unsigned>(pkt.slot),
                 pkt.private_call ? "PRIV" : "TG");
    }
    s_rx_src_id = pkt.src_id;
    s_rx_dst_id = pkt.dst_id;
    s_rx_slot = pkt.slot;
    s_rx_private = pkt.private_call;
    s_rx_stream_id = pkt.stream_id;
    s_rx_last_pkt_ms = nowMs();
    if (pkt.src_id != 0u) {
        char cs[16] = {};
        (void)DMR_Dir_Lookup(pkt.src_id, cs, sizeof(cs));
    }
}

void decodeAndPushAmbe(const uint8_t ambe[DMR_AMBE_BYTES], const unsigned flags)
{
    if (s_dec == nullptr) {
        s_dec = xombe_dec_init(&s_dec_mem, XOMBE_DMR);
        if (s_dec == nullptr) {
            return;
        }
    }
    int16_t pcm[kFrameSamples];
    const int64_t t0 = esp_timer_get_time();
    (void)xombe_dec_frame(s_dec, ambe, flags, pcm);
    const uint32_t elapsed = static_cast<uint32_t>(esp_timer_get_time() - t0);
    s_dec_last_us = elapsed;
    if (elapsed > s_dec_max_us) {
        s_dec_max_us = elapsed;
    }
    if ((flags & XOMBE_FLAG_LOST) != 0u) {
        ++s_rx_lost;
    } else {
        ++s_rx_frames;
    }
    AudioRouter_PushFrame(AUDIO_SRC_DMR_DOWNLINK, 8000u, pcm, kFrameSamples);
}

void handleIncomingDmrd(const DmrDataPacket &pkt)
{
    // Ignore downlink while we are actively transmitting half-duplex.
    if (s_tx_active) {
        return;
    }
    // Check slot filter (accept matching configured slot; if RX already active
    // on a stream, accept matching stream_id).
    lockCfg();
    const uint8_t my_slot = s_cfg.slot;
    unlockCfg();
    if (pkt.slot != my_slot) {
        return;
    }

    if (pkt.frame_type == DMR_BITS_FT_DSYNC) {
        if (pkt.voice_seq_or_dtype == DMR_DT_VOICE_LC_HEADER) {
            if (!s_rx_active || pkt.stream_id != s_rx_stream_id) {
                s_rx_have_seq = false;
                startRxPlayback(pkt);
            } else {
                s_rx_last_pkt_ms = nowMs();
            }
        } else if (pkt.voice_seq_or_dtype == DMR_DT_TERMINATOR_WITH_LC) {
            if (s_rx_active && pkt.stream_id == s_rx_stream_id) {
                stopRxPlayback();
            }
        }
        return;
    }

    if (pkt.frame_type == DMR_BITS_FT_VOICE || pkt.frame_type == DMR_BITS_FT_VSYNC) {
        if (!s_rx_active || pkt.stream_id != s_rx_stream_id) {
            s_rx_have_seq = false;
            startRxPlayback(pkt);
        } else {
            s_rx_last_pkt_ms = nowMs();
        }

        // Conceal small packet gaps (up to 3 missed 60 ms bursts) smoothly.
        if (s_rx_have_seq) {
            const uint8_t diff = static_cast<uint8_t>(pkt.seq - s_rx_last_seq);
            if (diff > 1u && diff <= 4u) {
                const uint8_t missed = static_cast<uint8_t>(diff - 1u);
                for (uint8_t m = 0; m < missed; ++m) {
                    decodeAndPushAmbe(nullptr, XOMBE_FLAG_LOST);
                    decodeAndPushAmbe(nullptr, XOMBE_FLAG_LOST);
                    decodeAndPushAmbe(nullptr, XOMBE_FLAG_LOST);
                }
            }
        }
        s_rx_last_seq = pkt.seq;
        s_rx_have_seq = true;

        uint8_t a0[DMR_AMBE_BYTES];
        uint8_t a1[DMR_AMBE_BYTES];
        uint8_t a2[DMR_AMBE_BYTES];
        DmrProtocol_UnpackVoiceBurst(pkt.burst, a0, a1, a2);
        decodeAndPushAmbe(a0, 0u);
        decodeAndPushAmbe(a1, 0u);
        decodeAndPushAmbe(a2, 0u);
    }
}

void sendRptcAndOptions(const DmrConfig &cfg, const uint32_t rid)
{
    double lat = 0.0, lon = 0.0;
    (void)APRS_SERVICE_GetOwnPosition(&lat, &lon, nullptr);

    DmrRptcParams p = {};
    p.repeater_id = rid;
    snprintf(p.callsign, sizeof(p.callsign), "%s",
             cfg.callsign[0] != '\0' ? cfg.callsign : "N0CALL");
    p.rx_freq_hz = cfg.rx_freq_hz;
    p.tx_freq_hz = cfg.tx_freq_hz;
    p.power_w = 1u;
    p.color_code = cfg.color_code;
    p.latitude = lat;
    p.longitude = lon;
    p.height_m = 0;
    snprintf(p.location, sizeof(p.location), "NRL-ESP32");
    snprintf(p.description, sizeof(p.description), "NRL-ESP32 DMR");
    p.slots_mode = 4u; // simplex hotspot mode
    snprintf(p.url, sizeof(p.url), "https://nrlptt.com");
    snprintf(p.software_id, sizeof(p.software_id), "20260401_NRL-ESP32_%s", NRL_FIRMWARE_VERSION);
    snprintf(p.package_id, sizeof(p.package_id), "MMDVM_MMDVM_HS");

    uint8_t rptc[DMR_RPTC_SIZE];
    DmrProtocol_BuildRptc(&p, rptc);
    sendUdp(rptc, sizeof(rptc));
}

void pollSocketRx(const DmrConfig &cfg, const uint32_t rid)
{
    if (s_sock < 0) {
        return;
    }
    uint8_t buf[128];
    for (int iter = 0; iter < 8; ++iter) {
        const ssize_t n = s_sock_via_4g
                              ? static_cast<ssize_t>(CELLULAR_4G_SocketRecv(s_sock, buf, sizeof(buf)))
                              : recvfrom(s_sock, buf, sizeof(buf), 0, nullptr, nullptr);
        if (n <= 0) {
            break;
        }
        const uint32_t now = nowMs();
        if (n >= static_cast<ssize_t>(DMR_DMRD_SIZE) && memcmp(buf, "DMRD", 4u) == 0) {
            if (s_link_state == LinkState::Online) {
                DmrDataPacket pkt = {};
                if (DmrProtocol_ParseDmrd(buf, static_cast<size_t>(n), &pkt)) {
                    handleIncomingDmrd(pkt);
                }
            }
            continue;
        }
        if (n >= 6 && memcmp(buf, "RPTACK", 6u) == 0) {
            if (s_link_state == LinkState::WaitLoginAck && n >= 10) {
                memcpy(s_auth_salt, &buf[6], 4u);
                uint8_t rptk[DMR_RPTK_SIZE];
                DmrProtocol_BuildRptk(rid, s_auth_salt, cfg.password, rptk);
                sendUdp(rptk, sizeof(rptk));
                s_link_state = LinkState::WaitAuthAck;
                s_state_since_ms = now;
                ESP_LOGI(TAG, "RPTL ACK -> sending RPTK");
            } else if (s_link_state == LinkState::WaitAuthAck) {
                sendRptcAndOptions(cfg, rid);
                s_link_state = LinkState::WaitCfgAck;
                s_state_since_ms = now;
                ESP_LOGI(TAG, "RPTK ACK -> sending RPTC");
            } else if (s_link_state == LinkState::WaitCfgAck) {
                s_link_state = LinkState::Online;
                s_last_pong_rx_ms = now;
                s_last_ping_tx_ms = now;
                if (cfg.options[0] != '\0') {
                    uint8_t rpto[80];
                    const size_t rpto_len = DmrProtocol_BuildRpto(rid, cfg.options, rpto, sizeof(rpto));
                    if (rpto_len > 0u) {
                        sendUdp(rpto, rpto_len);
                    }
                }
                ESP_LOGI(TAG, "ONLINE %s:%u id=%lu tg=%lu ts=%u cc=%u",
                         cfg.host, static_cast<unsigned>(cfg.port),
                         static_cast<unsigned long>(rid),
                         static_cast<unsigned long>(cfg.tg_id),
                         static_cast<unsigned>(cfg.slot),
                         static_cast<unsigned>(cfg.color_code));
            }
            continue;
        }
        if (n >= 6 && memcmp(buf, "MSTNAK", 6u) == 0) {
            ESP_LOGW(TAG, "MSTNAK from server (state=%s)", linkStateText(s_link_state));
            const bool auth_err = (s_link_state == LinkState::WaitAuthAck ||
                                   s_link_state == LinkState::WaitLoginAck);
            closeSocket(false);
            s_link_state = auth_err ? LinkState::AuthFailed : LinkState::Idle;
            s_last_attempt_ms = now;
            break;
        }
        if (n >= 7 && memcmp(buf, "MSTPONG", 7u) == 0) {
            s_last_pong_rx_ms = now;
            continue;
        }
        if (n >= 7 && memcmp(buf, "MSTPING", 7u) == 0) {
            uint8_t pong[DMR_RPTPING_SIZE];
            DmrProtocol_BuildRptpong(rid, pong);
            sendUdp(pong, sizeof(pong));
            s_last_pong_rx_ms = now;
            continue;
        }
        if (n >= 5 && memcmp(buf, "MSTCL", 5u) == 0) {
            ESP_LOGW(TAG, "MSTCL received, reconnecting");
            closeSocket(false);
            s_last_attempt_ms = now;
            break;
        }
    }
}

void sendDmrdLc(const DmrConfig &cfg, const uint32_t rid, const uint32_t dst_id,
                const bool priv, const uint8_t dtype, const uint32_t stream_id)
{
    DmrDataPacket pkt = {};
    pkt.seq = s_tx_seq++;
    pkt.src_id = cfg.dmr_id;
    pkt.dst_id = dst_id;
    pkt.repeater_id = rid;
    pkt.slot = cfg.slot;
    pkt.private_call = priv;
    pkt.frame_type = DMR_BITS_FT_DSYNC;
    pkt.voice_seq_or_dtype = dtype;
    pkt.stream_id = stream_id;
    DmrProtocol_BuildLcBurst(cfg.color_code, dtype, priv, cfg.dmr_id, dst_id, pkt.burst);
    uint8_t raw[DMR_DMRD_SIZE];
    DmrProtocol_BuildDmrd(&pkt, raw);
    sendUdp(raw, sizeof(raw));
}

void sendDmrdVoiceBurst(const DmrConfig &cfg, const uint32_t rid,
                        const uint32_t dst_id, const bool priv,
                        const uint32_t stream_id)
{
    DmrDataPacket pkt = {};
    pkt.seq = s_tx_seq++;
    pkt.src_id = cfg.dmr_id;
    pkt.dst_id = dst_id;
    pkt.repeater_id = rid;
    pkt.slot = cfg.slot;
    pkt.private_call = priv;
    pkt.frame_type = (s_tx_voice_seq == 0u) ? DMR_BITS_FT_VSYNC : DMR_BITS_FT_VOICE;
    pkt.voice_seq_or_dtype = s_tx_voice_seq;
    pkt.stream_id = stream_id;
    DmrProtocol_PackVoiceBurst(s_tx_voice_seq, cfg.color_code,
                               s_tx_ambe_buf[0], s_tx_ambe_buf[1], s_tx_ambe_buf[2],
                               pkt.burst);
    s_tx_voice_seq = static_cast<uint8_t>((s_tx_voice_seq + 1u) % 6u);
    uint8_t raw[DMR_DMRD_SIZE];
    DmrProtocol_BuildDmrd(&pkt, raw);
    sendUdp(raw, sizeof(raw));
}

void startTxCall(const DmrConfig &cfg, const uint32_t rid)
{
    stopRxPlayback();
    clearTxRing();
    xombe_enc_cfg ecfg;
    xombe_enc_cfg_default(&ecfg);
    ecfg.outputs = XOMBE_ENC_DMR;
    ecfg.ns = cfg.ns_enabled ? 1 : 0;
    ecfg.dmr_quant = cfg.open_quant ? XOMBE_ENC_QUANT_OPEN : XOMBE_ENC_QUANT_CLOSED;
    s_enc = xombe_enc_init(&s_enc_mem, &ecfg);
    s_tx_ambe_count = 0u;
    s_tx_voice_seq = 0u;
    s_tx_stream_id = esp_random();
    if (s_tx_stream_id == 0u) {
        s_tx_stream_id = 1u;
    }
    s_tx_active = true;
    // Send 2 Voice LC Header bursts so master/repeaters lock reliably.
    sendDmrdLc(cfg, rid, cfg.tg_id, cfg.private_call, DMR_DT_VOICE_LC_HEADER, s_tx_stream_id);
    sendDmrdLc(cfg, rid, cfg.tg_id, cfg.private_call, DMR_DT_VOICE_LC_HEADER, s_tx_stream_id);
    ESP_LOGI(TAG, "TX start src=%lu dst=%lu slot=%u %s",
             static_cast<unsigned long>(cfg.dmr_id),
             static_cast<unsigned long>(cfg.tg_id),
             static_cast<unsigned>(cfg.slot),
             cfg.private_call ? "PRIV" : "TG");
}

void feedEncoderAndSend(const DmrConfig &cfg, const uint32_t rid, const int16_t *pcm)
{
    if (s_enc == nullptr) {
        return;
    }
    uint8_t frame[DMR_AMBE_BYTES];
    const int64_t t0 = esp_timer_get_time();
    const int produced = xombe_enc_frame(s_enc, pcm, nullptr, frame, nullptr);
    const uint32_t elapsed = static_cast<uint32_t>(esp_timer_get_time() - t0);
    s_enc_last_us = elapsed;
    if (elapsed > s_enc_max_us) {
        s_enc_max_us = elapsed;
    }
    if (produced == 1) {
        memcpy(s_tx_ambe_buf[s_tx_ambe_count++], frame, DMR_AMBE_BYTES);
        ++s_tx_frames;
        if (s_tx_ambe_count >= 3u) {
            s_tx_ambe_count = 0u;
            sendDmrdVoiceBurst(cfg, rid, cfg.tg_id, cfg.private_call, s_tx_stream_id);
        }
    }
}

void finishTxCall(const DmrConfig &cfg, const uint32_t rid)
{
    if (!s_tx_active) {
        return;
    }
    // Flush encoder's 3-frame lookahead delay.
    if (s_enc != nullptr) {
        const int delay = xombe_enc_delay(s_enc);
        for (int i = 0; i < delay; ++i) {
            feedEncoderAndSend(cfg, rid, nullptr);
        }
    }
    // If a partial burst (1 or 2 AMBE frames) remains, pad with silence frames.
    if (s_tx_ambe_count > 0u) {
        uint8_t sil[DMR_AMBE_BYTES] = {};
        if (s_enc != nullptr) {
            (void)xombe_enc_frame(s_enc, nullptr, nullptr, sil, nullptr);
        }
        while (s_tx_ambe_count < 3u) {
            memcpy(s_tx_ambe_buf[s_tx_ambe_count++], sil, DMR_AMBE_BYTES);
        }
        s_tx_ambe_count = 0u;
        sendDmrdVoiceBurst(cfg, rid, cfg.tg_id, cfg.private_call, s_tx_stream_id);
    }
    // Send 2 Terminator with LC frames.
    sendDmrdLc(cfg, rid, cfg.tg_id, cfg.private_call, DMR_DT_TERMINATOR_WITH_LC, s_tx_stream_id);
    sendDmrdLc(cfg, rid, cfg.tg_id, cfg.private_call, DMR_DT_TERMINATOR_WITH_LC, s_tx_stream_id);
    s_tx_active = false;
    s_tx_ambe_count = 0u;
    clearTxRing();
    ESP_LOGI(TAG, "TX end");
}

void sendTg4000Disconnect(const DmrConfig &cfg, const uint32_t rid)
{
    if (s_link_state != LinkState::Online || s_tx_active) {
        return;
    }
    const uint32_t sid = esp_random() | 1u;
    sendDmrdLc(cfg, rid, 4000u, true, DMR_DT_VOICE_LC_HEADER, sid);
    // One short silence voice burst
    xombe_enc_cfg ecfg;
    xombe_enc_cfg_default(&ecfg);
    ecfg.outputs = XOMBE_ENC_DMR;
    xombe_enc *enc = xombe_enc_init(&s_enc_mem, &ecfg);
    uint8_t sil[DMR_AMBE_BYTES] = {};
    if (enc != nullptr) {
        (void)xombe_enc_frame(enc, nullptr, nullptr, sil, nullptr);
    }
    memcpy(s_tx_ambe_buf[0], sil, DMR_AMBE_BYTES);
    memcpy(s_tx_ambe_buf[1], sil, DMR_AMBE_BYTES);
    memcpy(s_tx_ambe_buf[2], sil, DMR_AMBE_BYTES);
    s_tx_voice_seq = 0u;
    sendDmrdVoiceBurst(cfg, rid, 4000u, true, sid);
    sendDmrdLc(cfg, rid, 4000u, true, DMR_DT_TERMINATOR_WITH_LC, sid);
    ESP_LOGI(TAG, "sent TG 4000 unlink");
}

bool tryStartConnect(const DmrConfig &cfg, const uint32_t rid)
{
    if (cfg.host[0] == '\0' || cfg.port == 0u || rid == 0u) {
        return false;
    }
    if (!nrlNetworkConnected()) {
        return false;
    }
    s_link_state = LinkState::Connecting;
    const bool use_4g = CELLULAR_4G_ShouldUseForTraffic();
    if (use_4g) {
        const int h = CELLULAR_4G_SocketOpen(false, cfg.host, cfg.port, 6000u);
        if (h < 0) {
            ESP_LOGW(TAG, "4G UDP open failed for %s:%u", cfg.host, static_cast<unsigned>(cfg.port));
            s_link_state = LinkState::Idle;
            return false;
        }
        s_sock = h;
        s_sock_via_4g = true;
        s_server_resolved = true;
    } else {
        struct addrinfo hints = {};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        struct addrinfo *res = nullptr;
        char port_str[8];
        snprintf(port_str, sizeof(port_str), "%u", static_cast<unsigned>(cfg.port));
        if (getaddrinfo(cfg.host, port_str, &hints, &res) != 0 || res == nullptr) {
            ESP_LOGW(TAG, "DNS resolve failed for %s", cfg.host);
            s_link_state = LinkState::Idle;
            return false;
        }
        memset(&s_server_addr, 0, sizeof(s_server_addr));
        memcpy(&s_server_addr, res->ai_addr, sizeof(struct sockaddr_in));
        freeaddrinfo(res);
        s_server_resolved = true;

        s_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (s_sock < 0) {
            s_server_resolved = false;
            s_link_state = LinkState::Idle;
            return false;
        }
        const int flags = fcntl(s_sock, F_GETFL, 0);
        if (flags >= 0) {
            (void)fcntl(s_sock, F_SETFL, flags | O_NONBLOCK);
        }
        s_sock_via_4g = false;
    }

    uint8_t rptl[DMR_RPTL_SIZE];
    DmrProtocol_BuildRptl(rid, rptl);
    sendUdp(rptl, sizeof(rptl));
    s_link_state = LinkState::WaitLoginAck;
    s_state_since_ms = nowMs();
    ESP_LOGI(TAG, "connecting %s:%u via %s (repeater_id=%lu)",
             cfg.host, static_cast<unsigned>(cfg.port),
             s_sock_via_4g ? "4G" : "WiFi/LAN",
             static_cast<unsigned long>(rid));
    return true;
}

void dmrTask(void *)
{
    bool prev_active = false;
    for (;;) {
        const bool active = s_runtime_active.load(std::memory_order_relaxed);
        if (!active) {
            if (prev_active) {
                closeSocket(true);
                applyAudioRoutes(false);
                clearTxRing();
                prev_active = false;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (!prev_active) {
            applyAudioRoutes(true);
            prev_active = true;
            s_last_attempt_ms = 0u;
        }

        if (s_reconnect_req.exchange(false, std::memory_order_relaxed)) {
            closeSocket(true);
            s_last_attempt_ms = 0u;
        }

        DmrConfig cfg = {};
        lockCfg();
        cfg = s_cfg;
        unlockCfg();
        const uint32_t rid = computeRepeaterId(cfg);
        uint32_t now = nowMs();

        // Connection / handshake / keepalive state machine
        if (s_sock < 0) {
            if (rid != 0u && cfg.host[0] != '\0' && nrlNetworkConnected()) {
                if (s_last_attempt_ms == 0u || elapsedAtLeast(now, s_last_attempt_ms, kReconnectDelayMs)) {
                    s_last_attempt_ms = now;
                    (void)tryStartConnect(cfg, rid);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        if (s_sock >= 0 &&
            (s_sock_via_4g != CELLULAR_4G_ShouldUseForTraffic() ||
             (s_sock_via_4g && !CELLULAR_4G_SocketIsOpen(s_sock)))) {
            ESP_LOGI(TAG, "network route changed, reconnecting DMR socket");
            closeSocket(true);
            s_last_attempt_ms = 0u;
        }

        pollSocketRx(cfg, rid);
        now = nowMs();

        if (s_sock >= 0) {
            if (s_link_state == LinkState::WaitLoginAck ||
                s_link_state == LinkState::WaitAuthAck ||
                s_link_state == LinkState::WaitCfgAck) {
                if (elapsedAtLeast(now, s_state_since_ms, kAuthTimeoutMs)) {
                    ESP_LOGW(TAG, "handshake timeout in state %s", linkStateText(s_link_state));
                    closeSocket(false);
                    s_last_attempt_ms = now;
                }
            } else if (s_link_state == LinkState::Online) {
                if (elapsedAtLeast(now, s_last_ping_tx_ms, kPingIntervalMs)) {
                    uint8_t ping[DMR_RPTPING_SIZE];
                    DmrProtocol_BuildRptping(rid, ping);
                    sendUdp(ping, sizeof(ping));
                    s_last_ping_tx_ms = now;
                }
                if (elapsedAtLeast(now, s_last_pong_rx_ms, kPingTimeoutMs)) {
                    ESP_LOGW(TAG, "MSTPONG timeout, reconnecting");
                    closeSocket(false);
                    s_last_attempt_ms = now;
                }
            }
        }

        // RX hang timer
        if (s_rx_active && elapsedAtLeast(now, s_rx_last_pkt_ms, kRxHangMs)) {
            stopRxPlayback();
        }

        // TG 4000 quick unlink request
        if (s_tg4000_req.exchange(false, std::memory_order_relaxed)) {
            sendTg4000Disconnect(cfg, rid);
        }

        // TX half-duplex encoding path
        if (s_link_state == LinkState::Online) {
            const bool ptt = DMR_PttActive();
            if (ptt && !s_tx_active) {
                startTxCall(cfg, rid);
            } else if (!ptt && s_tx_active) {
                finishTxCall(cfg, rid);
            }
            if (s_tx_active) {
                int16_t pcm[kFrameSamples];
                int max_burst = 3;
                while (max_burst-- > 0 && txRingPop(pcm, kFrameSamples)) {
                    feedEncoderAndSend(cfg, rid, pcm);
                }
            }
        } else if (s_tx_active) {
            s_tx_active = false;
            clearTxRing();
        }

        vTaskDelay(pdMS_TO_TICKS(s_tx_active || s_rx_active ? 10 : 25));
    }
}

} // namespace

extern "C" bool DMR_Init(void)
{
    ensureMutex();
    loadConfig();
    if (s_initialized) {
        return true;
    }
    DMR_Dir_Init();
    if (!AudioRouter_RegisterSink(AUDIO_SINK_DMR_UPLINK, 8000u, dmrUplinkSinkWrite, nullptr)) {
        ESP_LOGE(TAG, "failed to register AUDIO_SINK_DMR_UPLINK");
        return false;
    }
    // 24 KB PSRAM stack covers xombe encode()'s ~13.3 KB stack frame with margin
    // while keeping internal DRAM completely untouched.
    if (xTaskCreatePinnedToCoreWithCaps(dmrTask, "dmr", kTaskStackBytes, nullptr, 4,
                                        &s_task, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        ESP_LOGE(TAG, "failed to create DMR PSRAM task");
        s_task = nullptr;
        return false;
    }
    s_initialized = true;
    ESP_LOGI(TAG, "init ok (xombe enc=%uB dec=%uB PSRAM)",
             static_cast<unsigned>(xombe_enc_size()),
             static_cast<unsigned>(xombe_dec_size()));
    return true;
}

extern "C" void DMR_SetRuntimeActive(const bool active)
{
    loadConfig();
    s_runtime_active.store(active, std::memory_order_relaxed);
    if (!active) {
        s_soft_ptt_held.store(false, std::memory_order_relaxed);
    }
}

extern "C" bool DMR_IsRuntimeActive(void)
{
    return s_runtime_active.load(std::memory_order_relaxed);
}

extern "C" void DMR_GetConfig(DmrConfig *out)
{
    if (out == nullptr) {
        return;
    }
    loadConfig();
    lockCfg();
    *out = s_cfg;
    unlockCfg();
}

extern "C" bool DMR_SetConfig(const DmrConfig *cfg, const bool persist)
{
    if (cfg == nullptr) {
        return false;
    }
    loadConfig();
    lockCfg();
    DmrConfig next = *cfg;
    normalizeDmrCallsign(next.callsign, next.callsign, sizeof(next.callsign));
    next.host[DMR_HOST_MAX] = '\0';
    next.password[DMR_PASSWORD_MAX] = '\0';
    next.options[DMR_OPTIONS_MAX] = '\0';
    if (next.port == 0u) next.port = 62031u;
    if (next.essid > 99u) next.essid = 99u;
    if (next.slot != 1u && next.slot != 2u) next.slot = 2u;
    if (next.color_code < 1u || next.color_code > 15u) next.color_code = 1u;
    if (next.rx_freq_hz == 0u) next.rx_freq_hz = 438500000u;
    if (next.tx_freq_hz == 0u) next.tx_freq_hz = 438500000u;

    const bool need_reconnect =
        strcmp(s_cfg.callsign, next.callsign) != 0 ||
        strcmp(s_cfg.host, next.host) != 0 ||
        s_cfg.port != next.port ||
        strcmp(s_cfg.password, next.password) != 0 ||
        s_cfg.dmr_id != next.dmr_id ||
        s_cfg.essid != next.essid ||
        s_cfg.color_code != next.color_code ||
        s_cfg.rx_freq_hz != next.rx_freq_hz ||
        s_cfg.tx_freq_hz != next.tx_freq_hz ||
        strcmp(s_cfg.options, next.options) != 0;

    s_cfg = next;
    if (persist) {
        persistConfigLocked();
        // Keep matching server preset's saved password in sync automatically.
        loadPresetsLocked();
        bool preset_dirty = false;
        for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
            if (strcasecmp(kBuiltinServers[i].host, s_cfg.host) == 0 &&
                kBuiltinServers[i].port == s_cfg.port &&
                strcmp(s_builtin_srv_pass[i], s_cfg.password) != 0) {
                snprintf(s_builtin_srv_pass[i], sizeof(s_builtin_srv_pass[i]), "%.*s",
                         DMR_PASSWORD_MAX, s_cfg.password);
                preset_dirty = true;
            }
        }
        for (size_t i = 0u; i < s_custom_srv_count; ++i) {
            if (strcasecmp(s_custom_srvs[i].host, s_cfg.host) == 0 &&
                s_custom_srvs[i].port == s_cfg.port &&
                strcmp(s_custom_srvs[i].password, s_cfg.password) != 0) {
                snprintf(s_custom_srvs[i].password, sizeof(s_custom_srvs[i].password), "%.*s",
                         DMR_PASSWORD_MAX, s_cfg.password);
                preset_dirty = true;
            }
        }
        if (preset_dirty) {
            (void)persistServerPresetsLocked();
        }
    }
    unlockCfg();

    if (need_reconnect && s_runtime_active.load(std::memory_order_relaxed)) {
        s_reconnect_req.store(true, std::memory_order_relaxed);
    }
    CONFIG_NOTIFY_Bump();
    return true;
}

extern "C" void DMR_GetLinkStatus(DmrLinkStatus *out)
{
    if (out == nullptr) {
        return;
    }
    memset(out, 0, sizeof(*out));
    loadConfig();
    lockCfg();
    const uint32_t rid = computeRepeaterId(s_cfg);
    out->configured = (s_cfg.host[0] != '\0' && rid != 0u);
    out->repeater_id = rid;
    unlockCfg();
    out->active = s_runtime_active.load(std::memory_order_relaxed);
    out->connected = out->active && (s_link_state == LinkState::Online);
    out->receiving = s_rx_active;
    out->transmitting = s_tx_active;
    snprintf(out->state_text, sizeof(out->state_text), "%s",
             out->active ? linkStateText(s_link_state) : "OFF");
    out->rx_src_id = s_rx_src_id;
    if (s_rx_src_id != 0u) {
        (void)DMR_Dir_Lookup(s_rx_src_id, out->rx_callsign, sizeof(out->rx_callsign));
    }
    out->rx_dst_id = s_rx_dst_id;
    out->rx_slot = s_rx_slot;
    out->rx_private = s_rx_private;
    out->rx_frames = s_rx_frames;
    out->tx_frames = s_tx_frames;
    out->rx_lost = s_rx_lost;
    out->enc_last_us = s_enc_last_us;
    out->enc_max_us = s_enc_max_us;
    out->dec_last_us = s_dec_last_us;
    out->dec_max_us = s_dec_max_us;
}

extern "C" bool DMR_IsTransmitSelected(void)
{
    return s_runtime_active.load(std::memory_order_relaxed) &&
           ESPNOW_LINK_GetPttMode() == 3u;
}

extern "C" void DMR_SetPtt(const bool held)
{
    s_soft_ptt_held.store(held && s_runtime_active.load(std::memory_order_relaxed),
                          std::memory_order_relaxed);
}

extern "C" bool DMR_PttActive(void)
{
    if (!s_runtime_active.load(std::memory_order_relaxed)) {
        return false;
    }
    return s_soft_ptt_held.load(std::memory_order_relaxed) ||
           (ESPNOW_LINK_GetPttMode() == 3u && STATUS_IO_IsSqlActive());
}

extern "C" bool DMR_SendDisconnectTg4000(void)
{
    if (!s_runtime_active.load(std::memory_order_relaxed) ||
        s_link_state != LinkState::Online) {
        return false;
    }
    s_tg4000_req.store(true, std::memory_order_relaxed);
    return true;
}

extern "C" size_t DMR_GetServerPresets(DmrServerPreset *out, const size_t max_count)
{
    loadConfig();
    lockCfg();
    loadPresetsLocked();
    const size_t total = kBuiltinServerCount + s_custom_srv_count;
    if (out != nullptr && max_count > 0u) {
        size_t pos = 0u;
        for (size_t i = 0u; i < kBuiltinServerCount && pos < max_count; ++i) {
            DmrServerPreset &dst = out[pos++];
            dst = kBuiltinServers[i];
            snprintf(dst.password, sizeof(dst.password), "%.*s", DMR_PASSWORD_MAX,
                     s_builtin_srv_pass[i]);
        }
        for (size_t i = 0u; i < s_custom_srv_count && pos < max_count; ++i) {
            DmrServerPreset &dst = out[pos++];
            memset(&dst, 0, sizeof(dst));
            snprintf(dst.name, sizeof(dst.name), "%.*s", DMR_SERVER_NAME_MAX,
                     s_custom_srvs[i].name[0] != '\0' ? s_custom_srvs[i].name : s_custom_srvs[i].host);
            snprintf(dst.host, sizeof(dst.host), "%.*s", DMR_HOST_MAX, s_custom_srvs[i].host);
            dst.port = s_custom_srvs[i].port != 0u ? s_custom_srvs[i].port : 62031u;
            snprintf(dst.password, sizeof(dst.password), "%.*s", DMR_PASSWORD_MAX,
                     s_custom_srvs[i].password);
            dst.builtin = false;
        }
    }
    unlockCfg();
    return total;
}

extern "C" bool DMR_AddServerPreset(const char *name, const char *host,
                                    uint16_t port, const char *password)
{
    if (host == nullptr || host[0] == '\0') {
        return false;
    }
    if (port == 0u) {
        port = 62031u;
    }
    const char *pw = (password != nullptr) ? password : "";
    loadConfig();
    lockCfg();
    loadPresetsLocked();
    // If matching a built-in server, update its stored password
    for (size_t i = 0u; i < kBuiltinServerCount; ++i) {
        if (strcasecmp(kBuiltinServers[i].host, host) == 0 && kBuiltinServers[i].port == port) {
            if (pw[0] != '\0') {
                snprintf(s_builtin_srv_pass[i], sizeof(s_builtin_srv_pass[i]), "%.*s",
                         DMR_PASSWORD_MAX, pw);
                (void)persistServerPresetsLocked();
            }
            unlockCfg();
            CONFIG_NOTIFY_Bump();
            return true;
        }
    }
    // Update existing custom entry if host:port matches
    for (size_t i = 0u; i < s_custom_srv_count; ++i) {
        if (strcasecmp(s_custom_srvs[i].host, host) == 0 && s_custom_srvs[i].port == port) {
            snprintf(s_custom_srvs[i].name, sizeof(s_custom_srvs[i].name), "%.*s",
                     DMR_SERVER_NAME_MAX, (name != nullptr && name[0] != '\0') ? name : host);
            snprintf(s_custom_srvs[i].password, sizeof(s_custom_srvs[i].password), "%.*s",
                     DMR_PASSWORD_MAX, pw);
            const bool ok = persistServerPresetsLocked();
            unlockCfg();
            CONFIG_NOTIFY_Bump();
            return ok;
        }
    }
    if (s_custom_srv_count >= kCustomServerMax) {
        unlockCfg();
        return false;
    }
    CustomServerEntry &e = s_custom_srvs[s_custom_srv_count];
    memset(&e, 0, sizeof(e));
    snprintf(e.name, sizeof(e.name), "%.*s", DMR_SERVER_NAME_MAX,
             (name != nullptr && name[0] != '\0') ? name : host);
    snprintf(e.host, sizeof(e.host), "%.*s", DMR_HOST_MAX, host);
    e.port = port;
    snprintf(e.password, sizeof(e.password), "%.*s", DMR_PASSWORD_MAX, pw);
    ++s_custom_srv_count;
    const bool ok = persistServerPresetsLocked();
    unlockCfg();
    CONFIG_NOTIFY_Bump();
    return ok;
}

extern "C" bool DMR_SelectServerPreset(const size_t index)
{
    DmrServerPreset presets[DMR_SERVER_PRESET_MAX] = {};
    const size_t count = DMR_GetServerPresets(presets, DMR_SERVER_PRESET_MAX);
    if (index >= count) {
        return false;
    }
    DmrConfig cfg = {};
    DMR_GetConfig(&cfg);
    snprintf(cfg.host, sizeof(cfg.host), "%.*s", DMR_HOST_MAX, presets[index].host);
    cfg.port = presets[index].port;
    snprintf(cfg.password, sizeof(cfg.password), "%.*s", DMR_PASSWORD_MAX, presets[index].password);
    return DMR_SetConfig(&cfg, true);
}

extern "C" bool DMR_RemoveServerPreset(const size_t index)
{
    if (index < kBuiltinServerCount) {
        return false; // built-in servers are protected
    }
    const size_t ci = index - kBuiltinServerCount;
    lockCfg();
    loadPresetsLocked();
    if (ci >= s_custom_srv_count) {
        unlockCfg();
        return false;
    }
    for (size_t i = ci + 1u; i < s_custom_srv_count; ++i) {
        s_custom_srvs[i - 1u] = s_custom_srvs[i];
    }
    --s_custom_srv_count;
    const bool ok = persistServerPresetsLocked();
    unlockCfg();
    CONFIG_NOTIFY_Bump();
    return ok;
}

extern "C" size_t DMR_GetTgPresets(DmrTgPreset *out, const size_t max_count)
{
    lockCfg();
    loadPresetsLocked();
    const size_t total = kBuiltinTgCount + s_custom_tg_count;
    if (out != nullptr && max_count > 0u) {
        size_t pos = 0u;
        for (size_t i = 0u; i < kBuiltinTgCount && pos < max_count; ++i) {
            out[pos++] = kBuiltinTgs[i];
        }
        for (size_t i = 0u; i < s_custom_tg_count && pos < max_count; ++i) {
            DmrTgPreset &dst = out[pos++];
            memset(&dst, 0, sizeof(dst));
            dst.tg_id = s_custom_tgs[i].tg_id;
            dst.private_call = s_custom_tgs[i].private_call != 0u;
            if (s_custom_tgs[i].name[0] != '\0') {
                snprintf(dst.name, sizeof(dst.name), "%.*s", DMR_TG_NAME_MAX, s_custom_tgs[i].name);
            } else {
                snprintf(dst.name, sizeof(dst.name), "%s %lu",
                         dst.private_call ? "PC" : "TG",
                         static_cast<unsigned long>(dst.tg_id));
            }
            dst.builtin = false;
        }
    }
    unlockCfg();
    return total;
}

extern "C" bool DMR_AddTgPreset(const uint32_t tg_id, const bool private_call, const char *name)
{
    if (tg_id == 0u || tg_id > 16777215u) {
        return false;
    }
    lockCfg();
    loadPresetsLocked();
    for (size_t i = 0u; i < kBuiltinTgCount; ++i) {
        if (kBuiltinTgs[i].tg_id == tg_id && kBuiltinTgs[i].private_call == private_call) {
            unlockCfg();
            return true;
        }
    }
    for (size_t i = 0u; i < s_custom_tg_count; ++i) {
        if (s_custom_tgs[i].tg_id == tg_id && (s_custom_tgs[i].private_call != 0u) == private_call) {
            if (name != nullptr && name[0] != '\0') {
                snprintf(s_custom_tgs[i].name, sizeof(s_custom_tgs[i].name), "%.*s",
                         DMR_TG_NAME_MAX, name);
            }
            const bool ok = persistTgPresetsLocked();
            unlockCfg();
            CONFIG_NOTIFY_Bump();
            return ok;
        }
    }
    if (s_custom_tg_count >= kCustomTgMax) {
        unlockCfg();
        return false;
    }
    CustomTgEntry &e = s_custom_tgs[s_custom_tg_count];
    memset(&e, 0, sizeof(e));
    e.tg_id = tg_id;
    e.private_call = private_call ? 1u : 0u;
    if (name != nullptr && name[0] != '\0') {
        snprintf(e.name, sizeof(e.name), "%.*s", DMR_TG_NAME_MAX, name);
    } else {
        snprintf(e.name, sizeof(e.name), "%s %lu",
                 private_call ? "PC" : "TG", static_cast<unsigned long>(tg_id));
    }
    ++s_custom_tg_count;
    const bool ok = persistTgPresetsLocked();
    unlockCfg();
    CONFIG_NOTIFY_Bump();
    return ok;
}

extern "C" bool DMR_RemoveTgPreset(const size_t index)
{
    if (index < kBuiltinTgCount) {
        return false; // built-in TGs are protected
    }
    const size_t ci = index - kBuiltinTgCount;
    lockCfg();
    loadPresetsLocked();
    if (ci >= s_custom_tg_count) {
        unlockCfg();
        return false;
    }
    for (size_t i = ci + 1u; i < s_custom_tg_count; ++i) {
        s_custom_tgs[i - 1u] = s_custom_tgs[i];
    }
    --s_custom_tg_count;
    const bool ok = persistTgPresetsLocked();
    unlockCfg();
    CONFIG_NOTIFY_Bump();
    return ok;
}

struct BenchCtx {
    DmrBenchResult *out;
    SemaphoreHandle_t done;
    bool ok;
};

void benchWorkerTask(void *arg)
{
    BenchCtx *ctx = static_cast<BenchCtx *>(arg);
    bool ok = false;
    void *enc_buf = heap_caps_malloc(xombe_enc_size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    void *dec_buf = heap_caps_malloc(xombe_dec_size(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (enc_buf != nullptr && dec_buf != nullptr) {
        DmrConfig cfg = {};
        DMR_GetConfig(&cfg);
        xombe_enc_cfg ecfg;
        xombe_enc_cfg_default(&ecfg);
        ecfg.outputs = XOMBE_ENC_DMR;
        ecfg.ns = cfg.ns_enabled ? 1 : 0;
        ecfg.dmr_quant = cfg.open_quant ? XOMBE_ENC_QUANT_OPEN : XOMBE_ENC_QUANT_CLOSED;

        xombe_enc *enc = xombe_enc_init(enc_buf, &ecfg);
        xombe_dec *dec = xombe_dec_init(dec_buf, XOMBE_DMR);
        if (enc != nullptr && dec != nullptr) {
            constexpr uint32_t kFrames = 50u;
            int16_t pcm_in[kFrameSamples];
            int16_t pcm_out[kFrameSamples];
            uint8_t ambe[DMR_AMBE_BYTES];
            uint64_t enc_sum = 0u, dec_sum = 0u;
            uint32_t enc_max = 0u, dec_max = 0u;
            for (uint32_t f = 0u; f < kFrames; ++f) {
                for (size_t i = 0; i < kFrameSamples; ++i) {
                    const float t = static_cast<float>(f * kFrameSamples + i) / 8000.0f;
                    const float s = 0.35f * sinf(2.0f * 3.14159265f * 220.0f * t) +
                                    0.25f * sinf(2.0f * 3.14159265f * 660.0f * t) +
                                    0.15f * sinf(2.0f * 3.14159265f * 1320.0f * t);
                    pcm_in[i] = static_cast<int16_t>(s * 20000.0f);
                }
                const int64_t t0 = esp_timer_get_time();
                (void)xombe_enc_frame(enc, pcm_in, nullptr, ambe, nullptr);
                const uint32_t dt_e = static_cast<uint32_t>(esp_timer_get_time() - t0);
                enc_sum += dt_e;
                if (dt_e > enc_max) enc_max = dt_e;

                const int64_t t1 = esp_timer_get_time();
                (void)xombe_dec_frame(dec, ambe, 0u, pcm_out);
                const uint32_t dt_d = static_cast<uint32_t>(esp_timer_get_time() - t1);
                dec_sum += dt_d;
                if (dt_d > dec_max) dec_max = dt_d;
            }
            ctx->out->frames = kFrames;
            ctx->out->enc_avg_us = static_cast<uint32_t>(enc_sum / kFrames);
            ctx->out->enc_max_us = enc_max;
            ctx->out->dec_avg_us = static_cast<uint32_t>(dec_sum / kFrames);
            ctx->out->dec_max_us = dec_max;
            ctx->out->open_quant = cfg.open_quant;
            ok = true;
        }
    }
    heap_caps_free(enc_buf);
    heap_caps_free(dec_buf);
    ctx->ok = ok;
    xSemaphoreGive(ctx->done);
    vTaskDelete(nullptr);
}

extern "C" bool DMR_RunBenchmark(DmrBenchResult *out)
{
    if (out == nullptr) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    StaticSemaphore_t sem_buf;
    SemaphoreHandle_t done = xSemaphoreCreateBinaryStatic(&sem_buf);
    if (done == nullptr) {
        return false;
    }
    BenchCtx ctx = {out, done, false};
    TaskHandle_t th = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(benchWorkerTask, "dmr_bench", kTaskStackBytes,
                                        &ctx, 3, &th, tskNO_AFFINITY,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        return false;
    }
    (void)xSemaphoreTake(done, pdMS_TO_TICKS(10000));
    return ctx.ok;
}
