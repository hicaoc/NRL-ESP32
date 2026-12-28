#ifndef SRC_SERVICES_CELLULAR_ML307_SERVICE_H
#define SRC_SERVICES_CELLULAR_ML307_SERVICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool enabled;           // Enable onboard ML307R 4G modem (default: true)
    bool prefer_wifi;       // Prefer Wi-Fi when both online (default: true)
    bool keep_ap_on_4g;     // Keep config AP alive when online via 4G without Wi-Fi (default: true)
    char apn[64];           // Optional custom APN; empty = carrier auto
} Cellular4gConfig;

typedef struct {
    bool supported;         // True on boards with NRL_HAS_ML307_UART_4G
    bool enabled;
    bool modem_ready;       // AT responded
    bool sim_ready;         // CPIN READY
    bool registered;        // CEREG / CGREG registered (home or roaming)
    bool connected;         // ML307R PDP IPv4 online (+MIPCALL active)
    int8_t csq;             // 0..31, or -1 unknown / 99 none
    int16_t rssi_dbm;       // -113 + 2*csq, or 0 unknown
    uint32_t ip_addr;       // IPv4 in lwIP/NRL uint32_t order
    uint32_t dns_addr;      // Optional DNS IPv4
    uint32_t reconnects;
    char state[24];         // OFF / BOOTING / PROBING / NO_SIM / REGISTERING / DIALING / ONLINE / ERROR
    char model[32];
    char operator_name[32];
    char imei[24];
    char iccid[28];
} Cellular4gStatus;

bool CELLULAR_4G_Init(void);
bool CELLULAR_4G_IsSupported(void);
bool CELLULAR_4G_IsConnected(void);
bool CELLULAR_4G_KeepApOnCellular(void);
uint32_t CELLULAR_4G_Ip(void);
void CELLULAR_4G_GetConfig(Cellular4gConfig *out);
bool CELLULAR_4G_SetConfig(const Cellular4gConfig *cfg, bool persist);
void CELLULAR_4G_GetStatus(Cellular4gStatus *out);
void CELLULAR_4G_Reconnect(void);
bool CELLULAR_4G_ExecAt(const char *cmd, char *resp, size_t resp_size, uint32_t timeout_ms);

// True when radio services (NRL / DMR / APRS-IS) should route traffic via
// ML307R AT-sockets rather than lwIP (Wi-Fi / Ethernet):
// i.e. 4G is ONLINE and either no Wi-Fi/Eth is connected or prefer_wifi == false.
bool CELLULAR_4G_ShouldUseForTraffic(void);

// Native ML307R AT-socket API (slots 0..5, backed by AT+MIPOPEN/MIPSEND/+MIPURC).
// Returns handle >= 0 on success, -1 on failure.
int  CELLULAR_4G_SocketOpen(bool is_tcp, const char *host, uint16_t port, uint32_t timeout_ms);
// Sends payload on an open handle. Returns bytes sent, or -1 on error/closed.
int  CELLULAR_4G_SocketSend(int handle, const void *data, size_t len);
// Non-blocking receive: pops one UDP datagram or up to max_len TCP bytes.
// Returns >0 bytes read, 0 if no data currently queued, -1 if closed/invalid.
int  CELLULAR_4G_SocketRecv(int handle, void *buf, size_t max_len);
bool CELLULAR_4G_SocketIsOpen(int handle);
void CELLULAR_4G_SocketClose(int handle);

#ifdef __cplusplus
}
#endif

#endif // SRC_SERVICES_CELLULAR_ML307_SERVICE_H
