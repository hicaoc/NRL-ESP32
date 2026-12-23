#include "services/comm_mode.h"

#include "driver/status_io.h"
#include "lib/nrl_audio_bridge.h"
#include "lib/wifi_config_portal.h"
#include "services/config_notify.h"
#include "services/dmr_service.h"
#include "services/espnow_link.h"
#include "services/fmo_qso.h"
#include "services/fmo_service.h"
#include "services/fmo_station_broadcast.h"

#include <esp_log.h>
#include <nvs.h>
#include <atomic>

namespace {

constexpr const char *TAG = "COMM_MODE";
constexpr const char *kNvsNamespace = "comm_mode";
constexpr const char *kNvsKeyMode = "active";

std::atomic<uint8_t> s_mode{static_cast<uint8_t>(COMM_MODE_NRL)};
bool s_loaded = false;

void saveMode(const CommMode mode)
{
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) {
        return;
    }
    if (nvs_set_u8(handle, kNvsKeyMode, static_cast<uint8_t>(mode)) == ESP_OK) {
        (void)nvs_commit(handle);
    }
    nvs_close(handle);
}

void ensureFmoStarted()
{
    (void)FMO_Init();
    (void)FMO_QSO_Init();
    (void)FMO_STATION_BCAST_Init();
}

void applyMode(const CommMode mode)
{
    // Release any live soft PTT before switching targets.
    STATUS_IO_SetSoftPtt(false);
    FMO_SetPtt(false);
    DMR_SetPtt(false);

    if (mode == COMM_MODE_NRL) {
        DMR_SetRuntimeActive(false);
        FMO_SetRuntimeActive(false);
        NRLAudioBridge_SetRuntimeActive(true);
        if (ESPNOW_LINK_GetPttMode() != 1u) {
            ESPNOW_LINK_SetPttMode(0u);
        }
    } else if (mode == COMM_MODE_FMO) {
        DMR_SetRuntimeActive(false);
        NRLAudioBridge_SetRuntimeActive(false);
        ensureFmoStarted();
        FMO_SetRuntimeActive(true);
        ESPNOW_LINK_SetPttMode(2u);
    } else if (mode == COMM_MODE_DMR) {
        FMO_SetRuntimeActive(false);
        NRLAudioBridge_SetRuntimeActive(false);
        (void)DMR_Init();
        DMR_SetRuntimeActive(true);
        ESPNOW_LINK_SetPttMode(3u);
    }
    ESP_LOGI(TAG, "active mode -> %s", COMM_MODE_Name(mode));
    CONFIG_NOTIFY_Bump();
}

} // namespace

extern "C" void COMM_MODE_Init(void)
{
    if (s_loaded) {
        return;
    }
    s_loaded = true;
    uint8_t saved = static_cast<uint8_t>(COMM_MODE_NRL);
    nvs_handle_t handle = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u8(handle, kNvsKeyMode, &saved) == ESP_OK &&
            saved < static_cast<uint8_t>(COMM_MODE_COUNT)) {
            s_mode.store(saved, std::memory_order_relaxed);
        }
        nvs_close(handle);
    }
    ESP_LOGI(TAG, "loaded mode=%s", COMM_MODE_Name(COMM_MODE_Get()));
}

extern "C" void COMM_MODE_ApplyActive(void)
{
    if (!s_loaded) {
        COMM_MODE_Init();
    }
    applyMode(COMM_MODE_Get());
}

extern "C" CommMode COMM_MODE_Get(void)
{
    const uint8_t v = s_mode.load(std::memory_order_relaxed);
    return v < static_cast<uint8_t>(COMM_MODE_COUNT)
               ? static_cast<CommMode>(v)
               : COMM_MODE_NRL;
}

extern "C" bool COMM_MODE_Set(const CommMode mode, const bool persist)
{
    if (static_cast<uint8_t>(mode) >= static_cast<uint8_t>(COMM_MODE_COUNT)) {
        return false;
    }
    if (!s_loaded) {
        COMM_MODE_Init();
    }
    s_mode.store(static_cast<uint8_t>(mode), std::memory_order_relaxed);
    if (persist) {
        saveMode(mode);
    }
    // Keep portal mode visibility strictly mutually exclusive (NRL / DMR / FMO).
    if (mode == COMM_MODE_NRL) {
        if (WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_DMR)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_DMR, false);
        }
        if (WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_FMO)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_FMO, false);
        }
    } else if (mode == COMM_MODE_FMO) {
        if (WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_DMR)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_DMR, false);
        }
        if (!WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_FMO)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_FMO, true);
        }
    } else if (mode == COMM_MODE_DMR) {
        if (WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_FMO)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_FMO, false);
        }
        if (!WifiConfigPortal_IsFeatureEnabled(PORTAL_FEAT_DMR)) {
            (void)WifiConfigPortal_SetFeatureEnabled(PORTAL_FEAT_DMR, true);
        }
    }
    applyMode(mode);
    return true;
}

extern "C" const char *COMM_MODE_Name(const CommMode mode)
{
    switch (mode) {
        case COMM_MODE_FMO: return "FMO";
        case COMM_MODE_DMR: return "DMR";
        case COMM_MODE_NRL:
        default:            return "NRL";
    }
}

extern "C" bool COMM_MODE_IsLinked(void)
{
    switch (COMM_MODE_Get()) {
        case COMM_MODE_FMO: {
            FmoLinkStatus st = {};
            FMO_GetLinkStatus(&st);
            return st.connected;
        }
        case COMM_MODE_DMR: {
            DmrLinkStatus st = {};
            DMR_GetLinkStatus(&st);
            return st.connected;
        }
        case COMM_MODE_NRL:
        default:
            return STATUS_IO_NrlServerLinked();
    }
}
