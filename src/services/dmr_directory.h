#ifndef SRC_SERVICES_DMR_DIRECTORY_H
#define SRC_SERVICES_DMR_DIRECTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DMR_DIR_SCOPE_CN_HK_TW = 0, // 460/461/454/455/466 (~18k entries, ~211 KB LittleFS)
    DMR_DIR_SCOPE_ASIA     = 1, // 4xxxxxx (~26.7k entries, ~313 KB LittleFS)
} DmrDirScope;

typedef struct {
    uint32_t db_count;          // entries in /serverfs/dmr_ids.bin
    uint8_t db_scope;           // DmrDirScope of current local DB
    uint32_t cache_count;       // entries in persistent LRU cache
    bool updating;              // true while streaming user.csv in background
    uint32_t progress_kb;       // downloaded KB during active sync
    uint32_t matched_count;     // matched entries found so far during sync
    char status_text[48];       // human-readable last sync result
} DmrDirStatus;

void DMR_Dir_Init(void);

// Fast non-blocking lookup safe from ANY task (including PSRAM-stack tasks):
//   1. Checks PSRAM LRU cache (< 5 us, zero Flash/LittleFS I/O).
//   2. On miss, wakes the internal-DRAM worker which resolves from LittleFS
//      /serverfs/dmr_ids.bin (< 2 ms) or online RadioID API and populates LRU.
bool DMR_Dir_Lookup(uint32_t dmr_id, char *out_callsign, size_t out_size);

// Synchronous lookup (LRU + LittleFS binary search) for internal-DRAM callers
// such as the HTTP handler. Falls back to async API on miss.
bool DMR_Dir_LookupSync(uint32_t dmr_id, char *out_callsign, size_t out_size);

// Starts an async background streaming download from https://radioid.net/static/user.csv,
// filtering to the chosen region, sorting in PSRAM, and atomically saving to
// /serverfs/dmr_ids.bin.
bool DMR_Dir_StartUpdate(DmrDirScope scope);

void DMR_Dir_GetStatus(DmrDirStatus *out);

// Removes local /serverfs/dmr_ids.bin and /serverfs/dmr_cache.bin.
void DMR_Dir_Clear(void);

#ifdef __cplusplus
}
#endif

#endif // SRC_SERVICES_DMR_DIRECTORY_H
