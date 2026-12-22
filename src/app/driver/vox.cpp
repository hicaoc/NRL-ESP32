#include "vox.h"

#include "status_io.h"
#include "board_pins.h"

#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
#include "audio_passthrough.h"
#endif

#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include <atomic>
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
// and clipping transients are reliably visible on the web level readout.
constexpr unsigned kPeakHoldBuckets = 20U;
constexpr unsigned kPeakFramesPerBucket = 10U;
// Fast-attack, ballistic-release (~36 dB/s) AES17 meter envelope so brief
// speech syllables are never missed between web meter polls while still
// tracking live voice modulation smoothly.
constexpr float kMeterReleaseDbPerFrame = 0.36f;

portMUX_TYPE s_vox_lock = portMUX_INITIALIZER_UNLOCKED;
bool s_enabled = false;
int s_open_db = -40;
int s_close_db = -48;
unsigned s_attack_frames = 3U;
unsigned s_hang_frames = 60U;
bool s_reset_pending = false;
unsigned s_open_run = 0U;
unsigned s_quiet_run = 0U;
std::atomic<bool> s_tx_active{false};
std::atomic<float> s_level_db{kSilenceDb};
std::atomic<float> s_aes17_db{kSilenceDb};
std::atomic<float> s_meter_aes17_db{kSilenceDb};
float s_meter_env_db = kSilenceDb;
std::atomic<int32_t> s_held_peak{0};
int32_t s_peak_buckets[kPeakHoldBuckets] = {};
unsigned s_peak_bucket_idx = 0U;
unsigned s_peak_bucket_frames = 0U;
constexpr float kFullScaleDbOffset = 90.3089987f; // 20 * log10(32768)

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
    const int clamped_open = clampInt(open_db, kMinOpenDb, kMaxOpenDb);
    int clamped_close = clampInt(close_db, kMinCloseDb, kMaxCloseDb);
    if (clamped_close > clamped_open - 2) {
        clamped_close = clamped_open - 2;
    }
    const unsigned attack_f = static_cast<unsigned>(clampInt(attack_ms, 0, kMaxAttackMs)) / kFrameMs;
    const unsigned hang_f = static_cast<unsigned>(clampInt(hang_ms, kMinHangMs, kMaxHangMs)) / kFrameMs;
    portENTER_CRITICAL(&s_vox_lock);
    s_enabled = enabled;
    s_open_db = clamped_open;
    s_close_db = clamped_close;
    s_attack_frames = attack_f;
    s_hang_frames = hang_f;
    s_reset_pending = true;
    portEXIT_CRITICAL(&s_vox_lock);
    s_held_peak.store(0, std::memory_order_relaxed);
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
    portENTER_CRITICAL(&s_vox_lock);
    const bool cfg_enabled = s_enabled;
    const int cfg_open_db = s_open_db;
    const int cfg_close_db = s_close_db;
    const unsigned cfg_attack_frames = s_attack_frames;
    const unsigned cfg_hang_frames = s_hang_frames;
    const bool do_reset = s_reset_pending;
    s_reset_pending = false;
    portEXIT_CRITICAL(&s_vox_lock);

    if (do_reset) {
        s_open_run = 0U;
        s_quiet_run = 0U;
        for (unsigned i = 0U; i < kPeakHoldBuckets; ++i) {
            s_peak_buckets[i] = 0;
        }
        s_peak_bucket_idx = 0U;
        s_peak_bucket_frames = 0U;
        s_meter_env_db = kSilenceDb;
        s_meter_aes17_db.store(kSilenceDb, std::memory_order_relaxed);
    }

    float level_db = kSilenceDb;
    float aes17_db = kSilenceDb;
    if (sum_sq > 0) {
        const float mean_sq = static_cast<float>(sum_sq) / static_cast<float>(count);
        level_db = 10.0f * log10f(mean_sq) - kFullScaleDbOffset;
        aes17_db = level_db + kAes17OffsetDb;
        s_level_db.store(level_db, std::memory_order_relaxed);
        s_aes17_db.store(aes17_db, std::memory_order_relaxed);
    } else {
        s_level_db.store(kSilenceDb, std::memory_order_relaxed);
        s_aes17_db.store(kSilenceDb, std::memory_order_relaxed);
    }
    // Instant attack on rising speech peaks, smooth ballistic release when falling.
    if (aes17_db >= s_meter_env_db) {
        s_meter_env_db = aes17_db;
    } else {
        s_meter_env_db -= kMeterReleaseDbPerFrame;
        if (s_meter_env_db < aes17_db) {
            s_meter_env_db = aes17_db;
        }
        if (s_meter_env_db < kSilenceDb) {
            s_meter_env_db = kSilenceDb;
        }
    }
    s_meter_aes17_db.store(s_meter_env_db, std::memory_order_relaxed);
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
    s_held_peak.store(held_peak, std::memory_order_relaxed);

    // Suppress Software VOX whenever the board is actively outputting downlink
    // or APRS RF audio (STATUS_IO_IsPttActive), so acoustic/cable crosstalk
    // from the DAC/speaker cannot trigger VOX and bounce back into the NRL
    // network uplink. On Gezipai/S31/RF boards STATUS_IO_IsPttActive tracks
    // downlink/APRS playback only (never mic TX), and on BH4TDV boards VOX
    // feeds SQL rather than PTT, so normal mic VOX is unaffected.
    if (!cfg_enabled ||
        STATUS_IO_IsPttActive() ||
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
        // The loopback self-test must never key the radio: treat VOX as
        // disabled while the LOOP button holds the local mic->DAC loop open,
        // releasing any VOX-keyed PTT that was already active.
        AUDIO_LocalLoopbackActive() ||
#endif
        false) {
        s_open_run = 0U;
        s_quiet_run = 0U;
        if (s_tx_active.load(std::memory_order_relaxed)) {
            s_tx_active.store(false, std::memory_order_relaxed);
            voxSetRadioPtt(false);
        }
        return;
    }

    if (!s_tx_active.load(std::memory_order_relaxed)) {
        if (level_db >= static_cast<float>(cfg_open_db)) {
            ++s_open_run;
            if (s_open_run >= cfg_attack_frames) {
                s_tx_active.store(true, std::memory_order_relaxed);
                s_open_run = 0U;
                s_quiet_run = 0U;
                voxSetRadioPtt(true);
            }
        } else {
            s_open_run = 0U;
        }
    } else {
        if (level_db < static_cast<float>(cfg_close_db)) {
            ++s_quiet_run;
            if (s_quiet_run >= cfg_hang_frames) {
                s_tx_active.store(false, std::memory_order_relaxed);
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
    return s_tx_active.load(std::memory_order_relaxed);
}

extern "C" float VOX_CurrentLevelDb(void)
{
    return s_level_db.load(std::memory_order_relaxed);
}

extern "C" float VOX_CurrentAes17Db(void)
{
    return s_aes17_db.load(std::memory_order_relaxed);
}

extern "C" float VOX_CurrentMeterAes17Db(void)
{
    return s_meter_aes17_db.load(std::memory_order_relaxed);
}

extern "C" float VOX_CurrentPeakDb(void)
{
    const int32_t peak = s_held_peak.load(std::memory_order_relaxed);
    return (peak > 0) ? (20.0f * log10f(static_cast<float>(peak) * (1.0f / 32768.0f)))
                      : kSilenceDb;
}
