#include "services/dmr_protocol.h"

#include <sodium/crypto_hash_sha256.h>
#include <stdio.h>
#include <string.h>

namespace {

// ETSI TS 102 361-1 MS-sourced 48-bit synchronization patterns
constexpr uint8_t kMsVoiceSync[6] = {0x7Fu, 0x7Du, 0x5Du, 0xD5u, 0x7Du, 0xFDu};
constexpr uint8_t kMsDataSync[6]  = {0xD5u, 0xD7u, 0xF7u, 0x7Fu, 0xD7u, 0x57u};

constexpr uint8_t kRsMaskHeader[3]     = {0x96u, 0x96u, 0x96u};
constexpr uint8_t kRsMaskTerminator[3] = {0x99u, 0x99u, 0x99u};

inline void writeBe32(uint8_t *dst, const uint32_t v)
{
    dst[0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[3] = static_cast<uint8_t>(v & 0xFFu);
}

inline uint32_t readBe32(const uint8_t *src)
{
    return (static_cast<uint32_t>(src[0]) << 24) |
           (static_cast<uint32_t>(src[1]) << 16) |
           (static_cast<uint32_t>(src[2]) << 8)  |
           static_cast<uint32_t>(src[3]);
}

inline void writeBe24(uint8_t *dst, const uint32_t v)
{
    dst[0] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>(v & 0xFFu);
}

inline uint32_t readBe24(const uint8_t *src)
{
    return (static_cast<uint32_t>(src[0]) << 16) |
           (static_cast<uint32_t>(src[1]) << 8)  |
           static_cast<uint32_t>(src[2]);
}

inline void setBitMsb(uint8_t *buf, const size_t bit_index, const uint8_t bit)
{
    const size_t byte_idx = bit_index >> 3;
    const uint8_t mask = static_cast<uint8_t>(0x80u >> (bit_index & 7u));
    if (bit) {
        buf[byte_idx] |= mask;
    } else {
        buf[byte_idx] &= static_cast<uint8_t>(~mask);
    }
}

inline uint8_t getBitMsb(const uint8_t *buf, const size_t bit_index)
{
    return (buf[bit_index >> 3] & (0x80u >> (bit_index & 7u))) ? 1u : 0u;
}

// GF(2^8) multiplication modulo primitive polynomial x^8+x^4+x^3+x^2+1 (0x11D).
uint8_t gfMul(uint8_t a, uint8_t b)
{
    uint8_t p = 0u;
    for (int i = 0; i < 8; ++i) {
        if (b & 1u) {
            p ^= a;
        }
        const bool hi = (a & 0x80u) != 0u;
        a <<= 1;
        if (hi) {
            a ^= 0x1Du;
        }
        b >>= 1;
    }
    return p;
}

// ETSI TS 102 361-1 B.1.1 BPTC(196,96) encode into 196 interleaved bits.
void bptc19696Encode(const uint8_t data[12], uint8_t out_bits[196])
{
    // 13 rows x 15 cols = 195 bits live at mat[1..195]; mat[0] = R(3) = 0.
    uint8_t mat[196];
    memset(mat, 0, sizeof(mat));

    // Place 96 data bits (MSB first): row 0 uses cols 3..10 (8 bits),
    // rows 1..8 use cols 0..10 (88 bits).
    size_t d_idx = 0u;
    for (int col = 3; col < 11; ++col) {
        mat[1 + col] = getBitMsb(data, d_idx++);
    }
    for (int row = 1; row < 9; ++row) {
        for (int col = 0; col < 11; ++col) {
            mat[1 + row * 15 + col] = getBitMsb(data, d_idx++);
        }
    }

    // Row parity: Hamming(15,11,3) per ETSI TS 102 361-1 Table B.24.
    for (int row = 0; row < 9; ++row) {
        uint8_t *r = &mat[1 + row * 15];
        r[11] = r[0] ^ r[1] ^ r[2] ^ r[3] ^ r[5] ^ r[7] ^ r[8];
        r[12] = r[1] ^ r[2] ^ r[3] ^ r[4] ^ r[6] ^ r[8] ^ r[9];
        r[13] = r[2] ^ r[3] ^ r[4] ^ r[5] ^ r[7] ^ r[9] ^ r[10];
        r[14] = r[0] ^ r[1] ^ r[2] ^ r[4] ^ r[6] ^ r[7] ^ r[10];
    }

    // Column parity: Hamming(13,9,3) per ETSI TS 102 361-1 Table B.25.
    for (int col = 0; col < 15; ++col) {
        const uint8_t d0 = mat[1 + 0 * 15 + col];
        const uint8_t d1 = mat[1 + 1 * 15 + col];
        const uint8_t d2 = mat[1 + 2 * 15 + col];
        const uint8_t d3 = mat[1 + 3 * 15 + col];
        const uint8_t d4 = mat[1 + 4 * 15 + col];
        const uint8_t d5 = mat[1 + 5 * 15 + col];
        const uint8_t d6 = mat[1 + 6 * 15 + col];
        const uint8_t d7 = mat[1 + 7 * 15 + col];
        const uint8_t d8 = mat[1 + 8 * 15 + col];
        mat[1 +  9 * 15 + col] = d0 ^ d1 ^ d3 ^ d5 ^ d6;
        mat[1 + 10 * 15 + col] = d0 ^ d1 ^ d2 ^ d4 ^ d6 ^ d7;
        mat[1 + 11 * 15 + col] = d0 ^ d1 ^ d2 ^ d3 ^ d5 ^ d7 ^ d8;
        mat[1 + 12 * 15 + col] = d0 ^ d2 ^ d4 ^ d5 ^ d8;
    }

    // Interleave: transmitted bit index k = (i * 181) % 196.
    for (int i = 0; i < 196; ++i) {
        out_bits[(i * 181) % 196] = mat[i];
    }
}

void padAscii(uint8_t *dst, const size_t width, const char *src)
{
    memset(dst, ' ', width);
    if (src == nullptr) {
        return;
    }
    const size_t len = strlen(src);
    const size_t n = len < width ? len : width;
    memcpy(dst, src, n);
}

} // namespace

extern "C" uint32_t DmrProtocol_Golay208Encode(const uint8_t data8)
{
    // Shortened extended Golay(24,12) with g(x)=x^11+x^10+x^6+x^5+x^4+x^2+1 (0xC75)
    // plus overall even parity bit -> 20-bit codeword (8 data + 12 parity).
    uint32_t r = static_cast<uint32_t>(data8) << 11;
    for (int i = 7; i >= 0; --i) {
        if (r & (1u << (i + 11))) {
            r ^= (0xC75u << i);
        }
    }
    const uint32_t cw19 = (static_cast<uint32_t>(data8) << 11) | (r & 0x7FFu);
    const uint32_t par = static_cast<uint32_t>(__builtin_parity(cw19));
    return (cw19 << 1) | par;
}

extern "C" uint16_t DmrProtocol_Qr1676Encode(const uint8_t data7)
{
    // ETSI TS 102 361-1 B.3.2 Quadratic Residue QR(16,7,6):
    // g(x) = x^8 + x^5 + x^4 + x^3 + 1 (0x139) + overall even parity bit.
    const uint16_t d = static_cast<uint16_t>(data7 & 0x7Fu);
    uint16_t r = static_cast<uint16_t>(d << 8);
    for (int i = 6; i >= 0; --i) {
        if (r & (1u << (i + 8))) {
            r ^= static_cast<uint16_t>(0x139u << i);
        }
    }
    const uint16_t cw15 = static_cast<uint16_t>((d << 8) | (r & 0xFFu));
    const uint16_t par = static_cast<uint16_t>(__builtin_parity(cw15));
    return static_cast<uint16_t>((cw15 << 1) | par);
}

extern "C" void DmrProtocol_Rs129Compute(const uint8_t data[9], uint8_t parity[3],
                                         const uint8_t mask[3])
{
    // RS(12,9) over GF(2^8) (0x11D), g(x) = x^3 + 0x0E*x^2 + 0x38*x + 0x40.
    uint8_t r0 = 0u, r1 = 0u, r2 = 0u; // r0 = x^2 coeff, r1 = x^1, r2 = x^0
    for (int i = 0; i < 9; ++i) {
        const uint8_t fb = static_cast<uint8_t>(data[i] ^ r0);
        r0 = static_cast<uint8_t>(r1 ^ gfMul(fb, 0x0Eu));
        r1 = static_cast<uint8_t>(r2 ^ gfMul(fb, 0x38u));
        r2 = gfMul(fb, 0x40u);
    }
    parity[0] = static_cast<uint8_t>(r0 ^ (mask != nullptr ? mask[0] : 0u));
    parity[1] = static_cast<uint8_t>(r1 ^ (mask != nullptr ? mask[1] : 0u));
    parity[2] = static_cast<uint8_t>(r2 ^ (mask != nullptr ? mask[2] : 0u));
}

extern "C" void DmrProtocol_BuildLcBurst(const uint8_t color_code,
                                         const uint8_t data_type,
                                         const bool private_call,
                                         const uint32_t src_id,
                                         const uint32_t dst_id,
                                         uint8_t burst[DMR_BURST_BYTES])
{
    memset(burst, 0, DMR_BURST_BYTES);

    // 1. Construct 9-byte Full LC + 3-byte RS(12,9) masked parity = 12 bytes.
    uint8_t lc[12] = {};
    lc[0] = private_call ? 0x03u : 0x00u; // FLCO: 0=Group Voice, 3=Unit-to-Unit
    lc[1] = 0x00u;                        // Feature Set ID = Standard
    lc[2] = 0x00u;                        // Service Options
    writeBe24(&lc[3], dst_id);
    writeBe24(&lc[6], src_id);
    const uint8_t *mask = (data_type == DMR_DT_TERMINATOR_WITH_LC)
                              ? kRsMaskTerminator
                              : kRsMaskHeader;
    DmrProtocol_Rs129Compute(lc, &lc[9], mask);

    // 2. BPTC(196,96) encode -> 196 bits placed at [0..97] and [166..263].
    uint8_t info_bits[196];
    bptc19696Encode(lc, info_bits);
    for (int i = 0; i < 98; ++i) {
        setBitMsb(burst, static_cast<size_t>(i), info_bits[i]);
        setBitMsb(burst, static_cast<size_t>(166 + i), info_bits[98 + i]);
    }

    // 3. Slot Type: Golay(20,8) of (CC<<4 | DT) split into 10 bits [98..107]
    //    and 10 bits [156..165].
    const uint8_t st_byte = static_cast<uint8_t>(((color_code & 0x0Fu) << 4) |
                                                 (data_type & 0x0Fu));
    const uint32_t st_cw = DmrProtocol_Golay208Encode(st_byte);
    for (int i = 0; i < 10; ++i) {
        setBitMsb(burst, static_cast<size_t>(98 + i),
                  static_cast<uint8_t>((st_cw >> (19 - i)) & 1u));
        setBitMsb(burst, static_cast<size_t>(156 + i),
                  static_cast<uint8_t>((st_cw >> (9 - i)) & 1u));
    }

    // 4. Center 48 bits [108..155]: MS-sourced Data Sync.
    for (int i = 0; i < 48; ++i) {
        setBitMsb(burst, static_cast<size_t>(108 + i),
                  getBitMsb(kMsDataSync, static_cast<size_t>(i)));
    }
}

extern "C" void DmrProtocol_PackVoiceBurst(const uint8_t seq_mod6,
                                           const uint8_t color_code,
                                           const uint8_t ambe0[DMR_AMBE_BYTES],
                                           const uint8_t ambe1[DMR_AMBE_BYTES],
                                           const uint8_t ambe2[DMR_AMBE_BYTES],
                                           uint8_t burst[DMR_BURST_BYTES])
{
    memset(burst, 0, DMR_BURST_BYTES);

    // AMBE frame 0: bits 0..71 -> bytes 0..8
    memcpy(&burst[0], ambe0, 9u);

    // AMBE frame 1 first 36 bits: bits 72..107 -> bytes 9..12 + high nibble of 13
    burst[9]  = ambe1[0];
    burst[10] = ambe1[1];
    burst[11] = ambe1[2];
    burst[12] = ambe1[3];
    burst[13] = static_cast<uint8_t>(ambe1[4] & 0xF0u);

    // Center 48 bits [108..155]:
    if (seq_mod6 == 0u) {
        // Voice Sync (Frame A): 48-bit MS-sourced Voice Sync
        for (int i = 0; i < 48; ++i) {
            setBitMsb(burst, static_cast<size_t>(108 + i),
                      getBitMsb(kMsVoiceSync, static_cast<size_t>(i)));
        }
    } else {
        // Voice Frames B..F: 16-bit QR(16,7,6) EMB split as 8 bits [108..115]
        // and 8 bits [148..155], surrounding 32-bit Embedded Signaling (null=0).
        // EMB 7-bit payload: CC[3:0] | PI(0) | LCSS(00 = single/null)
        const uint8_t emb7 = static_cast<uint8_t>((color_code & 0x0Fu) << 3);
        const uint16_t emb16 = DmrProtocol_Qr1676Encode(emb7);
        for (int i = 0; i < 8; ++i) {
            setBitMsb(burst, static_cast<size_t>(108 + i),
                      static_cast<uint8_t>((emb16 >> (15 - i)) & 1u));
            setBitMsb(burst, static_cast<size_t>(148 + i),
                      static_cast<uint8_t>((emb16 >> (7 - i)) & 1u));
        }
    }

    // AMBE frame 1 second 36 bits: bits 156..191 -> low nibble of 19 + bytes 20..23
    burst[19] = static_cast<uint8_t>((burst[19] & 0xF0u) | (ambe1[4] & 0x0Fu));
    burst[20] = ambe1[5];
    burst[21] = ambe1[6];
    burst[22] = ambe1[7];
    burst[23] = ambe1[8];

    // AMBE frame 2: bits 192..263 -> bytes 24..32
    memcpy(&burst[24], ambe2, 9u);
}

extern "C" void DmrProtocol_UnpackVoiceBurst(const uint8_t burst[DMR_BURST_BYTES],
                                             uint8_t ambe0[DMR_AMBE_BYTES],
                                             uint8_t ambe1[DMR_AMBE_BYTES],
                                             uint8_t ambe2[DMR_AMBE_BYTES])
{
    memcpy(ambe0, &burst[0], 9u);

    ambe1[0] = burst[9];
    ambe1[1] = burst[10];
    ambe1[2] = burst[11];
    ambe1[3] = burst[12];
    ambe1[4] = static_cast<uint8_t>((burst[13] & 0xF0u) | (burst[19] & 0x0Fu));
    ambe1[5] = burst[20];
    ambe1[6] = burst[21];
    ambe1[7] = burst[22];
    ambe1[8] = burst[23];

    memcpy(ambe2, &burst[24], 9u);
}

extern "C" void DmrProtocol_BuildRptl(const uint32_t repeater_id,
                                      uint8_t out[DMR_RPTL_SIZE])
{
    memcpy(out, "RPTL", 4u);
    writeBe32(&out[4], repeater_id);
}

extern "C" void DmrProtocol_BuildRptk(const uint32_t repeater_id,
                                      const uint8_t salt[4],
                                      const char *password,
                                      uint8_t out[DMR_RPTK_SIZE])
{
    memcpy(out, "RPTK", 4u);
    writeBe32(&out[4], repeater_id);

    crypto_hash_sha256_state st;
    crypto_hash_sha256_init(&st);
    crypto_hash_sha256_update(&st, salt, 4u);
    if (password != nullptr && password[0] != '\0') {
        crypto_hash_sha256_update(&st,
                                  reinterpret_cast<const unsigned char *>(password),
                                  strlen(password));
    }
    crypto_hash_sha256_final(&st, &out[8]);
}

extern "C" void DmrProtocol_BuildRptc(const DmrRptcParams *params,
                                      uint8_t out[DMR_RPTC_SIZE])
{
    memset(out, ' ', DMR_RPTC_SIZE);
    if (params == nullptr) {
        return;
    }

    memcpy(&out[0], "RPTC", 4u);
    writeBe32(&out[4], params->repeater_id);
    padAscii(&out[8], 8u, params->callsign);

    char tmp[32];
    snprintf(tmp, sizeof(tmp), "%09lu",
             static_cast<unsigned long>(params->rx_freq_hz));
    memcpy(&out[16], tmp, 9u);

    snprintf(tmp, sizeof(tmp), "%09lu",
             static_cast<unsigned long>(params->tx_freq_hz));
    memcpy(&out[25], tmp, 9u);

    snprintf(tmp, sizeof(tmp), "%02u",
             static_cast<unsigned>(params->power_w <= 99u ? params->power_w : 99u));
    memcpy(&out[34], tmp, 2u);

    snprintf(tmp, sizeof(tmp), "%02u",
             static_cast<unsigned>(params->color_code & 0x0Fu));
    memcpy(&out[36], tmp, 2u);

    snprintf(tmp, sizeof(tmp), "%-8.4f", params->latitude);
    padAscii(&out[38], 8u, tmp);

    snprintf(tmp, sizeof(tmp), "%-9.4f", params->longitude);
    padAscii(&out[46], 9u, tmp);

    int h = params->height_m;
    if (h < 0) h = 0;
    if (h > 999) h = 999;
    snprintf(tmp, sizeof(tmp), "%03d", h);
    memcpy(&out[55], tmp, 3u);

    padAscii(&out[58], 20u, params->location);
    padAscii(&out[78], 19u, params->description);

    const uint8_t slots = (params->slots_mode <= 4u) ? params->slots_mode : 4u;
    out[97] = static_cast<uint8_t>('0' + slots);

    padAscii(&out[98], 124u, params->url);
    padAscii(&out[222], 40u, params->software_id);
    padAscii(&out[262], 40u, params->package_id);
}

extern "C" size_t DmrProtocol_BuildRpto(const uint32_t repeater_id,
                                        const char *options,
                                        uint8_t *out,
                                        const size_t out_size)
{
    if (out == nullptr || out_size < 8u || options == nullptr || options[0] == '\0') {
        return 0u;
    }
    const size_t opt_len = strlen(options);
    const size_t copy_len = (opt_len <= out_size - 8u) ? opt_len : (out_size - 8u);
    memcpy(&out[0], "RPTO", 4u);
    writeBe32(&out[4], repeater_id);
    memcpy(&out[8], options, copy_len);
    return 8u + copy_len;
}

extern "C" void DmrProtocol_BuildRptping(const uint32_t repeater_id,
                                         uint8_t out[DMR_RPTPING_SIZE])
{
    memcpy(out, "RPTPING", 7u);
    writeBe32(&out[7], repeater_id);
}

extern "C" void DmrProtocol_BuildRptpong(const uint32_t repeater_id,
                                         uint8_t out[DMR_RPTPING_SIZE])
{
    memcpy(out, "RPTPONG", 7u);
    writeBe32(&out[7], repeater_id);
}

extern "C" void DmrProtocol_BuildRptcl(const uint32_t repeater_id,
                                       uint8_t out[DMR_RPTCL_SIZE])
{
    memcpy(out, "RPTCL", 5u);
    writeBe32(&out[5], repeater_id);
}

extern "C" void DmrProtocol_BuildDmrd(const DmrDataPacket *pkt,
                                      uint8_t out[DMR_DMRD_SIZE])
{
    memset(out, 0, DMR_DMRD_SIZE);
    if (pkt == nullptr) {
        return;
    }
    memcpy(&out[0], "DMRD", 4u);
    out[4] = pkt->seq;
    writeBe24(&out[5], pkt->src_id);
    writeBe24(&out[8], pkt->dst_id);
    writeBe32(&out[11], pkt->repeater_id);

    uint8_t bits = static_cast<uint8_t>((pkt->frame_type & DMR_BITS_FT_MASK) |
                                        (pkt->voice_seq_or_dtype & DMR_BITS_DTYPE_MASK));
    if (pkt->slot == 2u) {
        bits |= DMR_BITS_SLOT2;
    }
    if (pkt->private_call) {
        bits |= DMR_BITS_PRIVATE;
    }
    out[15] = bits;
    writeBe32(&out[16], pkt->stream_id);
    memcpy(&out[20], pkt->burst, DMR_BURST_BYTES);
    out[53] = pkt->ber;
    out[54] = pkt->rssi;
}

extern "C" bool DmrProtocol_ParseDmrd(const uint8_t *buf,
                                      const size_t len,
                                      DmrDataPacket *out)
{
    if (buf == nullptr || out == nullptr || len < DMR_DMRD_SIZE) {
        return false;
    }
    if (memcmp(buf, "DMRD", 4u) != 0) {
        return false;
    }
    out->seq = buf[4];
    out->src_id = readBe24(&buf[5]);
    out->dst_id = readBe24(&buf[8]);
    out->repeater_id = readBe32(&buf[11]);
    const uint8_t bits = buf[15];
    out->slot = (bits & DMR_BITS_SLOT2) ? 2u : 1u;
    out->private_call = (bits & DMR_BITS_PRIVATE) != 0u;
    out->frame_type = static_cast<uint8_t>(bits & DMR_BITS_FT_MASK);
    out->voice_seq_or_dtype = static_cast<uint8_t>(bits & DMR_BITS_DTYPE_MASK);
    out->stream_id = readBe32(&buf[16]);
    memcpy(out->burst, &buf[20], DMR_BURST_BYTES);
    out->ber = buf[53];
    out->rssi = buf[54];
    return true;
}
