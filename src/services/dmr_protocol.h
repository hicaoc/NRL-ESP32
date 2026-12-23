#ifndef SRC_SERVICES_DMR_PROTOCOL_H
#define SRC_SERVICES_DMR_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Standard Homebrew MMDVM UDP packet sizes
#define DMR_RPTL_SIZE    8u
#define DMR_RPTK_SIZE    40u
#define DMR_RPTC_SIZE    302u
#define DMR_RPTPING_SIZE 11u
#define DMR_RPTCL_SIZE   9u
#define DMR_DMRD_SIZE    55u
#define DMR_BURST_BYTES  33u
#define DMR_AMBE_BYTES   9u

// DMRD bits byte (offset 15) definitions
#define DMR_BITS_SLOT2       0x80u
#define DMR_BITS_PRIVATE     0x40u
#define DMR_BITS_FT_MASK     0x30u
#define DMR_BITS_FT_VOICE    0x00u
#define DMR_BITS_FT_VSYNC    0x10u
#define DMR_BITS_FT_DSYNC    0x20u
#define DMR_BITS_DTYPE_MASK  0x0Fu

// ETSI TS 102 361-1 Data Types
#define DMR_DT_VOICE_LC_HEADER    0x01u
#define DMR_DT_TERMINATOR_WITH_LC 0x02u
#define DMR_DT_CSBK               0x03u
#define DMR_DT_IDLE               0x0Au

typedef struct {
    uint32_t repeater_id;
    char callsign[16];
    uint32_t rx_freq_hz;
    uint32_t tx_freq_hz;
    uint8_t power_w;
    uint8_t color_code;
    double latitude;
    double longitude;
    int height_m;
    char location[24];
    char description[24];
    uint8_t slots_mode; // 1=TS1, 2=TS2, 3=duplex TS1+TS2, 4=simplex hotspot
    char url[128];
    char software_id[44];
    char package_id[44];
} DmrRptcParams;

typedef struct {
    uint8_t seq;
    uint32_t src_id;
    uint32_t dst_id;
    uint32_t repeater_id;
    uint8_t slot;         // 1 or 2
    bool private_call;    // false = group TG, true = private
    uint8_t frame_type;   // DMR_BITS_FT_VOICE / VSYNC / DSYNC
    uint8_t voice_seq_or_dtype; // 0..5 for voice, DMR_DT_* for data sync
    uint32_t stream_id;
    uint8_t burst[DMR_BURST_BYTES];
    uint8_t ber;
    uint8_t rssi;
} DmrDataPacket;

// ETSI TS 102 361-1 FEC primitives (exposed for self-tests)
uint32_t DmrProtocol_Golay208Encode(uint8_t data8);
uint16_t DmrProtocol_Qr1676Encode(uint8_t data7);
void DmrProtocol_Rs129Compute(const uint8_t data[9], uint8_t parity[3],
                              const uint8_t mask[3]);

// Build a 33-byte DMR Voice LC Header (DT=1) or Terminator with LC (DT=2) burst
void DmrProtocol_BuildLcBurst(uint8_t color_code, uint8_t data_type,
                              bool private_call, uint32_t src_id, uint32_t dst_id,
                              uint8_t burst[DMR_BURST_BYTES]);

// Pack/unpack 3 x 9-byte AMBE+2 frames into/from a 33-byte DMR voice burst.
// seq_mod6 == 0 inserts MS-sourced Voice Sync; 1..5 inserts QR(16,7,6) EMB.
void DmrProtocol_PackVoiceBurst(uint8_t seq_mod6, uint8_t color_code,
                                const uint8_t ambe0[DMR_AMBE_BYTES],
                                const uint8_t ambe1[DMR_AMBE_BYTES],
                                const uint8_t ambe2[DMR_AMBE_BYTES],
                                uint8_t burst[DMR_BURST_BYTES]);

void DmrProtocol_UnpackVoiceBurst(const uint8_t burst[DMR_BURST_BYTES],
                                  uint8_t ambe0[DMR_AMBE_BYTES],
                                  uint8_t ambe1[DMR_AMBE_BYTES],
                                  uint8_t ambe2[DMR_AMBE_BYTES]);

// Homebrew MMDVM UDP packet builders & parser
void DmrProtocol_BuildRptl(uint32_t repeater_id, uint8_t out[DMR_RPTL_SIZE]);
void DmrProtocol_BuildRptk(uint32_t repeater_id, const uint8_t salt[4],
                           const char *password, uint8_t out[DMR_RPTK_SIZE]);
void DmrProtocol_BuildRptc(const DmrRptcParams *params, uint8_t out[DMR_RPTC_SIZE]);
size_t DmrProtocol_BuildRpto(uint32_t repeater_id, const char *options,
                             uint8_t *out, size_t out_size);
void DmrProtocol_BuildRptping(uint32_t repeater_id, uint8_t out[DMR_RPTPING_SIZE]);
void DmrProtocol_BuildRptpong(uint32_t repeater_id, uint8_t out[DMR_RPTPING_SIZE]);
void DmrProtocol_BuildRptcl(uint32_t repeater_id, uint8_t out[DMR_RPTCL_SIZE]);

void DmrProtocol_BuildDmrd(const DmrDataPacket *pkt, uint8_t out[DMR_DMRD_SIZE]);
bool DmrProtocol_ParseDmrd(const uint8_t *buf, size_t len, DmrDataPacket *out);

#ifdef __cplusplus
}
#endif

#endif // SRC_SERVICES_DMR_PROTOCOL_H
