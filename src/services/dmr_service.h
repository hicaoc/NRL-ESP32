#ifndef SRC_SERVICES_DMR_SERVICE_H
#define SRC_SERVICES_DMR_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DMR_HOST_MAX            64
#define DMR_PASSWORD_MAX        48
#define DMR_OPTIONS_MAX         64
#define DMR_SERVER_NAME_MAX     24
#define DMR_TG_NAME_MAX         20
#define DMR_SERVER_PRESET_MAX   8
#define DMR_TG_PRESET_MAX       16

typedef struct {
    char name[DMR_SERVER_NAME_MAX + 1];
    char host[DMR_HOST_MAX + 1];
    uint16_t port;
    char password[DMR_PASSWORD_MAX + 1];
    bool builtin;
} DmrServerPreset;

typedef struct {
    uint32_t tg_id;
    bool private_call;
    char name[DMR_TG_NAME_MAX + 1];
    bool builtin;
} DmrTgPreset;

typedef struct {
    char callsign[16];      // Independent DMR callsign (reported in Homebrew RPTC)
    char host[DMR_HOST_MAX + 1];
    uint16_t port;
    char password[DMR_PASSWORD_MAX + 1];
    uint32_t dmr_id;        // 7-digit DMR subscriber ID (e.g. 4601234)
    uint8_t essid;          // 0..99 (repeater_id = essid ? dmr_id*100+essid : dmr_id)
    uint32_t tg_id;         // Target Talkgroup or Private Call ID (e.g. 46001, 9990)
    bool private_call;      // false = Group Call (TG), true = Private Call
    uint8_t slot;           // 1 or 2 (BrandMeister simplex hotspots typically use 2)
    uint8_t color_code;     // 1..15
    uint32_t rx_freq_hz;
    uint32_t tx_freq_hz;
    char options[DMR_OPTIONS_MAX + 1]; // optional RPTO string
    bool open_quant;        // false = closed-loop (best quality), true = open-loop (faster)
    bool ns_enabled;        // xombe built-in noise suppression
} DmrConfig;

typedef struct {
    bool active;            // true when COMM_MODE_DMR is selected
    bool configured;        // host non-empty and dmr_id > 0
    bool connected;         // logged in to Homebrew MMDVM master
    bool receiving;         // currently decoding inbound DMR voice
    bool transmitting;      // currently encoding & sending DMR voice
    char state_text[24];    // "IDLE", "CONNECTING", "AUTH", "ONLINE", "AUTH_FAIL", ...
    uint32_t repeater_id;
    uint32_t rx_src_id;     // active or last heard caller DMR ID
    char rx_callsign[16];   // resolved callsign from RadioID directory/cache (empty if unknown)
    uint32_t rx_dst_id;     // active or last heard TG / Private ID
    uint8_t rx_slot;
    bool rx_private;
    uint32_t rx_frames;     // total decoded AMBE frames
    uint32_t tx_frames;     // total encoded AMBE frames
    uint32_t rx_lost;       // concealed / lost AMBE frames
    uint32_t enc_last_us;   // last xombe encode duration per 20 ms frame (us)
    uint32_t enc_max_us;    // peak xombe encode duration (us)
    uint32_t dec_last_us;   // last xombe decode duration per 20 ms frame (us)
    uint32_t dec_max_us;    // peak xombe decode duration (us)
} DmrLinkStatus;

typedef struct {
    uint32_t frames;
    uint32_t enc_avg_us;
    uint32_t enc_max_us;
    uint32_t dec_avg_us;
    uint32_t dec_max_us;
    bool open_quant;
} DmrBenchResult;

bool DMR_Init(void);
void DMR_SetRuntimeActive(bool active);
bool DMR_IsRuntimeActive(void);

void DMR_GetConfig(DmrConfig *out);
bool DMR_SetConfig(const DmrConfig *cfg, bool persist);
void DMR_GetLinkStatus(DmrLinkStatus *out);

bool DMR_IsTransmitSelected(void);
void DMR_SetPtt(bool held);
bool DMR_PttActive(void);

// Quick BrandMeister dynamic TG unlink (sends brief Private Call 4000).
bool DMR_SendDisconnectTg4000(void);

// Built-in + user-defined DMR server presets (persisted in NVS with per-server password).
size_t DMR_GetServerPresets(DmrServerPreset *out, size_t max_count);
bool DMR_AddServerPreset(const char *name, const char *host, uint16_t port, const char *password);
bool DMR_RemoveServerPreset(size_t index);
bool DMR_SelectServerPreset(size_t index);

// Built-in + user-defined DMR talkgroup presets (persisted in NVS).
size_t DMR_GetTgPresets(DmrTgPreset *out, size_t max_count);
bool DMR_AddTgPreset(uint32_t tg_id, bool private_call, const char *name);
bool DMR_RemoveTgPreset(size_t index);

// Run an on-device xombe AMBE+2 encode/decode benchmark (50 frames = 1 s).
bool DMR_RunBenchmark(DmrBenchResult *out);

#ifdef __cplusplus
}
#endif

#endif // SRC_SERVICES_DMR_SERVICE_H
