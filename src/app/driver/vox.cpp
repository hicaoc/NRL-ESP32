#include "vox.h"

#include "status_io.h"
#include "board_pins.h"

#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
#include "audio_passthrough.h"
#endif

#include <math.h>
#include <stdint.h>

namespace {

constexpr int kMinOpenDb = -80;
constexpr int kMaxOpenDb = -10;
constexpr int kMinCloseDb = -90;
constexpr int kMaxCloseDb = -15;
constexpr uint16_t kMaxAttackMs = 500U;
constexpr uint16_t kMinHangMs = 100U;
constexpr uint16_t kMaxHangMs = 3000U;
constexpr unsigned kFrameMs = 10U;
constexpr float kSilenceDb = -100.0f;
// AES17 / IEC 61606 references 0 dBFS to a full-scale sine wave (RMS = 32768 / sqrt(2)),
// which sits +3.0103 dB above square-wave-referenced RMS (RMS / 32768).
constexpr float kAes17OffsetDb = 3.0103f;
// Sliding 2.0 s peak-hold window (20 buckets x 100 ms) so short speech peaks
// and clipping transients are reliably visible on the 1 Hz web level readout.
constexpr unsigned kPeakHoldBuckets = 20U;
constexpr unsigned kPeakFramesPerBucket = 10U;

bool s_enabled = false;
int s_open_db = -40;
int s_close_db = -48;
unsigned s_attack_frames = 3U;
unsigned s_hang_frames = 60U;
unsigned s_open_run = 0U;
unsigned s_quiet_run = 0U;
bool s_tx_active = false;
float s_level_db = kSilenceDb;
float s_aes17_db = kSilenceDb;
float s_peak_db = kSilenceDb;
int32_t s_peak_buckets[kPeakHoldBuckets] = {};
unsigned s_peak_bucket_idx = 0U;
unsigned s_peak_bucket_frames = 0U;

#if NRL_BOARD == NRL_BOARD_BH4TDV || NRL_BOARD == NRL_BOARD_BH4TDV_2900W
// On the BH4TDV radio-interface boards the mic input is the connected radio's
// received audio, and VOX is a soft squelch for the network uplink (it feeds
// STATUS_IO_IsSqlActive). The radio-facing PTT belongs to network downlink
// voice (plus FMO / the LOOP self-test), so VOX must never key it.
constexpr bool kVoxKeysRadioPtt = false;
#else
constexpr bool kVoxKeysRadioPtt = true;
#endif

void voxSetRadioPtt(const bool held)
{
    if (kVoxKeysRadioPtt) {
        STATUS_IO_SetSoftPtt(held);
    }
}

int clampInt(const int value, const int lo, const int hi)
{
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

} // namespace

extern "C" void VOX_Configure(const bool enabled, const int open_db, const int close_db,
                              const uint16_t attack_ms, const uint16_t hang_ms)
{
    s_enabled = enabled;
    s_open_db = clampInt(open_db, kMinOpenDb, kMaxOpenDb);
    s_close_db = clampInt(close_db, kMinCloseDb, kMaxCloseDb);
    if (s_close_db > s_open_db - 2) {
        s_close_db = s_open_db - 2;
    }
    s_attack_frames = clampInt(attack_ms, 0, kMaxAttackMs) / kFrameMs;
    s_hang_frames = clampInt(hang_ms, kMinHangMs, kMaxHangMs) / kFrameMs;
    s_open_run = 0U;
    s_quiet_run = 0U;
    for (unsigned i = 0U; i < kPeakHoldBuckets; ++i) {
        s_peak_buckets[i] = 0;
    }
    s_peak_bucket_idx = 0U;
    s_peak_bucket_frames = 0U;
    s_peak_db = kSilenceDb;
}

extern "C" void VOX_ProcessFrame(const int16_t *samples, const size_t count)
{
    if (samples == nullptr || count == 0U) {
        return;
    }

    int64_t sum_sq = 0;
    int32_t frame_peak = 0;
    for (size_t i = 0; i < count; ++i) {
        const int32_t sample = samples[i];
        sum_sq += sample * sample;
        const int32_t mag = sample < 0 ? -sample : sample;
        if (mag > frame_peak) {
            frame_peak = mag;
        }
    }
    const double rms = sqrt(static_cast<double>(sum_sq) / static_cast<double>(count));
    if (rms > 0.0) {
        s_level_db = 20.0f * log10f(static_cast<float>(rms / 32768.0));
        s_aes17_db = s_level_db + kAes17OffsetDb;
    } else {
        s_level_db = kSilenceDb;
        s_aes17_db = kSilenceDb;
    }
    if (s_peak_bucket_frames == 0U || frame_peak > s_peak_buckets[s_peak_bucket_idx]) {
        s_peak_buckets[s_peak_bucket_idx] = frame_peak;
    }
    ++s_peak_bucket_frames;
    if (s_peak_bucket_frames >= kPeakFramesPerBucket) {
        s_peak_bucket_frames = 0U;
        s_peak_bucket_idx = (s_peak_bucket_idx + 1U) % kPeakHoldBuckets;
    }
    int32_t held_peak = 0;
    for (unsigned i = 0U; i < kPeakHoldBuckets; ++i) {
        if (s_peak_buckets[i] > held_peak) {
            held_peak = s_peak_buckets[i];
        }
    }
    s_peak_db = (held_peak > 0)
                    ? 20.0f * log10f(static_cast<float>(static_cast<double>(held_peak) / 32768.0))
                    : kSilenceDb;

    if (!s_enabled ||
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
        // The loopback self-test must never key the radio: treat VOX as
        // disabled while the LOOP button holds the local mic->DAC loop open,
        // releasing any VOX-keyed PTT that was already active.
        AUDIO_LocalLoopbackActive() ||
#endif
        false) {
        s_open_run = 0U;
        s_quiet_run = 0U;
        if (s_tx_active) {
            s_tx_active = false;
            voxSetRadioPtt(false);
        }
        return;
    }

    if (!s_tx_active) {
        if (s_level_db >= static_cast<float>(s_open_db)) {
            ++s_open_run;
            if (s_open_run >= s_attack_frames) {
                s_tx_active = true;
                s_open_run = 0U;
                s_quiet_run = 0U;
                voxSetRadioPtt(true);
            }
        } else {
            s_open_run = 0U;
        }
    } else {
        if (s_level_db < static_cast<float>(s_close_db)) {
            ++s_quiet_run;
            if (s_quiet_run >= s_hang_frames) {
                s_tx_active = false;
                s_quiet_run = 0U;
                voxSetRadioPtt(false);
            }
        } else {
            s_quiet_run = 0U;
        }
    }
}

extern "C" bool VOX_IsActive(void)
{
    return s_tx_active;
}

extern "C" float VOX_CurrentLevelDb(void)
{
    return s_level_db;
}

extern "C" float VOX_CurrentAes17Db(void)
{
    return s_aes17_db;
}

extern "C" float VOX_CurrentPeakDb(void)
{
    return s_peak_db;
}
