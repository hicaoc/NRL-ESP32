#include "driver/audio_passthrough.h"

#include "audio/audio_router.h"
#include "driver/board_pins.h"
#include "driver/es8311.h"
#include "driver/external_radio.h"
#include "driver/vox.h"
#include "lib/nrl_psram.h"
#include "services/signaling_service.h"
#include "services/sstv_service.h"

#include <driver/i2s_common.h>
#include <driver/i2s_std.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
#include "aec/aec_processor.h"
#include "driver/external_radio.h"
#endif

static const char *TAG = "AUDIO";

#ifndef AUDIO_FORCE_DAC_SILENCE
#define AUDIO_FORCE_DAC_SILENCE 0
#endif

#ifndef AUDIO_ENABLE_MIC_DEBUG_LOG
#define AUDIO_ENABLE_MIC_DEBUG_LOG 0
#endif

namespace {

constexpr int kI2sPort = I2S_NUM_0;
constexpr int kSampleRate = 16000;
constexpr int kMclkRate = kSampleRate * 256;
constexpr size_t kFrameSamples = 160;
// I2S bus stays stereo (2 slots/frame) so BCLK timing matches the codec's
// clock divider expectations. The mic ADC drives the LEFT slot only; we
// duplicate mono content into both slots in i2s_write_frame.
constexpr size_t kI2sSlotCount = 2;
constexpr size_t kFrameBytes = kFrameSamples * sizeof(int16_t);
constexpr size_t kI2sFrameBytes = kFrameSamples * kI2sSlotCount * sizeof(int16_t);
constexpr uint32_t kI2sWaitMs = 20;

constexpr int kPinEspDout = NRL_PIN_I2S_DOUT;
constexpr int kPinEspDin = NRL_PIN_I2S_DIN;
constexpr int kPinBclk = NRL_PIN_I2S_BCLK;
constexpr int kPinLrclk = NRL_PIN_I2S_LRCLK;
constexpr int kPinMclk = NRL_PIN_I2S_MCLK;

constexpr float kToneFrequency = 440.0f;
constexpr float kToneAmplitude = 0.40f;
constexpr float kTwoPi = 6.283185307179586f;

static bool s_i2s_ready = false;
static bool s_i2s_driver_installed = false;
static i2s_chan_handle_t s_i2s_tx = nullptr;
static i2s_chan_handle_t s_i2s_rx = nullptr;
static bool s_i2s_tx_enabled = false;
static bool s_i2s_rx_enabled = false;
static uint32_t s_i2s_output_rate_hz = kSampleRate;
static uint8_t s_i2s_output_bits = 16u;
static TaskHandle_t s_passthrough_task = nullptr;
static volatile bool s_passthrough_task_exited = false;
static volatile bool s_passthrough_running = false;
static AUDIO_Mode_t s_audio_mode = AUDIO_MODE_RECEIVE;
static bool s_speaker_sink_registered = false;

// The playback queue holds 16 kHz voice-domain samples (~1.28 s). It moved
// from 8 kHz when NRL packet type 8 (Opus wideband) arrived: narrowband
// sources are upsampled by the audio router at delivery instead of here.
constexpr size_t kOutputQueueSamples = kFrameSamples * 128u;
constexpr size_t kNetworkVoicePrimeSamples = kFrameSamples * 6u; // 60 ms
NRL_PSRAM_BSS static int16_t s_output_queue[kOutputQueueSamples];
static size_t s_output_queue_head = 0;
static size_t s_output_queue_tail = 0;
static size_t s_output_queue_count = 0;
static size_t s_output_queue_prime_samples = 0;
static bool s_output_queue_playing = false;
static SemaphoreHandle_t s_output_queue_mutex = nullptr;
static uint32_t s_last_output_queue_log_ms = 0;
// Debug counters for AT+AUDIOSTAT: pops that ran dry mid-playback (audible
// gaps) and producer samples dropped because the queue was full.
static uint32_t s_out_underrun_frames = 0;
static uint32_t s_out_short_write_samples = 0;
// Flash-stall evidence: ESP_ERR_TIMEOUT from i2s read/write (retried in
// place). Bursts of these correlate with NVS/flash writes on the MSPI bus.
static uint32_t s_i2s_rx_timeouts = 0;
static uint32_t s_i2s_tx_timeouts = 0;
static uint32_t s_i2s_timeout_log_ms = 0;
// Set by any TX write timeout (flash/MSPI stall long enough to starve the
// 30 ms DMA ring). Cleared by maybe_i2s_path_heal() once the TX clocking
// has been rebuilt during a natural playback gap.
static volatile bool s_i2s_path_heal_pending = false;


// DAC loopback monitor (AT+LOOPCHECK): while enabled, the captured "mic"
// frame actually carries the ES8311's looped-back DAC input (REG44=0x68).
// A byte-desynced PCM stream produces huge sample-to-sample jumps on nearly
// every sample; real audio almost never does. bigdiff ratio is the verdict.
static volatile bool s_loop_stats_enabled = false;
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
// Local voice loopback test (board button, e.g. BH4TDV 2900W LOOP key): while
// active, the captured mic frame replaces the network playback frame so the
// ES8311 DAC plays the local mic straight back.
static volatile bool s_local_loopback = false;
#endif
// When true, AUDIO_StartPassthrough() skips esp-sr/AEC init so lightweight
// offline audio (e.g. 2900W LOOP self-test during BLE provisioning) stays out
// of the internal DRAM pool until initFullApp() clears deferral.
static volatile bool s_aec_deferred = false;
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
static bool s_aec_init_attempted = false;
#endif
// Written only by the passthrough task while enabled; read after the window
// closes. Plain (non-volatile) storage keeps -Werror=volatile happy.
static uint32_t s_loop_frames = 0;
static uint32_t s_loop_bigdiff = 0;
static uint32_t s_loop_maxdiff = 0;
static uint64_t s_loop_sum_sq = 0;

static void loop_stats_feed(const int16_t *frame, const size_t count) {
    if (!s_loop_stats_enabled || frame == nullptr || count < 2u) {
        return;
    }
    uint32_t big = 0;
    uint32_t maxd = 0;
    uint64_t sum_sq = 0;
    int32_t prev = frame[0];
    for (size_t i = 1u; i < count; ++i) {
        const int32_t cur = frame[i];
        const int32_t d = (cur > prev) ? (cur - prev) : (prev - cur);
        if (d > 20000) {
            ++big;
        }
        if (static_cast<uint32_t>(d) > maxd) {
            maxd = static_cast<uint32_t>(d);
        }
        sum_sq += static_cast<uint64_t>(cur * cur);
        prev = cur;
    }
    s_loop_bigdiff += big;
    s_loop_sum_sq += sum_sq;
    if (maxd > s_loop_maxdiff) {
        s_loop_maxdiff = maxd;
    }
    ++s_loop_frames;
}

static void i2s_timeout_note(const char *dir) {
    if (dir != nullptr && dir[0] == 't') {
        ++s_i2s_tx_timeouts;
        s_i2s_path_heal_pending = true;
    } else {
        ++s_i2s_rx_timeouts;
    }
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (now - s_i2s_timeout_log_ms >= 1000u) {
        s_i2s_timeout_log_ms = now;
        ESP_LOGW(TAG, "i2s %s timeout (flash/NVS stall?) rx_to=%lu tx_to=%lu", dir,
                 static_cast<unsigned long>(s_i2s_rx_timeouts),
                 static_cast<unsigned long>(s_i2s_tx_timeouts));
    }
}
static volatile uint8_t s_aec_reference_source = 0; // 0=network playback, 1=second mic
static constexpr size_t kAecNetworkRefDelayFrames = 12; // ~120 ms at 160 samples/frame
NRL_PSRAM_BSS static int16_t s_aec_network_ref[kFrameSamples * kAecNetworkRefDelayFrames];
static size_t s_aec_network_ref_head = 0;
static size_t s_aec_network_ref_fill = 0;

// Software 4th-order IIR high-pass filter (two RBJ biquads, Direct Form I)
// shared by captured mic frames and speaker output PCM frames:
//   y[n] = b0*x[n] + b1*x[n-1] + b2*x[n-2] - a1*y[n-1] - a2*y[n-2]
// Coefficients are pre-computed for a 4th-order Butterworth response, cutoff
// fc = 200 Hz, sample rate fs = 16000 Hz.
constexpr float kHpf200Stage1B0 =  0.93097528f;
constexpr float kHpf200Stage1B1 = -1.86195056f;
constexpr float kHpf200Stage1B2 =  0.93097528f;
constexpr float kHpf200Stage1A1 = -1.85907624f;
constexpr float kHpf200Stage1A2 =  0.86482488f;
constexpr float kHpf200Stage2B0 =  0.96935382f;
constexpr float kHpf200Stage2B1 = -1.93870765f;
constexpr float kHpf200Stage2B2 =  0.96935382f;
constexpr float kHpf200Stage2A1 = -1.93571484f;
constexpr float kHpf200Stage2A2 =  0.94170045f;

struct Hpf200State {
    float x11;
    float x12;
    float y11;
    float y12;
    float x21;
    float x22;
    float y21;
    float y22;
};

static volatile bool s_mic_hpf_enabled = false;
static volatile bool s_mic_hpf_reset_pending = false;
static Hpf200State s_mic_hpf_state = {};

static volatile bool s_speaker_hpf_enabled = false;
static volatile bool s_speaker_hpf_reset_pending = false;
static Hpf200State s_speaker_hpf_state = {};

static volatile uint16_t s_mic_pcm_gain_milli = 1000u;

static inline void hpf200_reset(Hpf200State &st) {
    st.x11 = 0.0f;
    st.x12 = 0.0f;
    st.y11 = 0.0f;
    st.y12 = 0.0f;
    st.x21 = 0.0f;
    st.x22 = 0.0f;
    st.y21 = 0.0f;
    st.y22 = 0.0f;
}

static inline float hpf200_flush_subnormal(const float v) {
    return (fabsf(v) < 1e-18f) ? 0.0f : v;
}

static inline void hpf200_apply(Hpf200State &st, int16_t *frame, const size_t count) {
    if (frame == nullptr) {
        return;
    }
    float x11 = st.x11;
    float x12 = st.x12;
    float y11 = st.y11;
    float y12 = st.y12;
    float x21 = st.x21;
    float x22 = st.x22;
    float y21 = st.y21;
    float y22 = st.y22;
    for (size_t i = 0; i < count; ++i) {
        const float x = static_cast<float>(frame[i]);
        const float y_stage1 = kHpf200Stage1B0 * x + kHpf200Stage1B1 * x11 + kHpf200Stage1B2 * x12
                               - kHpf200Stage1A1 * y11 - kHpf200Stage1A2 * y12;
        x12 = x11;
        x11 = x;
        y12 = y11;
        y11 = y_stage1;

        const float y = kHpf200Stage2B0 * y_stage1 + kHpf200Stage2B1 * x21 + kHpf200Stage2B2 * x22
                        - kHpf200Stage2A1 * y21 - kHpf200Stage2A2 * y22;
        x22 = x21;
        x21 = y_stage1;
        y22 = y21;
        y21 = y;
        int32_t out = static_cast<int32_t>(y);
        if (out > INT16_MAX) { out = INT16_MAX; }
        else if (out < INT16_MIN) { out = INT16_MIN; }
        frame[i] = static_cast<int16_t>(out);
    }
    st.x11 = hpf200_flush_subnormal(x11);
    st.x12 = hpf200_flush_subnormal(x12);
    st.y11 = hpf200_flush_subnormal(y11);
    st.y12 = hpf200_flush_subnormal(y12);
    st.x21 = hpf200_flush_subnormal(x21);
    st.x22 = hpf200_flush_subnormal(x22);
    st.y21 = hpf200_flush_subnormal(y21);
    st.y22 = hpf200_flush_subnormal(y22);
}

static volatile int32_t s_mic_pcm_gain_q10 = 1024;

static inline int16_t mic_pcm_apply_gain(const int16_t sample) {
    const int32_t gain_q10 = s_mic_pcm_gain_q10;
    if (gain_q10 == 1024) {
        return sample;
    }
    const int32_t scaled = (static_cast<int32_t>(sample) * gain_q10 + 512) >> 10;
    if (scaled > INT16_MAX) return INT16_MAX;
    if (scaled < INT16_MIN) return INT16_MIN;
    return static_cast<int16_t>(scaled);
}

static inline void mic_hpf_apply(int16_t *frame, const size_t count) {
    if (!s_mic_hpf_enabled || frame == nullptr) {
        return;
    }
    if (s_mic_hpf_reset_pending) {
        s_mic_hpf_reset_pending = false;
        hpf200_reset(s_mic_hpf_state);
    }
    hpf200_apply(s_mic_hpf_state, frame, count);
}

static inline void speaker_hpf_apply(int16_t *frame, const size_t count) {
    if (!s_speaker_hpf_enabled || frame == nullptr) {
        return;
    }
    if (s_speaker_hpf_reset_pending) {
        s_speaker_hpf_reset_pending = false;
        hpf200_reset(s_speaker_hpf_state);
    }
    hpf200_apply(s_speaker_hpf_state, frame, count);
}

static bool i2s_channel_is_enabled(const i2s_chan_handle_t channel) {
    if (channel == nullptr) {
        return false;
    }
    i2s_chan_info_t info = {};
    return i2s_channel_get_info(channel, &info) == ESP_OK && info.is_enabled;
}

static void i2s_teardown(void) {
    if (s_i2s_tx != nullptr) {
        if (s_i2s_tx_enabled && i2s_channel_is_enabled(s_i2s_tx)) {
            (void)i2s_channel_disable(s_i2s_tx);
        }
        s_i2s_tx_enabled = false;
        (void)i2s_del_channel(s_i2s_tx);
        s_i2s_tx = nullptr;
    }

    if (s_i2s_rx != nullptr) {
        if (s_i2s_rx_enabled && i2s_channel_is_enabled(s_i2s_rx)) {
            (void)i2s_channel_disable(s_i2s_rx);
        }
        s_i2s_rx_enabled = false;
        (void)i2s_del_channel(s_i2s_rx);
        s_i2s_rx = nullptr;
    }

    s_i2s_ready = false;
    s_i2s_driver_installed = false;
}

static void i2s_clear_dma(void) {
    if (s_i2s_tx == nullptr) {
        return;
    }

    int16_t silence[kFrameSamples * kI2sSlotCount] = {};
    for (int i = 0; i < 2; ++i) {
        size_t bytes_written = 0;
        (void)i2s_channel_write(s_i2s_tx, silence, sizeof(silence), &bytes_written, kI2sWaitMs);
    }
}

static bool i2s_setup(void) {
    if (s_i2s_ready) {
        return true;
    }

    if (s_i2s_driver_installed || s_i2s_tx != nullptr || s_i2s_rx != nullptr) {
        i2s_teardown();
    }
    s_i2s_tx_enabled = false;
    s_i2s_rx_enabled = false;

    // Field-by-field init instead of I2S_CHANNEL_DEFAULT_CONFIG: newer IDF
    // masters reordered i2s_chan_config_t and their own macro no longer matches
    // the declaration order (-Werror=missing-field-initializers). Zero-init
    // covers the remaining defaults (allow_pd, intr_priority, destinations,
    // dma_buffer_in_psram are all 0/false, I2S_DESTINATION_DMA == 0).
    i2s_chan_config_t channel_config = {};
    channel_config.id = kI2sPort;
    channel_config.role = I2S_ROLE_MASTER;
    // Keep only a few 10 ms DMA frames queued. Larger rings hide scheduling
    // hiccups by building capture latency that can keep growing under load.
    channel_config.dma_desc_num = 3;
    channel_config.dma_frame_num = kFrameSamples;
    channel_config.auto_clear_after_cb = true;

    esp_err_t err = i2s_new_channel(&channel_config, &s_i2s_tx, &s_i2s_rx);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "i2s_new_channel failed: err=%d", static_cast<int>(err));
        i2s_teardown();
        return false;
    }
    s_i2s_driver_installed = true;

    i2s_std_config_t std_config = {};
    std_config.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(kSampleRate);
    std_config.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    std_config.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_config.slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;
    std_config.slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    std_config.gpio_cfg.mclk = static_cast<gpio_num_t>(kPinMclk);
    std_config.gpio_cfg.bclk = static_cast<gpio_num_t>(kPinBclk);
    std_config.gpio_cfg.ws = static_cast<gpio_num_t>(kPinLrclk);
    std_config.gpio_cfg.dout = static_cast<gpio_num_t>(kPinEspDout);
    std_config.gpio_cfg.din = static_cast<gpio_num_t>(kPinEspDin);
    std_config.gpio_cfg.invert_flags.mclk_inv = false;
    std_config.gpio_cfg.invert_flags.bclk_inv = false;
    std_config.gpio_cfg.invert_flags.ws_inv = false;

    err = i2s_channel_init_std_mode(s_i2s_tx, &std_config);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "i2s tx std init failed: err=%d", static_cast<int>(err));
        i2s_teardown();
        return false;
    }

    err = i2s_channel_init_std_mode(s_i2s_rx, &std_config);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "i2s rx std init failed: err=%d", static_cast<int>(err));
        i2s_teardown();
        return false;
    }

    err = i2s_channel_enable(s_i2s_tx);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "i2s tx enable failed: err=%d", static_cast<int>(err));
        i2s_teardown();
        return false;
    }
    s_i2s_tx_enabled = true;

    err = i2s_channel_enable(s_i2s_rx);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "i2s rx enable failed: err=%d", static_cast<int>(err));
        i2s_teardown();
        return false;
    }
    s_i2s_rx_enabled = true;

    s_i2s_ready = true;
    s_i2s_output_rate_hz = kSampleRate;
    s_i2s_output_bits = 16u;
    i2s_clear_dma();
    ESP_LOGI(TAG, "i2s std clocks: rate=%dHz bits=%d stereo mclk=%dHz",
             kSampleRate, 16, kMclkRate);
    return true;
}

static bool i2s_read_frame(int16_t *dst, int16_t *dst_ref = nullptr) {
    if (s_i2s_rx == nullptr) {
        return false;
    }

    static_assert(kI2sSlotCount == 2, "i2s_read_frame assumes stereo I2S frame");
    int16_t raw[kFrameSamples * kI2sSlotCount];
    size_t bytes_in_frame = 0;
    while (bytes_in_frame < kI2sFrameBytes) {
        size_t bytes_read = 0;
        const esp_err_t err = i2s_channel_read(s_i2s_rx,
                                               reinterpret_cast<uint8_t *>(raw) + bytes_in_frame,
                                               kI2sFrameBytes - bytes_in_frame,
                                               &bytes_read,
                                               kI2sWaitMs);
        bytes_in_frame += bytes_read;
        if (err == ESP_ERR_TIMEOUT) {
            // A flash/NVS write stalls the whole MSPI bus for longer than
            // kI2sWaitMs. Newer IDF returns ESP_ERR_TIMEOUT here (older IDF
            // returned ESP_OK with a partial count). The partial bytes are
            // committed at dma.rw_pos, so retry the REMAINDER: returning
            // false here would abandon the frame tail and shift every
            // following byte, permanently desyncing the PCM stream until
            // the next DMA clear. Must keep honoring the stop request:
            // an unbounded retry would outlast AUDIO_StopPassthrough()'s
            // grace period and get the task force-deleted inside
            // i2s_channel_read, leaking the channel's binary semaphore.
            if (!s_passthrough_running) {
                return false;
            }
            i2s_timeout_note("rx");
            continue;
        }
        if (err != ESP_OK) {
            return false;
        }

        if (bytes_read == 0) {
            vTaskDelay(1);
            continue;
        }
    }

#if AUDIO_ENABLE_MIC_DEBUG_LOG
    {
        static uint32_t last_dump_ms = 0;
        const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
        if ((now - last_dump_ms) >= 5000u) {
            last_dump_ms = now;
            int32_t left_peak = 0;
            int32_t right_peak = 0;
            for (size_t i = 0; i < kFrameSamples; ++i) {
                const int32_t l = abs(static_cast<int32_t>(raw[i * 2]));
                const int32_t r = abs(static_cast<int32_t>(raw[i * 2 + 1]));
                if (l > left_peak) { left_peak = l; }
                if (r > right_peak) { right_peak = r; }
            }
            ESP_LOGI(TAG, "raw I2S slots: LEFT peak=%ld RIGHT peak=%ld | raw[0..7]=%d,%d %d,%d %d,%d %d,%d",
                     static_cast<long>(left_peak), static_cast<long>(right_peak),
                     raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7]);
        }
    }
#endif

    // Take LEFT slot (mic). When dst_ref is given, also take the RIGHT slot,
    // which is only used as a board-specific AEC reference.
    //
    // On 格子派 (gezipai) the RIGHT slot is the ES7210's second ADC channel,
    // which is not wired to a meaningful AEC reference (no second mic, no
    // speaker tap). Feeding it to the AFE causes AEC to subtract unrelated
    // audio from the mic and squash the voice. Force it to silence at the
    // driver level so the MIC-source AEC reference path is harmless even if
    // the user happens to pick it.
    for (size_t i = 0; i < kFrameSamples; ++i) {
        dst[i] = mic_pcm_apply_gain(raw[i * 2]);
        if (dst_ref != nullptr) {
#if NRL_BOARD_IS_GEZIPAI_FAMILY
            dst_ref[i] = 0;
#else
            dst_ref[i] = raw[i * 2 + 1];
#endif
        }
    }
    return true;
}

static bool i2s_write_frame(const int16_t *src) {
    if (s_i2s_tx == nullptr) {
        return false;
    }

    static_assert(kI2sSlotCount == 2, "i2s_write_frame assumes stereo I2S frame");
    int16_t raw[kFrameSamples * kI2sSlotCount];
#if AUDIO_FORCE_DAC_SILENCE
    (void)src;
    memset(raw, 0, sizeof(raw));
#else
    for (size_t i = 0; i < kFrameSamples; ++i) {
        raw[i * 2]     = src[i];
        raw[i * 2 + 1] = src[i];
    }
#endif

    size_t bytes_out_frame = 0;
    while (bytes_out_frame < kI2sFrameBytes) {
        size_t bytes_written = 0;
        const esp_err_t err = i2s_channel_write(s_i2s_tx,
                                                reinterpret_cast<const uint8_t *>(raw) + bytes_out_frame,
                                                kI2sFrameBytes - bytes_out_frame,
                                                &bytes_written,
                                                kI2sWaitMs);
        bytes_out_frame += bytes_written;
        if (err == ESP_ERR_TIMEOUT) {
            // Same flash-stall contract as i2s_read_frame: retry the
            // remainder, never abandon a partially written frame. Keep
            // honoring the stop request for the same semaphore-leak reason.
            if (!s_passthrough_running) {
                return false;
            }
            i2s_timeout_note("tx");
            continue;
        }
        if (err != ESP_OK) {
            return false;
        }

        if (bytes_written == 0) {
            vTaskDelay(1);
            continue;
        }
    }
    return true;
}

// TX path self-heal: a flash/MSPI stall long enough to starve the shallow
// DMA ring can leave the codec DAC latched in a distorted state even though
// the PCM stream itself stays intact (field-proven: AT+I2SRESET restores
// clean audio instantly). Rebuild the TX clocking inline at the next
// natural playback gap so the brief channel hiccup is inaudible.
static void maybe_i2s_path_heal(void) {
    if (!s_i2s_path_heal_pending || s_output_queue_playing ||
        s_i2s_tx == nullptr || !s_i2s_tx_enabled) {
        return;
    }
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
    if (s_local_loopback) {
        return;
    }
#endif
    static uint32_t s_last_i2s_heal_ms = 0;
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (now - s_last_i2s_heal_ms < 10000u) {
        return;
    }
    s_last_i2s_heal_ms = now;
    s_i2s_path_heal_pending = false;
    ESP_LOGW(TAG, "i2s tx path heal: rebuilding clocking after stall");
    (void)i2s_channel_disable(s_i2s_tx);
    s_i2s_tx_enabled = false;
    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(s_i2s_output_rate_hz);
    clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    const esp_err_t err = i2s_channel_reconfig_std_clock(s_i2s_tx, &clk_cfg);
    if (err == ESP_OK && i2s_channel_enable(s_i2s_tx) == ESP_OK) {
        s_i2s_tx_enabled = true;
        i2s_clear_dma();
        ESP_LOGW(TAG, "i2s tx path heal done");
    } else {
        ESP_LOGE(TAG, "i2s tx path heal failed: %s", esp_err_to_name(err));
    }
}

static StaticSemaphore_t s_output_queue_mutex_buf;
static StaticSemaphore_t s_voice_fifo_mutex_buf;
static bool s_voice_fifo_playing[5] = {};

static void output_queue_init(void) {
    if (s_output_queue_mutex == nullptr) {
        s_output_queue_mutex = xSemaphoreCreateMutexStatic(&s_output_queue_mutex_buf);
    }
}

static void output_queue_clear_locked(void) {
    s_output_queue_head = 0;
    s_output_queue_tail = 0;
    s_output_queue_count = 0;
    s_output_queue_prime_samples = 0;
    s_output_queue_playing = false;
}


static void aec_network_ref_clear(void) {
    memset(s_aec_network_ref, 0, sizeof(s_aec_network_ref));
    s_aec_network_ref_head = 0;
    s_aec_network_ref_fill = 0;
}

static void aec_network_ref_read(int16_t *dst, const size_t sample_count) {
    if (dst == nullptr || sample_count == 0) {
        return;
    }
    if (sample_count != kFrameSamples ||
        s_aec_network_ref_fill < kAecNetworkRefDelayFrames) {
        memset(dst, 0, sample_count * sizeof(int16_t));
        return;
    }
    memcpy(dst,
           s_aec_network_ref + (s_aec_network_ref_head * kFrameSamples),
           kFrameSamples * sizeof(int16_t));
}

static void aec_network_ref_push(const int16_t *src, const size_t sample_count) {
    if (src == nullptr || sample_count != kFrameSamples) {
        return;
    }
    memcpy(s_aec_network_ref + (s_aec_network_ref_head * kFrameSamples),
           src,
           kFrameSamples * sizeof(int16_t));
    s_aec_network_ref_head = (s_aec_network_ref_head + 1u) % kAecNetworkRefDelayFrames;
    if (s_aec_network_ref_fill < kAecNetworkRefDelayFrames) {
        ++s_aec_network_ref_fill;
    }
}

static size_t output_queue_push_ex(const int16_t *samples, size_t sample_count,
                                   const bool update_prime, const size_t prime_samples) {
    if (samples == nullptr || sample_count == 0) {
        return 0;
    }

    output_queue_init();
    if (s_output_queue_mutex == nullptr) {
        return 0;
    }

    if (xSemaphoreTake(s_output_queue_mutex, pdMS_TO_TICKS(5)) != pdTRUE) {
        return 0;
    }
    if (update_prime) {
        s_output_queue_prime_samples = prime_samples;
    }

    const size_t space = kOutputQueueSamples - s_output_queue_count;
    const size_t written = (sample_count < space) ? sample_count : space;
    if (written > 0u) {
        const size_t first = (written <= kOutputQueueSamples - s_output_queue_tail)
                                 ? written
                                 : (kOutputQueueSamples - s_output_queue_tail);
        memcpy(s_output_queue + s_output_queue_tail, samples, first * sizeof(int16_t));
        const size_t second = written - first;
        if (second > 0u) {
            memcpy(s_output_queue, samples + first, second * sizeof(int16_t));
        }
        s_output_queue_tail = (s_output_queue_tail + written) % kOutputQueueSamples;
        s_output_queue_count += written;
    }
    // Cap playback latency: after a producer burst or an MSPI bus stall the
    // backlog would otherwise persist forever (the consumer is realtime-paced)
    // until the queue overflows and drops the NEWEST samples. Skipping the
    // oldest audio beyond 400 ms keeps latency bounded and self-healing.
    constexpr size_t kOutputQueueCapSamples = kFrameSamples * 40u; // 400 ms
    if (s_output_queue_count > kOutputQueueCapSamples) {
        const size_t drop = s_output_queue_count - kOutputQueueCapSamples;
        s_output_queue_head = (s_output_queue_head + drop) % kOutputQueueSamples;
        s_output_queue_count = kOutputQueueCapSamples;
        s_out_short_write_samples += static_cast<uint32_t>(drop);
    }

    xSemaphoreGive(s_output_queue_mutex);
    return written;
}

static size_t output_queue_push(const int16_t *samples, size_t sample_count) {
    return output_queue_push_ex(samples, sample_count, false, 0u);
}

static size_t output_queue_pop_frame(int16_t *dst, const size_t sample_count) {
    if (dst == nullptr || sample_count == 0) {
        return 0;
    }

    output_queue_init();
    if (s_output_queue_mutex == nullptr) {
        memset(dst, 0, sample_count * sizeof(int16_t));
        return 0;
    }

    if (xSemaphoreTake(s_output_queue_mutex, pdMS_TO_TICKS(5)) != pdTRUE) {
        memset(dst, 0, sample_count * sizeof(int16_t));
        return 0;
    }

    if (!s_output_queue_playing) {
        size_t required = s_output_queue_prime_samples;
        if (required < sample_count) required = sample_count;
        if (s_output_queue_count < required) {
            xSemaphoreGive(s_output_queue_mutex);
            memset(dst, 0, sample_count * sizeof(int16_t));
            return 0;
        }
        s_output_queue_playing = true;
    }

    const size_t read = (sample_count < s_output_queue_count) ? sample_count : s_output_queue_count;
    if (read > 0u) {
        const size_t first = (read <= kOutputQueueSamples - s_output_queue_head)
                                 ? read
                                 : (kOutputQueueSamples - s_output_queue_head);
        memcpy(dst, s_output_queue + s_output_queue_head, first * sizeof(int16_t));
        const size_t second = read - first;
        if (second > 0u) {
            memcpy(dst + first, s_output_queue, second * sizeof(int16_t));
        }
        s_output_queue_head = (s_output_queue_head + read) % kOutputQueueSamples;
        s_output_queue_count -= read;
    }
    if (read < sample_count) {
        if (s_output_queue_playing) {
            ++s_out_underrun_frames;
        }
        s_output_queue_playing = false;
    }

    xSemaphoreGive(s_output_queue_mutex);

    if (read < sample_count) {
        memset(dst + read, 0, (sample_count - read) * sizeof(int16_t));
    }

    return read;
}

static void output_queue_clear(void) {
    output_queue_init();
    if (s_output_queue_mutex == nullptr) {
        return;
    }

    if (xSemaphoreTake(s_output_queue_mutex, pdMS_TO_TICKS(5)) != pdTRUE) {
        return;
    }
    output_queue_clear_locked();
    aec_network_ref_clear();
    xSemaphoreGive(s_output_queue_mutex);
}

static void audio_log_mic_frame_stats(const int16_t *frame) {
#if AUDIO_ENABLE_MIC_DEBUG_LOG
    static uint32_t window_start_ms = 0;
    static uint32_t frame_count = 0;
    static int16_t window_peak = 0;
    static int16_t window_min = 0;
    static int16_t window_max = 0;
    static uint64_t window_sum_sq = 0;
    static uint32_t window_samples = 0;
    static uint32_t window_nonzero = 0;

    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (window_start_ms == 0) {
        window_start_ms = now;
        window_min = frame[0];
        window_max = frame[0];
    }

    for (size_t i = 0; i < kFrameSamples; ++i) {
        const int16_t s = frame[i];
        const int32_t mag = (s < 0) ? -static_cast<int32_t>(s) : static_cast<int32_t>(s);
        if (mag > window_peak) {
            window_peak = static_cast<int16_t>(mag);
        }
        if (s < window_min) { window_min = s; }
        if (s > window_max) { window_max = s; }
        if (s != 0) { ++window_nonzero; }
        window_sum_sq += static_cast<uint64_t>(static_cast<int32_t>(s) * static_cast<int32_t>(s));
        ++window_samples;
    }
    ++frame_count;

    if ((now - window_start_ms) >= 1000u && window_samples > 0) {
        const uint32_t rms = static_cast<uint32_t>(
            sqrt(static_cast<double>(window_sum_sq) / static_cast<double>(window_samples)));
        ESP_LOGI(TAG, "mic frames=%lu samples=%lu peak=%d rms=%lu min=%d max=%d nonzero=%lu/%lu%s",
                 static_cast<unsigned long>(frame_count),
                 static_cast<unsigned long>(window_samples),
                 static_cast<int>(window_peak),
                 static_cast<unsigned long>(rms),
                 static_cast<int>(window_min),
                 static_cast<int>(window_max),
                 static_cast<unsigned long>(window_nonzero),
                 static_cast<unsigned long>(window_samples),
                 (window_peak == 0) ? "  <-- SILENT (ADC all zero)" : "");
        window_start_ms = now;
        frame_count = 0;
        window_peak = 0;
        window_min = frame[0];
        window_max = frame[0];
        window_sum_sq = 0;
        window_samples = 0;
        window_nonzero = 0;
    }
#else
    (void)frame;
#endif
}

// The playback queue doubles as the router's speaker sink; whichever source
// is routed here (NRL downlink today, media/beacon later) lands in the same
// 8 kHz queue the passthrough task drains to the DAC.

// ---- Speaker voice-source policy (arbitration / mix) -------------------
// The router does not mix (audio_router.h): when several network voice
// streams (NRL / FMO / ESP-NOW / AI) are live simultaneously their frames
// interleave into the playback queue, and the combined delivery rate (2x
// realtime) overflows it into random sample drops. Audible result: garbled,
// hollow "hoarse" output until one stream stops -- field-confirmed via
// AT+AUDIOSTAT showing NRL+FMO delivering together with the queue flooding.
//
// Config voice_mix_enabled selects the policy:
//   arbitration (default): priority ESPNOW > AI > NRL > FMO with a 300 ms
//     tail holdoff -- while a same/higher-priority stream is live, frames
//     from other voice sources are dropped. Locally generated tones/sidetones
//     always pass.
//   mix: each voice source feeds its own FIFO (drop-oldest on overflow, so
//     per-source latency stays bounded) and the FIFOs are sample-summed into
//     the playback frame on pop.

constexpr int kVoiceFifoCount = 5;
constexpr size_t kVoiceFifoSamples = kFrameSamples * 12u; // 120 ms per source
constexpr size_t kVoiceFifoPrimeSamples = kFrameSamples * 2u; // 20 ms
NRL_PSRAM_BSS static int16_t s_voice_fifo[kVoiceFifoCount][kVoiceFifoSamples];
static uint16_t s_voice_fifo_head[kVoiceFifoCount];
static uint16_t s_voice_fifo_count[kVoiceFifoCount];
static uint32_t s_voice_last_active_ms[kVoiceFifoCount];
static uint32_t s_arb_log_ms = 0;
static SemaphoreHandle_t s_voice_fifo_mutex = nullptr;

// FIFO index by source: NRL, FMO, ESPNOW, AI, DMR. Priority: ESPNOW > AI > NRL/DMR > FMO.
static int voice_source_index(const uint8_t source_id) {
    switch (source_id) {
        case AUDIO_SRC_NRL_DOWNLINK: return 0;
        case AUDIO_SRC_FMO_DOWNLINK: return 1;
        case AUDIO_SRC_ESPNOW:      return 2;
        case AUDIO_SRC_AI:          return 3;
        case AUDIO_SRC_DMR_DOWNLINK: return 4;
        default:                    return -1;
    }
}
static const uint8_t kVoicePrio[kVoiceFifoCount] = {1u, 0u, 3u, 2u, 1u};

static bool voice_mix_enabled(void) {
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    return cfg != nullptr && cfg->voice_mix_enabled;
}

static bool speaker_voice_arbitrate(const int idx) {
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    for (int v = 0; v < kVoiceFifoCount; ++v) {
        if (v == idx || kVoicePrio[v] < kVoicePrio[idx]) {
            continue;
        }
        if (static_cast<uint32_t>(now - s_voice_last_active_ms[v]) < 300u) {
            if (now - s_arb_log_ms >= 2000u) {
                s_arb_log_ms = now;
                ESP_LOGI(TAG, "speaker: voice src %d dropped (src %d owns)", idx, v);
            }
            return false;
        }
    }
    s_voice_last_active_ms[idx] = now;
    return true;
}

static void voice_fifo_push(const int idx, const int16_t *samples, size_t count) {
    if (s_voice_fifo_mutex == nullptr) {
        s_voice_fifo_mutex = xSemaphoreCreateMutexStatic(&s_voice_fifo_mutex_buf);
    }
    if (s_voice_fifo_mutex == nullptr ||
        xSemaphoreTake(s_voice_fifo_mutex, pdMS_TO_TICKS(5)) != pdTRUE) {
        return;
    }
    int16_t *fifo = s_voice_fifo[idx];
    // Drop-oldest on overflow so one fast source caps at 120 ms of latency
    // instead of flooding the mix.
    if (count > kVoiceFifoSamples) {
        samples += count - kVoiceFifoSamples;
        count = kVoiceFifoSamples;
    }
    size_t room = kVoiceFifoSamples - s_voice_fifo_count[idx];
    if (count > room) {
        const size_t drop = count - room;
        s_voice_fifo_head[idx] = static_cast<uint16_t>((s_voice_fifo_head[idx] + drop) % kVoiceFifoSamples);
        s_voice_fifo_count[idx] -= static_cast<uint16_t>(drop);
    }
    const size_t tail = (s_voice_fifo_head[idx] + s_voice_fifo_count[idx]) % kVoiceFifoSamples;
    const size_t first = (count <= kVoiceFifoSamples - tail) ? count : (kVoiceFifoSamples - tail);
    memcpy(fifo + tail, samples, first * sizeof(int16_t));
    const size_t second = count - first;
    if (second > 0u) {
        memcpy(fifo, samples + first, second * sizeof(int16_t));
    }
    s_voice_fifo_count[idx] += static_cast<uint16_t>(count);
    s_voice_last_active_ms[idx] = (uint32_t)(esp_timer_get_time() / 1000ULL);
    xSemaphoreGive(s_voice_fifo_mutex);
}

// Pop up to `count` samples from one voice FIFO under s_voice_fifo_mutex.
// Uses playing hysteresis (matching s_output_queue_playing) so once primed at
// >= kVoiceFifoPrimeSamples the FIFO drains smoothly down to 0 without 10 ms gaps.
static size_t voice_fifo_pop_locked(const int idx, int16_t *dst, const size_t count) {
    if (!s_voice_fifo_playing[idx]) {
        if (s_voice_fifo_count[idx] < kVoiceFifoPrimeSamples) {
            return 0u;
        }
        s_voice_fifo_playing[idx] = true;
    }
    const size_t avail = s_voice_fifo_count[idx];
    if (avail == 0u) {
        s_voice_fifo_playing[idx] = false;
        return 0u;
    }
    const size_t n = (avail < count) ? avail : count;
    const int16_t *fifo = s_voice_fifo[idx];
    const size_t head = s_voice_fifo_head[idx];
    const size_t first = (n <= kVoiceFifoSamples - head) ? n : (kVoiceFifoSamples - head);
    memcpy(dst, fifo + head, first * sizeof(int16_t));
    const size_t second = n - first;
    if (second > 0u) {
        memcpy(dst + first, fifo, second * sizeof(int16_t));
    }
    s_voice_fifo_head[idx] = static_cast<uint16_t>((head + n) % kVoiceFifoSamples);
    s_voice_fifo_count[idx] -= static_cast<uint16_t>(n);
    if (s_voice_fifo_count[idx] == 0u) {
        s_voice_fifo_playing[idx] = false;
    }
    return n;
}

static void voice_mix_accumulate(int16_t *frame, const size_t count) {
    if (s_voice_fifo_mutex == nullptr ||
        xSemaphoreTake(s_voice_fifo_mutex, pdMS_TO_TICKS(5)) != pdTRUE) {
        return;
    }
    int16_t tmp[kFrameSamples];
    for (int v = 0; v < kVoiceFifoCount; ++v) {
        const size_t n = voice_fifo_pop_locked(v, tmp, count);
        for (size_t i = 0; i < n; ++i) {
            const int32_t sum = static_cast<int32_t>(frame[i]) + tmp[i];
            frame[i] = sum > 32767 ? 32767 : (sum < -32768 ? -32768 : static_cast<int16_t>(sum));
        }
    }
    xSemaphoreGive(s_voice_fifo_mutex);
}

static void speaker_sink_write(uint8_t source_id,
                               const int16_t *samples,
                               size_t sample_count,
                               void *) {
    const int voice_idx = voice_source_index(source_id);
    if (voice_idx >= 0) {
        if (voice_mix_enabled()) {
            voice_fifo_push(voice_idx, samples, sample_count);
            return;
        }
        if (!speaker_voice_arbitrate(voice_idx)) {
            return;
        }
    }
    (void)output_queue_push_ex(samples, sample_count, true,
                               voice_idx >= 0 ? kNetworkVoicePrimeSamples : 0u);
}

static void ensure_speaker_sink_registered(void) {
    if (!s_speaker_sink_registered) {
        s_speaker_sink_registered =
            AudioRouter_RegisterSink(AUDIO_SINK_SPEAKER, 16000u, speaker_sink_write, nullptr);
    }
}

#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
// Sink for echo-cancelled audio from the AEC processor: push it to the audio
// router exactly as raw mic capture would have been. The AFE outputs 8 kHz
// frames (it downsamples internally); the raw path pushes 16 kHz.
static void audio_aec_output(const int16_t *clean, size_t count, void *) {
    if (AEC_IsRuntimeActive()) {
        AudioRouter_PushFrame(AUDIO_SRC_MIC, 8000u, clean, count);
    }
}
#endif

static void audio_passthrough_task(void *) {
    static int16_t frame[kFrameSamples];
    static int16_t playback_frame[kFrameSamples];

    while (s_passthrough_running) {
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
        static int16_t ref_frame[kFrameSamples];
        static int16_t network_ref_frame[kFrameSamples];
        const bool software_filter_enabled = s_mic_hpf_enabled;
        const bool afe_ready = AEC_IsReady();
        const bool processed_route = AEC_IsRuntimeActive();
        const bool needs_ref = afe_ready && AEC_UsesReference();
        if (!i2s_read_frame(frame, needs_ref ? ref_frame : nullptr)) {
            ESP_LOGI(TAG, "i2s_read_frame failed");
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }

        loop_stats_feed(frame, kFrameSamples);
        audio_log_mic_frame_stats(frame);
        SIGNALING_FeedRawMic(frame, kFrameSamples);
        SSTV_SERVICE_FeedRawMic(frame, kFrameSamples);
        if (software_filter_enabled) {
            mic_hpf_apply(frame, kFrameSamples);
        }
        VOX_ProcessFrame(frame, kFrameSamples);

        // Full bypass when both AEC and AI noise are runtime-disabled: skip
        // AEC_SubmitCapture() entirely so the AFE goes idle (no NSNET2 RNN
        // inference, no feed-buffer churn). The frame hook below runs the
        // raw mic stream directly. When the user toggles either flag back
        // on, AEC_IsRuntimeActive() flips true and we start submitting
        // again; the AFE recovers state within a few frames.
        if (afe_ready && processed_route) {
            const int16_t *ref = nullptr;
            // Only resolve a reference when AEC is actually selected at
            // runtime. With AEC off but AI noise on (processed_route still
            // true), leave ref = nullptr so AEC_SubmitCapture feeds zeros
            // for the reference slot -- NSNET2 keeps running, echo
            // subtraction becomes a no-op.
            if (needs_ref && AEC_IsRuntimeAecEnabled()) {
                if (s_aec_reference_source == 1u) {
                    ref = ref_frame;
                } else {
                    aec_network_ref_read(network_ref_frame, kFrameSamples);
                    ref = network_ref_frame;
                }
            }
            AEC_SubmitCapture(frame, ref, kFrameSamples);
        }
        if (!processed_route) {
            AudioRouter_PushFrame(AUDIO_SRC_MIC, 16000u, frame, kFrameSamples);
        }
#else
        if (!i2s_read_frame(frame)) {
            ESP_LOGI(TAG, "i2s_read_frame failed");
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }

        loop_stats_feed(frame, kFrameSamples);
        audio_log_mic_frame_stats(frame);
        SIGNALING_FeedRawMic(frame, kFrameSamples);
        SSTV_SERVICE_FeedRawMic(frame, kFrameSamples);
        mic_hpf_apply(frame, kFrameSamples);
        VOX_ProcessFrame(frame, kFrameSamples);

        AudioRouter_PushFrame(AUDIO_SRC_MIC, 16000u, frame, kFrameSamples);
#endif

        // RX mode: DAC plays whatever is in the output queue (16 kHz voice
        // domain; the router upsampled any 8 kHz source at delivery). If the
        // queue is empty, write silence so the DAC stays at VMID. In mix mode
        // the four network-voice FIFOs are sample-summed on top (tones and
        // sidetones still come through the main queue).
        (void)output_queue_pop_frame(playback_frame, kFrameSamples);
        if (voice_mix_enabled()) {
            voice_mix_accumulate(playback_frame, kFrameSamples);
        }
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
        if (s_local_loopback) {
            memcpy(playback_frame, frame, kFrameBytes);
            static uint32_t s_loop_log_ms = 0;
            const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
            if (now_ms - s_loop_log_ms >= 1000u) {
                s_loop_log_ms = now_ms;
                int16_t peak = 0;
                for (size_t i = 0; i < kFrameSamples; ++i) {
                    const int32_t mag = frame[i] < 0 ? -frame[i] : frame[i];
                    if (mag > peak) peak = (int16_t)mag;
                }
                ESP_LOGI(TAG, "loopback: mic->DAC active, mic peak=%d", peak);
            }
        }
#endif
        speaker_hpf_apply(playback_frame, kFrameSamples);
        aec_network_ref_push(playback_frame, kFrameSamples);
        if (!i2s_write_frame(playback_frame)) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        maybe_i2s_path_heal();
        taskYIELD();
    }

    i2s_clear_dma();
    s_passthrough_task_exited = true;
    // This task has a WithCaps PSRAM stack. Park it and let
    // AUDIO_StopPassthrough() perform the recommended external deletion.
    vTaskSuspend(nullptr);
}

} // namespace

extern "C" bool AUDIO_SetupI2S(void) {
    ensure_speaker_sink_registered();
    return i2s_setup();
}

extern "C" bool AUDIO_GetI2SHandles(i2s_chan_handle_t *tx_handle, i2s_chan_handle_t *rx_handle) {
    if (!s_i2s_ready || s_i2s_tx == nullptr || s_i2s_rx == nullptr) {
        return false;
    }
    if (tx_handle != nullptr) {
        *tx_handle = s_i2s_tx;
    }
    if (rx_handle != nullptr) {
        *rx_handle = s_i2s_rx;
    }
    return true;
}

extern "C" bool AUDIO_ReconfigureOutput(const uint32_t sample_rate_hz,
                                         const uint8_t bits_per_sample) {
    if (!s_i2s_ready || s_i2s_tx == nullptr || s_passthrough_task != nullptr ||
        sample_rate_hz < 8000u || sample_rate_hz > 96000u ||
        bits_per_sample != 16u) {
        return false;
    }

    const uint32_t old_rate = s_i2s_output_rate_hz;
    const uint8_t old_bits = s_i2s_output_bits;
    const bool was_enabled = i2s_channel_is_enabled(s_i2s_tx);
    if (was_enabled && i2s_channel_disable(s_i2s_tx) != ESP_OK) {
        ESP_LOGE(TAG, "media: disable I2S TX failed");
        return false;
    }
    s_i2s_tx_enabled = false;

    i2s_std_slot_config_t slot_cfg =
        I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                            I2S_SLOT_MODE_STEREO);
    slot_cfg.slot_bit_width = I2S_SLOT_BIT_WIDTH_16BIT;
    slot_cfg.slot_mask = I2S_STD_SLOT_BOTH;
    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate_hz);
    clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    esp_err_t err = i2s_channel_reconfig_std_slot(s_i2s_tx, &slot_cfg);
    if (err == ESP_OK) {
        err = i2s_channel_reconfig_std_clock(s_i2s_tx, &clk_cfg);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_i2s_tx);
    }
    if (err == ESP_OK) {
        s_i2s_tx_enabled = true;
        s_i2s_output_rate_hz = sample_rate_hz;
        s_i2s_output_bits = bits_per_sample;
        i2s_clear_dma();
        ESP_LOGI(TAG, "media: I2S TX %luHz/%ubit/stereo, MCLK=%luHz",
                 static_cast<unsigned long>(sample_rate_hz),
                 static_cast<unsigned>(bits_per_sample),
                 static_cast<unsigned long>(sample_rate_hz * 256u));
        return true;
    }

    ESP_LOGE(TAG, "media: I2S TX reconfigure failed: %s; restoring %luHz/%ubit",
             esp_err_to_name(err),
             static_cast<unsigned long>(old_rate),
             static_cast<unsigned>(old_bits));

    // Best-effort rollback. The public API currently accepts 16-bit only, so
    // both the requested and previous slot layouts are identical.
    i2s_std_clk_config_t rollback_clk = I2S_STD_CLK_DEFAULT_CONFIG(old_rate);
    rollback_clk.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    (void)i2s_channel_reconfig_std_slot(s_i2s_tx, &slot_cfg);
    (void)i2s_channel_reconfig_std_clock(s_i2s_tx, &rollback_clk);
    if (i2s_channel_enable(s_i2s_tx) == ESP_OK) {
        s_i2s_tx_enabled = true;
    }
    return false;
}

// Debug/self-heal: rebuild the I2S TX channel without touching the codec.
// NVS/flash writes stall the whole MSPI bus far longer than the shallow DMA
// ring covers, which can leave the TX path in a persistently bad state;
// re-initialising the channel clears it (AT+I2SRESET).
extern "C" bool AUDIO_ResetOutputPath(void) {
    if (!s_i2s_ready) {
        return false;
    }
    const bool was_running = s_passthrough_task != nullptr;
    if (was_running) {
        AUDIO_StopPassthrough();
    }
    const bool ok = AUDIO_ReconfigureOutput(kSampleRate, 16u);
    if (was_running && !AUDIO_StartPassthrough()) {
        return false;
    }
    return ok;
}

extern "C" bool AUDIO_WriteOutput(const void *pcm, const size_t bytes) {
    if (!s_i2s_ready || s_i2s_tx == nullptr || !s_i2s_tx_enabled ||
        pcm == nullptr || bytes == 0u) {
        return false;
    }

    size_t written_total = 0u;
    while (written_total < bytes) {
        size_t written = 0u;
        const esp_err_t err = i2s_channel_write(
            s_i2s_tx,
            static_cast<const uint8_t *>(pcm) + written_total,
            bytes - written_total,
            &written,
            pdMS_TO_TICKS(100));
        written_total += written;
        if (err == ESP_ERR_TIMEOUT) {
            // Same flash-stall contract as the passthrough pump: retry the
            // remainder; partial bytes are already committed at dma.rw_pos.
            i2s_timeout_note("tx");
            continue;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "media: I2S write failed: %s", esp_err_to_name(err));
            return false;
        }
        if (written == 0u) {
            vTaskDelay(1);
            continue;
        }
    }
    return true;
}

extern "C" bool AUDIO_IsPassthroughRunning(void) {
    return s_passthrough_task != nullptr;
}

extern "C" bool AUDIO_StartPassthrough(void) {
    ensure_speaker_sink_registered();
    if (!s_i2s_ready && !i2s_setup()) {
        return false;
    }

    if (s_passthrough_task != nullptr) {
#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
        if (!s_aec_deferred && !s_aec_init_attempted) {
            // Passthrough started earlier in lightweight provisioning mode
            // with AEC deferred; stop briefly so AEC_Init + runtime routing
            // flags come up race-free before capture frames resume.
            AUDIO_StopPassthrough();
        } else {
            return true;
        }
#else
        return true;
#endif
    }

#if defined(NRL_ENABLE_AUDIO_AFE) && NRL_ENABLE_AUDIO_AFE
    if (!s_aec_deferred && !s_aec_init_attempted) {
        s_aec_init_attempted = true;
        // Bring up esp-sr before the passthrough task starts feeding it. Runtime
        // switches only choose whether to use processed frames and which reference
        // source to feed; the resident AFE stays alive.
        const ExternalRadioConfig *aec_cfg = EXTERNAL_RADIO_GetConfig();
        const bool runtime_ai_noise = (aec_cfg != nullptr) && aec_cfg->ai_noise_enabled;
        AUDIO_SetAecReferenceSource((aec_cfg != nullptr) ? aec_cfg->aec_reference_source : 0u);
#if defined(NRL_ENABLE_AEC) && NRL_ENABLE_AEC
        const bool afe_has_aec = true;
        const bool runtime_aec = (aec_cfg != nullptr) && aec_cfg->aec_enabled;
#else
        const bool afe_has_aec = false;
        const bool runtime_aec = false;
#endif
        // Load the NSNET2 noise-suppression model only when AI noise is enabled in
        // config (it defaults off). esp-sr needs a ~50 KB *contiguous internal* DRAM
        // block for the model's working set (its flash reader guards access with an
        // internal-RAM mutex), and MORE_PSRAM can't relocate that. Once WiFi/BT/
        // ESP-NOW/LVGL are up the largest free internal block is well under that, so
        // loading it resident asserts at boot. Runtime enabling goes through
        // AEC_Reconfigure. The AEC-only path (below) fits and stays resident.
        const bool afe_has_ai_noise = runtime_ai_noise;
        ESP_LOGI(TAG, "AEC init: internal DRAM free=%u largest=%u (aec=%u ai_noise=%u)",
                 static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                 afe_has_aec ? 1u : 0u, afe_has_ai_noise ? 1u : 0u);
        AEC_SetOutputCallback(audio_aec_output, nullptr);
        if (AEC_Init(afe_has_aec, afe_has_ai_noise)) {
            AEC_SetRuntimeEnabled(runtime_aec, runtime_ai_noise);
            ESP_LOGI(TAG, "esp-sr resident: aec_cap=%u ai_cap=%u route_aec=%u route_ai=%u (DRAM free=%u)",
                     afe_has_aec ? 1u : 0u,
                     afe_has_ai_noise ? 1u : 0u,
                     runtime_aec ? 1u : 0u,
                     runtime_ai_noise ? 1u : 0u,
                     static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
        } else {
            ESP_LOGI(TAG, "esp-sr resident init failed -- mic uplink falls back to raw");
        }
    } else if (s_aec_deferred) {
        ESP_LOGI(TAG, "AEC init deferred (offline/lightweight audio mode)");
    }
#endif

    const ExternalRadioConfig *vox_cfg = EXTERNAL_RADIO_GetConfig();
    if (vox_cfg != nullptr) {
        VOX_Configure(vox_cfg->vox_enabled,
                      static_cast<int>(vox_cfg->vox_open_db),
                      static_cast<int>(vox_cfg->vox_close_db),
                      vox_cfg->vox_attack_ms,
                      vox_cfg->vox_hang_ms);
    }

    s_passthrough_running = true;
    // Stack lives in PSRAM (MALLOC_CAP_SPIRAM): 8 KB is too big to find as a
    // contiguous block in internal SRAM once AEC_Init has done its ~50 KB of
    // mallocs just above. The passthrough task only touches DMA buffers,
    // I2S/I2C drivers, codec register state, AEC feed/output queues, and the
    // (already PSRAM-resident) G.711 encode LUT -- none of which require
    // stack access while flash cache is disabled, so PSRAM stack is safe.
    //
    // Pinned to core 1: WiFi driver and lwIP TCPIP task run on core 0, and
    // unpinned audio task migration onto core 0 mid-frame is one of the
    // sources of voice-packet send-time jitter visible on the wire. Keeping
    // the audio task isolated on core 1 also matches the AEC fetch task,
    // which is already core-1 pinned.
    // Priority 10: above the priority-5 mainLoopTask (which round-robins
    // WifiConfigPortal_Poll, BLEConfig_Poll, Display_Poll on the same core).
    // At equal priority the polls block audio frames for tens of ms at a
    // time, which shows up as a "2-packet pair every ~100 ms" pattern on
    // the wire. Audio task must preempt the polls, not share with them.
    // Well below WiFi (23) / TCPIP (~18) so we don't starve the network.
    // 32 KB stack (PSRAM, so the size is nearly free): the router sinks run
    // inline on this task, and the Opus TX encode (espnow/uplink sink ->
    // OPUS_VOICE_EncProcess, libopus complexity 10) overflows an 8 KB stack
    // the moment the first frame is encoded.
    s_passthrough_task_exited = false;
    if (xTaskCreatePinnedToCoreWithCaps(audio_passthrough_task,
                                        "audio_passthrough",
                                        32768,
                                        nullptr,
                                        10,
                                        &s_passthrough_task,
                                        1,
                                        MALLOC_CAP_SPIRAM) != pdPASS) {
        s_passthrough_running = false;
        s_passthrough_task = nullptr;
        return false;
    }

    return true;
}

extern "C" void AUDIO_StopPassthrough(void) {
    if (s_passthrough_task == nullptr) {
        return;
    }

    s_passthrough_running = false;
    for (int wait = 0; wait < 50 && !s_passthrough_task_exited; ++wait) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (s_passthrough_task != nullptr) {
        if (!s_passthrough_task_exited) {
            ESP_LOGW(TAG, "passthrough task did not stop cleanly; forcing delete");
        }
        vTaskDeleteWithCaps(s_passthrough_task);
        s_passthrough_task = nullptr;
    }
    s_passthrough_task_exited = false;
}

extern "C" void AUDIO_SetMode(const AUDIO_Mode_t mode) {
    s_audio_mode = mode;
}

extern "C" AUDIO_Mode_t AUDIO_GetMode(void) {
    return s_audio_mode;
}

extern "C" size_t AUDIO_QueueOutputSamples(const int16_t *samples, size_t sample_count) {
    const size_t written = output_queue_push(samples, sample_count);
    if (written < sample_count) {
        s_out_short_write_samples += static_cast<uint32_t>(sample_count - written);
    }
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if (written != sample_count && (now - s_last_output_queue_log_ms) >= 1000u) {
        s_last_output_queue_log_ms = now;
        ESP_LOGI(TAG, "queue short write samples=%u written=%u",
                 static_cast<unsigned>(sample_count),
                 static_cast<unsigned>(written));
    }
    return written;
}

extern "C" void AUDIO_ClearOutputQueue(void) {
    output_queue_clear();
}

extern "C" void AUDIO_LoopStatsBegin(void) {
    s_loop_frames = 0;
    s_loop_bigdiff = 0;
    s_loop_maxdiff = 0;
    s_loop_sum_sq = 0;
    s_loop_stats_enabled = true;
}

extern "C" void AUDIO_SetLocalLoopback(bool enabled) {
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
    s_local_loopback = enabled;
#else
    (void)enabled;
#endif
}

extern "C" bool AUDIO_LocalLoopbackActive(void) {
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
    return s_local_loopback;
#else
    return false;
#endif
}

extern "C" void AUDIO_SetAecDeferred(bool deferred) {
    s_aec_deferred = deferred;
}

extern "C" bool AUDIO_IsAecDeferred(void) {
    return s_aec_deferred;
}

extern "C" void AUDIO_LoopStatsEnd(uint32_t *frames,
                                   uint32_t *bigdiff,
                                   uint32_t *maxdiff,
                                   uint32_t *rms) {
    s_loop_stats_enabled = false;
    const uint32_t n_frames = s_loop_frames;
    if (frames != nullptr) *frames = n_frames;
    if (bigdiff != nullptr) *bigdiff = s_loop_bigdiff;
    if (maxdiff != nullptr) *maxdiff = s_loop_maxdiff;
    if (rms != nullptr) {
        const uint64_t samples = static_cast<uint64_t>(n_frames) * (kFrameSamples - 1u);
        *rms = (samples > 0u)
            ? static_cast<uint32_t>(sqrt(static_cast<double>(s_loop_sum_sq) /
                                         static_cast<double>(samples)))
            : 0u;
    }
}


extern "C" void AUDIO_GetOutputQueueDebug(size_t *queued_samples,
                                          uint32_t *underrun_frames,
                                          uint32_t *short_write_samples,
                                          uint32_t *rx_timeouts,
                                          uint32_t *tx_timeouts) {
    output_queue_init();
    size_t count = 0;
    if (s_output_queue_mutex != nullptr &&
        xSemaphoreTake(s_output_queue_mutex, pdMS_TO_TICKS(5)) == pdTRUE) {
        count = s_output_queue_count;
        xSemaphoreGive(s_output_queue_mutex);
    }
    if (queued_samples != nullptr) *queued_samples = count;
    if (underrun_frames != nullptr) *underrun_frames = s_out_underrun_frames;
    if (short_write_samples != nullptr) *short_write_samples = s_out_short_write_samples;
    if (rx_timeouts != nullptr) *rx_timeouts = s_i2s_rx_timeouts;
    if (tx_timeouts != nullptr) *tx_timeouts = s_i2s_tx_timeouts;
}

extern "C" void AUDIO_SetAecReferenceSource(const uint8_t source) {
    s_aec_reference_source = (source == 1u) ? 1u : 0u;
    aec_network_ref_clear();
}

extern "C" void AUDIO_SetMicHpfEnabled(const bool enabled) {
    if (s_mic_hpf_enabled != enabled) {
        s_mic_hpf_reset_pending = true;
        s_mic_hpf_enabled = enabled;
        ESP_LOGI(TAG, "mic HPF %s (4th-order Butterworth, fc=200Hz @ fs=%dHz)",
                 enabled ? "ENABLED" : "disabled", kSampleRate);
    }
}

extern "C" bool AUDIO_GetMicHpfEnabled(void) {
    return s_mic_hpf_enabled;
}

extern "C" void AUDIO_SetSpeakerHpfEnabled(const bool enabled) {
    if (s_speaker_hpf_enabled != enabled) {
        s_speaker_hpf_reset_pending = true;
        s_speaker_hpf_enabled = enabled;
        ESP_LOGI(TAG, "speaker HPF %s (4th-order Butterworth, fc=200Hz @ fs=%dHz)",
                 enabled ? "ENABLED" : "disabled", kSampleRate);
    }
}

extern "C" bool AUDIO_GetSpeakerHpfEnabled(void) {
    return s_speaker_hpf_enabled;
}

extern "C" void AUDIO_MicHpfSelfTest(float *dc_out_rms, float *square_out_rms) {
    // Run on private local biquad state so live mic audio is never disturbed.
    int16_t buf[kFrameSamples];
    Hpf200State st = {};
    float acc = 0.0f;
    for (int rep = 0; rep < 20; ++rep) {
        for (size_t i = 0; i < kFrameSamples; ++i) buf[i] = 2000;
        hpf200_apply(st, buf, kFrameSamples);
    }
    for (size_t i = 0; i < kFrameSamples; ++i) acc += static_cast<float>(buf[i]) * static_cast<float>(buf[i]);
    if (dc_out_rms != nullptr) *dc_out_rms = sqrtf(acc / static_cast<float>(kFrameSamples));

    hpf200_reset(st);
    for (int rep = 0; rep < 20; ++rep) {
        for (size_t i = 0; i < kFrameSamples; ++i) buf[i] = (i & 1u) ? 8000 : -8000;
        hpf200_apply(st, buf, kFrameSamples);
    }
    acc = 0.0f;
    for (size_t i = 0; i < kFrameSamples; ++i) acc += static_cast<float>(buf[i]) * static_cast<float>(buf[i]);
    if (square_out_rms != nullptr) *square_out_rms = sqrtf(acc / static_cast<float>(kFrameSamples));
}

extern "C" void AUDIO_SetMicPcmGain(const uint16_t gain_milli) {
    const uint16_t normalized = (gain_milli >= 100u && gain_milli <= 5000u)
                                    ? gain_milli
                                    : 1000u;
    if (s_mic_pcm_gain_milli != normalized) {
        s_mic_pcm_gain_milli = normalized;
        s_mic_pcm_gain_q10 = (static_cast<int32_t>(normalized) * 1024 + 500) / 1000;
        ESP_LOGI(TAG, "mic PCM gain=%u.%03ux",
                 static_cast<unsigned>(normalized / 1000u),
                 static_cast<unsigned>(normalized % 1000u));
    }
}

extern "C" uint16_t AUDIO_GetMicPcmGain(void) {
    return s_mic_pcm_gain_milli;
}

extern "C" int AUDIO_GetSampleRate(void) {
    return kSampleRate;
}

extern "C" size_t AUDIO_GetFrameSamples(void) {
    return kFrameSamples;
}

extern "C" bool AUDIO_PlayTestTone(const uint32_t durationMs) {
    if (!s_i2s_ready && !i2s_setup()) {
        return false;
    }

    const AUDIO_Mode_t previous_mode = s_audio_mode;
    const bool was_running = (s_passthrough_task != nullptr);
    if (was_running) {
        AUDIO_StopPassthrough();
    }

    s_audio_mode = AUDIO_MODE_RECEIVE;

    static int16_t frame[kFrameSamples];
    size_t total_samples = (static_cast<size_t>(kSampleRate) * durationMs) / 1000u;
    if (total_samples == 0) {
        total_samples = kFrameSamples;
    }

    float phase = 0.0f;
    const float step = (kTwoPi * kToneFrequency) / static_cast<float>(kSampleRate);

    bool ok = true;
    size_t produced = 0;
    while (produced < total_samples) {
        const size_t samples_this = (total_samples - produced < kFrameSamples)
                                      ? (total_samples - produced)
                                      : kFrameSamples;

        for (size_t i = 0; i < samples_this; ++i) {
            const int16_t sample = static_cast<int16_t>(sinf(phase) * kToneAmplitude * static_cast<float>(INT16_MAX));
            frame[i] = sample;

            phase += step;
            if (phase >= kTwoPi) {
                phase -= kTwoPi;
            }
        }

        if (samples_this < kFrameSamples) {
            memset(frame + samples_this, 0, (kFrameSamples - samples_this) * sizeof(int16_t));
        }

        if (!i2s_write_frame(frame)) {
            ok = false;
            break;
        }

        produced += samples_this;
    }

    i2s_clear_dma();

    if (was_running && !AUDIO_StartPassthrough()) {
        ok = false;
    }

    s_audio_mode = previous_mode;
    return ok;
}

extern "C" bool AUDIO_RecordMicAndPlayback(uint32_t durationMs) {
    if (!s_i2s_ready && !i2s_setup()) {
        return false;
    }

    if (durationMs == 0U) {
        durationMs = 3000U;
    } else if (durationMs > 30000U) {
        durationMs = 30000U;
    }

    size_t total_samples = static_cast<size_t>((static_cast<uint64_t>(kSampleRate) * durationMs) / 1000ULL);
    if (total_samples == 0U) {
        total_samples = kFrameSamples;
    }

    int16_t *recorded = static_cast<int16_t *>(
        heap_caps_malloc(total_samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!recorded) {
        recorded = static_cast<int16_t *>(malloc(total_samples * sizeof(int16_t)));
    }
    if (!recorded) {
        return false;
    }

    const AUDIO_Mode_t previous_mode = s_audio_mode;
    const bool was_running = (s_passthrough_task != nullptr);
    if (was_running) {
        AUDIO_StopPassthrough();
    }

    bool ok = true;
    static int16_t frame[kFrameSamples];
    size_t captured = 0U;

    s_audio_mode = AUDIO_MODE_RECEIVE;
    i2s_clear_dma();
    while (captured < total_samples) {
        if (!i2s_read_frame(frame)) {
            ok = false;
            break;
        }

        const size_t samples_this = ((total_samples - captured) < kFrameSamples)
                                        ? (total_samples - captured)
                                        : kFrameSamples;
        memcpy(recorded + captured, frame, samples_this * sizeof(int16_t));
        captured += samples_this;
    }

    if (ok) {
        i2s_clear_dma();

        size_t played = 0U;
        while (played < captured) {
            const size_t samples_this = ((captured - played) < kFrameSamples)
                                            ? (captured - played)
                                            : kFrameSamples;

            if (samples_this < kFrameSamples) {
                memcpy(frame, recorded + played, samples_this * sizeof(int16_t));
                memset(frame + samples_this, 0, (kFrameSamples - samples_this) * sizeof(int16_t));
            } else {
                memcpy(frame, recorded + played, kFrameBytes);
            }

            if (!i2s_write_frame(frame)) {
                ok = false;
                break;
            }
            played += samples_this;
        }

        i2s_clear_dma();
    }

    free(recorded);

    if (was_running && !AUDIO_StartPassthrough()) {
        ok = false;
    }

    s_audio_mode = previous_mode;
    return ok;
}
