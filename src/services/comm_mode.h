#ifndef SRC_SERVICES_COMM_MODE_H
#define SRC_SERVICES_COMM_MODE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Mutually exclusive primary network voice communication modes.
// Only one of NRL, FMO, or DMR runs its network voice session at a time so
// audio routing, hardware PTT, CPU, and internal DRAM never conflict.
typedef enum {
    COMM_MODE_NRL = 0,
    COMM_MODE_FMO = 1,
    COMM_MODE_DMR = 2,
    COMM_MODE_COUNT
} CommMode;

// Load persisted mode from NVS (call during boot after EXTERNAL_RADIO_Init).
void COMM_MODE_Init(void);

// Apply the active mode across NRL/FMO/DMR services (call once services are ready).
void COMM_MODE_ApplyActive(void);

CommMode COMM_MODE_Get(void);
bool COMM_MODE_Set(CommMode mode, bool persist);
const char *COMM_MODE_Name(CommMode mode);

// True when the currently selected communication mode is linked to its server.
bool COMM_MODE_IsLinked(void);

#ifdef __cplusplus
}
#endif

#endif // SRC_SERVICES_COMM_MODE_H
