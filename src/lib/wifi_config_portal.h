#ifndef SRC_LIB_WIFI_CONFIG_PORTAL_H
#define SRC_LIB_WIFI_CONFIG_PORTAL_H

#include <stddef.h>
#include <stdint.h>

enum PortalFeatureBit : uint32_t {
    PORTAL_FEAT_FMO       = 1u << 0,
    PORTAL_FEAT_APRS      = 1u << 1,
    PORTAL_FEAT_SIGNALING = 1u << 2,
    PORTAL_FEAT_MEDIA     = 1u << 3,
    PORTAL_FEAT_SERIAL    = 1u << 4,
    PORTAL_FEAT_DMR       = 1u << 5,
};

bool WifiConfigPortal_Init(void);
void WifiConfigPortal_Poll(void);
void WifiConfigPortal_EnterFallbackMode(void);
// Returns the exact SSID used by the configuration access point.
void WifiConfigPortal_GetApSsid(char *out, size_t out_size);

uint32_t WifiConfigPortal_GetFeaturesMask(void);
bool WifiConfigPortal_IsFeatureEnabled(uint32_t bit);
bool WifiConfigPortal_SetFeatureEnabled(uint32_t bit, bool enabled);

#endif // SRC_LIB_WIFI_CONFIG_PORTAL_H
