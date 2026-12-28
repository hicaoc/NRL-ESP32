#include "status_io.h"

#include "board_pins.h"
#include "external_radio.h"
#include "ptt_output.h"
#include "vox.h"
#include "../../services/comm_mode.h"

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
#include "bh4tdv_rf_io.h"
#endif

#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
#include "audio_passthrough.h"
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
#include "es8311.h"
#endif
#endif

#if NRL_BOARD_IS_GEZIPAI_FAMILY || NRL_BOARD == NRL_BOARD_S31_KORVO || \
    NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_ESP_MOSAICO
#include "external_radio.h"
#include "es8311.h"
#include "../../lib/nrl_bt_hfp.h"  // route the volume keys to a connected headset
#include "../../services/cw_service.h"
#include "../../services/espnow_link.h"
#include "../../services/fmo_qso.h"
#include "../../services/fmo_service.h"
#if NRL_BOARD_IS_GEZIPAI_FAMILY
#include "display.h"
#endif
#endif

#if NRL_BOARD == NRL_BOARD_S31_KORVO
#include "bsp/led.h"  // vendored ESP32-S31-Korvo BSP: WS2812 status LED (GPIO37)
#elif NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_BH4TDV_RF || NRL_BOARD == NRL_BOARD_BI4UMD
#include <led_strip.h>
#endif

#if NRL_BOARD == NRL_BOARD_ESP_MOSAICO
#include "mosaico_variant.h"
// V1.2 boards route GPIO3 to I2C SCL, so the status LED exists on v1.0 only.
static inline int pinLedNet() { return MosaicoVariant_StatusLedPin(); }
#else
#define pinLedNet() NRL_PIN_LED_NET
#endif

#ifdef ENABLE_OPENCV
#include "../opencv/Arduino.hpp"
#endif

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if NRL_BOARD_IS_GEZIPAI_FAMILY || NRL_BOARD == NRL_BOARD_S31_KORVO || \
    NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_ESP_MOSAICO
#include <freertos/semphr.h>
#endif

static const char *TAG = "IO";

namespace {

constexpr unsigned long kSlowBlinkMs = 500UL;
constexpr unsigned long kHeartbeatMissedBlinkMs = 6500UL;
// Boot LED self-check duration: every status LED lights for this long at
// power-on so a dead LED is immediately visible.
constexpr unsigned long kLedSelftestMs = 1000UL;
// Both nrl_main_loop (20 ms cadence) and nrl_audio_bridge (10 ms cadence) call
// STATUS_IO_Poll(); suppress duplicates instead of sampling the same ADC
// ladder twice. 15 ms (not 10) so the outcome is phase-independent: with a
// 10 ms gate, boot phase decided WHICH task paid the ~650 us scan every cycle
// (observed as status avg 62 us vs 645 us across boots in AT+LOOP). At 15 ms
// the effective scan rate settles at one per ~20 ms for every phase -- half
// the ADC cost, still several times faster than the button debounce timing.
constexpr unsigned long kStatusPollMinIntervalMs = 15UL;

inline unsigned long nrl_millis_now() { return (unsigned long)(esp_timer_get_time() / 1000ULL); }

// Indicator LEDs are wired active-low (GPIO sinks current): driving the pin
// LOW lights the LED, HIGH turns it off.
static void writeLed(const int pin, const bool on)
{
    if (pin < 0) {
        return;
    }
    gpio_set_level((gpio_num_t)pin, on ? 0 : 1);
}

[[maybe_unused]] static void initInputPullupPin(const int pin)
{
    if (pin < 0) return;
    gpio_reset_pin((gpio_num_t)pin);
    gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode((gpio_num_t)pin, GPIO_PULLUP_ONLY);
}

[[maybe_unused]] static void initOutputPin(const int pin)
{
    if (pin < 0) return;
    gpio_reset_pin((gpio_num_t)pin);
    gpio_set_direction((gpio_num_t)pin, GPIO_MODE_OUTPUT);
}

static void writeRadioPtt(const bool active)
{
#if (defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0) || \
    (defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0)
    const ExternalRadioConfig *config = EXTERNAL_RADIO_GetConfig();
    // Port selector: on single-PTT boards the config field is unused and
    // stays at the PTT1 default, so PTT_OUT always keys there.
    const uint8_t select = config != nullptr ? config->ptt_output_select
                                             : EXTERNAL_RADIO_PTT_OUTPUT_1;
#endif
#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    const bool ptt1_on = active && (select != EXTERNAL_RADIO_PTT_OUTPUT_2);
    gpio_set_level((gpio_num_t)NRL_PIN_PTT_OUT, NrlPttOutputLevel(ptt1_on, 1u));
#endif
#if defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0
    const uint8_t active_level = config != nullptr ? config->ptt2_active_level
                                                   : NRL_PTT2_ACTIVE_LEVEL;
    const bool ptt2_on = active && (select != EXTERNAL_RADIO_PTT_OUTPUT_1);
    gpio_set_level((gpio_num_t)NRL_PIN_PTT2_OUT,
                   NrlPttOutputLevel(ptt2_on, active_level));
#endif
}

static bool blinkPhase(const unsigned long now_ms, const unsigned long period_ms)
{
    return ((now_ms / period_ms) & 1UL) == 0UL;
}

// Boot self-check shared by all boards with status LEDs: light every LED for
// kLedSelftestMs at power-on, then resume normal status indication. The boot
// path is not blocked; STATUS_IO_Poll() keeps running the button/PTT state
// machines and only suppresses the LED updates during the window.
unsigned long s_led_selftest_start_ms = 0UL;

bool ledSelftestActive(const unsigned long now_ms)
{
    return s_led_selftest_start_ms != 0UL &&
           (now_ms - s_led_selftest_start_ms) < kLedSelftestMs;
}

} // namespace

#if NRL_BOARD_IS_GEZIPAI_FAMILY || NRL_BOARD == NRL_BOARD_S31_KORVO || \
    NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_ESP_MOSAICO

// ============================================================
// 格子派: 3 push buttons (volume +/-, physical PTT) + 3 LEDs.
//   - PTT button: a short press toggles transmit on/off; a long press is
//     momentary (transmit only while held). Transmit is force-stopped once it
//     has been on for the configurable PTT timeout (AT+PTT_TIMEOUT / web).
//   - Yellow LED (NRL_PIN_LED_PTT)  : lit while transmitting (mic uplink).
//   - Green  LED (NRL_PIN_LED_AUDIO): lit while inbound network audio plays.
//   - White  LED (NRL_PIN_LED_NET)  : network/server link status -- solid when
//                                     the server heartbeat is alive, slow
//                                     blink while it is missing.
//   - Volume +/- adjust the ES8311 line-out (speaker) volume.
// ============================================================

namespace {

// Soft PTT is also available on screenless boards, but the following state is
// only meaningful on boards that actually have physical volume/PTT keys. Keep
// it out of the Function CoreBoard binary instead of compiling inert GPIO -1
// paths that generate unused-variable warnings.
constexpr unsigned long kDefaultPttTimeoutMs = 300000UL;

bool s_net_audio_active = false;
bool s_nrl_audio_active = false;
bool s_fmo_audio_active = false;
bool s_aprs_audio_active = false;
bool s_dmr_audio_active = false;
unsigned long s_last_heartbeat_rx_ms = 0UL;
#if NRL_BOARD == NRL_BOARD_S31_KORVO
bool s_ws2812_ready = false;
uint32_t s_ws2812_rgb = UINT32_MAX;
#elif NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_BH4TDV_RF || NRL_BOARD == NRL_BOARD_BI4UMD
led_strip_handle_t s_ws2812 = nullptr;
uint32_t s_ws2812_rgb = UINT32_MAX;
#endif
unsigned long s_last_status_poll_ms = 0UL;

// PTT transmit state also serves soft PTT, so it remains available even when
// a board deliberately has no physical controls.
bool s_tx_active = false;
bool s_tx_latched = false;
bool s_tx_suppressed = false;
bool s_soft_ptt_held = false;
unsigned long s_tx_since_ms = 0UL;
SemaphoreHandle_t s_poll_mutex = nullptr;

#if !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS
constexpr unsigned long kButtonDebounceMs = 30UL;
constexpr unsigned long kVolumeSaveDelayMs = 2000UL;
// Volume +/- auto-repeat: after the first press, wait this long before the
// held button starts firing again, then step at kVolumeRepeatIntervalMs.
constexpr unsigned long kVolumeRepeatDelayMs = 400UL;
constexpr unsigned long kVolumeRepeatIntervalMs = 80UL;
// A press shorter than this toggles the transmit latch; a longer press is a
// momentary (push-to-talk) hold that ends the moment the button is released.
constexpr unsigned long kPttLongPressMs = 500UL;
struct DebouncedButton {
    int pin;
    int raw_level;
    bool pressed;
    unsigned long changed_ms;
};

struct AutoRepeat {
    bool active;
    unsigned long next_fire_ms;
};

[[maybe_unused]] DebouncedButton s_btn_vol_up   = {NRL_PIN_BTN_VOL_UP,   1, false, 0UL};
[[maybe_unused]] DebouncedButton s_btn_vol_down = {NRL_PIN_BTN_VOL_DOWN, 1, false, 0UL};
DebouncedButton s_btn_ptt      = {NRL_PIN_BTN_PTT,      1, false, 0UL};

[[maybe_unused]] AutoRepeat s_btn_vol_up_repeat   = {false, 0UL};
[[maybe_unused]] AutoRepeat s_btn_vol_down_repeat = {false, 0UL};

bool s_volume_dirty = false;
unsigned long s_volume_change_ms = 0UL;
#if NRL_BOARD_IS_GEZIPAI_FAMILY && NRL_BOARD != NRL_BOARD_BH4TDV_RF
bool s_menu_chord_active = false;
bool s_menu_ptt_suppressed_until_release = false;
int s_pending_volume_delta = 0;
unsigned long s_pending_volume_ms = 0UL;
constexpr unsigned long kMenuChordGraceMs = 100UL;
#endif

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
uint8_t s_rf_keys_raw = 0u;
uint8_t s_rf_keys_stable = 0u;
unsigned long s_rf_keys_changed_ms = 0UL;
unsigned long s_rf_up_repeat_ms = 0UL;
unsigned long s_rf_down_repeat_ms = 0UL;
bool s_rf_sql_active = false;
#endif

unsigned long s_ptt_press_ms = 0UL;  // press-down time of the current press

#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
unsigned long s_motor_off_ms = 0UL;
// Button haptic-feedback master switch (Settings page). The incoming-call
// ring bypasses it: an alert is not feedback.
bool s_haptic_enabled = true;
#endif

#if defined(NRL_HAS_ADC_BUTTONS) && NRL_HAS_ADC_BUTTONS
adc_oneshot_unit_handle_t s_button_adc = nullptr;
#if NRL_BOARD != NRL_BOARD_S31_KORVO
adc_cali_handle_t s_button_adc_cali = nullptr;
#endif
bool s_button_adc_ready = false;
bool s_button_adc_cali_ready = false;
int s_button_adc_value = -1;

#if NRL_BOARD == NRL_BOARD_S31_KORVO
// The S31 has no IDF-supported adc_cali scheme (curve/line fitting are both
// disabled in esp_adc/esp32s31). Use the vendored BSP's per-bit-weight
// calibration (vendor/esp32_s31_korvo/esp32_s31_adc_calibration.c) so raw ADC
// counts become true millivolts that match the resistor-ladder thresholds in
// board_pins.h. Without it the code compared raw counts against mV thresholds,
// so the buttons were mismapped (VOL+ acted as PTT, SET did nothing).
extern "C" esp_err_t bsp_s31_adc_calibration_init(adc_oneshot_unit_handle_t handle,
                                                  adc_unit_t unit, adc_channel_t channel);
extern "C" esp_err_t bsp_s31_adc_calibration_raw_to_mv(adc_unit_t unit, int raw,
                                                       int *voltage_mv);
#endif

static bool adcInRange(const int value, const int low, const int high)
{
    return value >= low && value <= high;
}

static int sampleAdcButtonValue()
{
    if (!s_button_adc_ready || s_button_adc == nullptr) {
        return -1;
    }
    int raw_sum = 0;
    int samples = 0;
    for (int i = 0; i < 4; ++i) {
        int raw = 0;
        if (adc_oneshot_read(s_button_adc, NRL_ADC_BUTTON_CHANNEL, &raw) == ESP_OK) {
            raw_sum += raw;
            ++samples;
        }
    }
    if (samples == 0) {
        return -1;
    }
    int value = raw_sum / samples;
#if NRL_BOARD == NRL_BOARD_S31_KORVO
    if (s_button_adc_cali_ready) {
        int voltage_mv = 0;
        if (bsp_s31_adc_calibration_raw_to_mv(ADC_UNIT_1, value, &voltage_mv) == ESP_OK) {
            value = voltage_mv;
        }
    }
#else
    if (s_button_adc_cali_ready && s_button_adc_cali != nullptr) {
        int voltage_mv = 0;
        if (adc_cali_raw_to_voltage(s_button_adc_cali, value, &voltage_mv) == ESP_OK) {
            value = voltage_mv;
        }
    }
#endif
    return value;
}

static int readAdcButtonLevel(const int pin)
{
    const int value = s_button_adc_value;
    if (value < 0) {
        return 1;
    }
    bool pressed = false;
    switch (pin) {
        case NRL_PIN_BTN_VOL_UP:
            pressed = adcInRange(value, NRL_ADC_BTN_VOL_UP_LOW, NRL_ADC_BTN_VOL_UP_HIGH);
            break;
        case NRL_PIN_BTN_VOL_DOWN:
            pressed = adcInRange(value, NRL_ADC_BTN_VOL_DN_LOW, NRL_ADC_BTN_VOL_DN_HIGH);
            break;
        case NRL_PIN_BTN_PTT:
            pressed = adcInRange(value, NRL_ADC_BTN_SET_LOW, NRL_ADC_BTN_SET_HIGH);
            break;
        default:
            break;
    }
    return pressed ? 0 : 1;
}

static void initAdcButtons()
{
    adc_oneshot_unit_init_cfg_t unit_cfg = {};
    unit_cfg.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unit_cfg, &s_button_adc) != ESP_OK) {
        ESP_LOGI(TAG, "ADC button unit init failed");
        return;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {};
    chan_cfg.atten = ADC_ATTEN_DB_0;
    chan_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_oneshot_config_channel(s_button_adc, NRL_ADC_BUTTON_CHANNEL, &chan_cfg) != ESP_OK) {
        ESP_LOGI(TAG, "ADC button channel config failed");
        return;
    }

#if NRL_BOARD == NRL_BOARD_S31_KORVO
    // S31: use the vendored BSP's software calibration (the only correct raw->mV
    // path on this chip). The standard adc_cali schemes below are unsupported.
    if (bsp_s31_adc_calibration_init(s_button_adc, ADC_UNIT_1, NRL_ADC_BUTTON_CHANNEL) == ESP_OK) {
        s_button_adc_cali_ready = true;
    } else {
        ESP_LOGW(TAG, "S31 ADC button calibration failed");
    }
#endif
#if NRL_BOARD != NRL_BOARD_S31_KORVO
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = ADC_UNIT_1;
    cali_cfg.chan = NRL_ADC_BUTTON_CHANNEL;
    cali_cfg.atten = ADC_ATTEN_DB_0;
    cali_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_button_adc_cali) == ESP_OK) {
        s_button_adc_cali_ready = true;
    }
#endif
#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    if (!s_button_adc_cali_ready) {
        adc_cali_line_fitting_config_t cali_cfg = {};
        cali_cfg.unit_id = ADC_UNIT_1;
        cali_cfg.atten = ADC_ATTEN_DB_0;
        cali_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
        if (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_button_adc_cali) == ESP_OK) {
            s_button_adc_cali_ready = true;
        }
    }
#endif
#endif
    s_button_adc_ready = true;
}
#endif

// Updates one debounced button; returns true once on each release->press edge.
static bool pollButtonPressEdge(DebouncedButton &btn, const unsigned long now)
{
    if (btn.pin < 0) {
        btn.raw_level = 1;
        btn.pressed = false;
        btn.changed_ms = now;
        return false;
    }
#if defined(NRL_HAS_ADC_BUTTONS) && NRL_HAS_ADC_BUTTONS
    const int level = readAdcButtonLevel(btn.pin);
#else
    const int level = gpio_get_level((gpio_num_t)btn.pin);
#endif
    if (level != btn.raw_level) {
        btn.raw_level = level;
        btn.changed_ms = now;
        return false;
    }
    const bool stable_pressed = (level == 0); // active-low, INPUT_PULLUP
    if (stable_pressed != btn.pressed && (now - btn.changed_ms) >= kButtonDebounceMs) {
        btn.pressed = stable_pressed;
        return stable_pressed;
    }
    return false;
}

// Push the current config volumes (and tone/EQ) back into the ES8311 so a
// volume change made via the buttons takes effect immediately.
static void reapplyEs8311Volume()
{
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) {
        return;
    }
    ES8311_ApplyAudioConfig(cfg->mic_volume,
                            cfg->line_out_volume,
                            cfg->hp_drive_enabled,
                            cfg->drc_enabled,
                            cfg->drc_winsize,
                            cfg->drc_maxlevel,
                            cfg->drc_minlevel,
                            cfg->dac_ramprate,
                            cfg->dac_eq_bypass,
                            cfg->daceq_b0,
                            cfg->daceq_b1,
                            cfg->daceq_a1,
                            cfg->adc_dmic_enabled,
                            cfg->adc_linsel,
                            cfg->adc_pga_gain,
                            cfg->adc_ramprate,
                            cfg->adc_dmic_sense,
                            cfg->adc_sync,
                            cfg->adc_inv,
                            cfg->adc_ramclr,
                            cfg->adc_scale,
                            cfg->alc_enabled,
                            cfg->adc_automute_enabled,
                            cfg->alc_winsize,
                            cfg->alc_maxlevel,
                            cfg->alc_minlevel,
                            cfg->adc_automute_winsize,
                            cfg->adc_automute_noise_gate,
                            cfg->adc_automute_volume,
                            cfg->adc_hpfs1,
                            cfg->adc_eq_bypass,
                            cfg->adc_hpf,
                            cfg->adc_hpfs2,
                            cfg->adceq_b0,
                            cfg->adceq_a1,
                            cfg->adceq_a2,
                            cfg->adceq_b1,
                            cfg->adceq_b2);
#endif
}

// Adjust the ES8311 speaker volume by `pct_delta` percentage points. The
// volume is stored as 0..255, but the user (and the LCD readout) think in
// 0..100 %, so each key press moves it exactly one percent.
static void adjustLineOutVolume(const int pct_delta)
{
    // While a Bluetooth headset is connected, the physical volume keys drive the
    // headset's own speaker volume (one HFP step per press) rather than the
    // onboard codec line-out. The LCD top-bar readout follows the headset value.
    if (NRL_BtHfp_IsConnected()) {
        NRL_BtHfp_AdjustVolume(pct_delta);
        return;
    }
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) {
        return;
    }
    int pct = (static_cast<int>(cfg->line_out_volume) * 100 + 127) / 255;
    pct += pct_delta;
    if (pct < 0) {
        pct = 0;
    } else if (pct > 100) {
        pct = 100;
    }
    const int volume = (pct * 255 + 50) / 100;
    if (static_cast<uint8_t>(volume) == cfg->line_out_volume) {
        return; // already at the limit
    }
    EXTERNAL_RADIO_SetLineOutVolume(static_cast<uint8_t>(volume), false);
    s_volume_dirty = true;
    s_volume_change_ms = nrl_millis_now();
    ESP_LOGI(TAG, "line_out_volume=%d (%d%%)", volume, pct);
}

// Step the speaker volume on the initial press, and again at a steady cadence
// while the button is held so the user can sweep up/down by holding.
[[maybe_unused]] static void updateVolumeButton(DebouncedButton &btn, AutoRepeat &rep,
                               const int pct_delta, const unsigned long now,
                               const bool press_edge)
{
    if (press_edge) {
        adjustLineOutVolume(pct_delta);
        rep.active = true;
        rep.next_fire_ms = now + kVolumeRepeatDelayMs;
        return;
    }
    if (!btn.pressed) {
        rep.active = false;
        return;
    }
    if (rep.active && (long)(now - rep.next_fire_ms) >= 0) {
        adjustLineOutVolume(pct_delta);
        rep.next_fire_ms = now + kVolumeRepeatIntervalMs;
    }
}

#if !NRL_BOARD_IS_GEZIPAI_FAMILY
static void pollVolumeButton(DebouncedButton &btn, AutoRepeat &rep,
                             const int pct_delta, const unsigned long now)
{
    updateVolumeButton(btn, rep, pct_delta, now, pollButtonPressEdge(btn, now));
}
#endif

// Gezipai has no touch panel. Pressing VOL+ and VOL- together opens the menu;
// while it is active the individual keys navigate and PTT confirms. Input is
// queued into display.cpp, where LVGL consumes it from the display task.
#if NRL_BOARD_IS_GEZIPAI_FAMILY && NRL_BOARD != NRL_BOARD_BH4TDV_RF
static void pollGezipaiMenuButtons(const unsigned long now)
{
    const bool up_edge = pollButtonPressEdge(s_btn_vol_up, now);
    const bool down_edge = pollButtonPressEdge(s_btn_vol_down, now);
    const bool chord = s_btn_vol_up.pressed && s_btn_vol_down.pressed;
    if (Display_CwIsActive()) {
        s_pending_volume_delta = 0;
        s_btn_vol_up_repeat.active = false;
        s_btn_vol_down_repeat.active = false;
        if (chord && !s_menu_chord_active) {
            s_menu_chord_active = true;
            CW_SERVICE_Delete();
        } else if (!s_btn_vol_up.pressed && !s_btn_vol_down.pressed) {
            s_menu_chord_active = false;
        }
        if (!chord) {
            if (up_edge) Display_MenuNavigate(+1);
            if (down_edge) Display_MenuNavigate(-1);
        }
        return;
    }
    if (chord && !s_menu_chord_active) {
        s_menu_chord_active = true;
        s_pending_volume_delta = 0;
        s_btn_vol_up_repeat.active = false;
        s_btn_vol_down_repeat.active = false;
        Display_MenuOpen();
        ESP_LOGI(TAG, "VOL+ + VOL-: menu opened");
    } else if (!s_btn_vol_up.pressed && !s_btn_vol_down.pressed) {
        s_menu_chord_active = false;
    }

    if (Display_MenuIsActive()) {
        s_pending_volume_delta = 0;
        s_btn_vol_up_repeat.active = false;
        s_btn_vol_down_repeat.active = false;
        if (!chord) {
            if (up_edge) Display_MenuNavigate(+1);
            if (down_edge) Display_MenuNavigate(-1);
        }
        return;
    }

    // Hold a new single-key press briefly so the second key has time to join
    // the menu chord. A normal volume tap still feels immediate (~100 ms),
    // while a genuine chord never leaks a one-step volume change.
    if (up_edge) {
        s_pending_volume_delta = +1;
        s_pending_volume_ms = now;
    }
    if (down_edge) {
        s_pending_volume_delta = -1;
        s_pending_volume_ms = now;
    }
    bool fire_up = false;
    bool fire_down = false;
    if (s_pending_volume_delta != 0 && now - s_pending_volume_ms >= kMenuChordGraceMs) {
        fire_up = s_pending_volume_delta > 0;
        fire_down = s_pending_volume_delta < 0;
        s_pending_volume_delta = 0;
    }
    updateVolumeButton(s_btn_vol_up, s_btn_vol_up_repeat, +1, now, fire_up);
    updateVolumeButton(s_btn_vol_down, s_btn_vol_down_repeat, -1, now, fire_down);
}
#endif

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
static void queueRfKey(const uint8_t key)
{
    if (key == BH4TDV_RF_KEY_UP) Display_HardwareKeyPress(DISPLAY_HW_KEY_UP);
    else if (key == BH4TDV_RF_KEY_DOWN) Display_HardwareKeyPress(DISPLAY_HW_KEY_DOWN);
    else if (key == BH4TDV_RF_KEY_CONFIRM) Display_HardwareKeyPress(DISPLAY_HW_KEY_CONFIRM);
    else if (key == BH4TDV_RF_KEY_F3) Display_HardwareKeyPress(DISPLAY_HW_KEY_SOFT_RIGHT);
}

static void pollBh4tdvRfKeys(const unsigned long now)
{
    uint8_t keys = 0u;
    bool sql = false;
    if (!BH4TDV_RF_IO_Read(&keys, &sql)) return;
    // Edge log: tells a slow module squelch release (noise ends at
    // SQL RELEASED) apart from a stuck uplink gate (noise continues
    // afterwards).
    if (sql != s_rf_sql_active) {
        ESP_LOGD(TAG, "RF SQL %s", sql ? "ACTIVE" : "RELEASED");
    }
    s_rf_sql_active = sql;

    if (keys != s_rf_keys_raw) {
        s_rf_keys_raw = keys;
        s_rf_keys_changed_ms = now;
    } else if (keys != s_rf_keys_stable &&
               now - s_rf_keys_changed_ms >= kButtonDebounceMs) {
        const uint8_t pressed = keys & static_cast<uint8_t>(~s_rf_keys_stable);
        // F2 is a hold-to-talk key (level-driven), not a UI soft key. Its
        // target is menu-configurable: FMO (default) or the ESP-NOW
        // intercom. Both SetPtt implementations self-gate on their own
        // enable/transmit config, so holding F2 with the target off is a
        // no-op. On release clear BOTH targets: the menu may have flipped
        // the target mid-hold.
        if (((keys ^ s_rf_keys_stable) & BH4TDV_RF_KEY_F2) != 0u) {
            const bool held = (keys & BH4TDV_RF_KEY_F2) != 0u;
            if (held) {
                if (ESPNOW_LINK_GetF2PttTarget() == 1u) ESPNOW_LINK_SetPtt(true);
                else FMO_SetPtt(true);
            } else {
                ESPNOW_LINK_SetPtt(false);
                FMO_SetPtt(false);
            }
        }
        s_rf_keys_stable = keys;
        constexpr uint8_t kKeys[] = {
            BH4TDV_RF_KEY_F3, BH4TDV_RF_KEY_DOWN,
            BH4TDV_RF_KEY_UP, BH4TDV_RF_KEY_CONFIRM,
        };
        for (const uint8_t key : kKeys) {
            if ((pressed & key) != 0u) queueRfKey(key);
        }
        if ((pressed & BH4TDV_RF_KEY_UP) != 0u)
            s_rf_up_repeat_ms = now + kVolumeRepeatDelayMs;
        if ((pressed & BH4TDV_RF_KEY_DOWN) != 0u)
            s_rf_down_repeat_ms = now + kVolumeRepeatDelayMs;
    }

    if ((s_rf_keys_stable & BH4TDV_RF_KEY_UP) != 0u &&
        (long)(now - s_rf_up_repeat_ms) >= 0) {
        queueRfKey(BH4TDV_RF_KEY_UP);
        s_rf_up_repeat_ms = now + kVolumeRepeatIntervalMs;
    }
    if ((s_rf_keys_stable & BH4TDV_RF_KEY_DOWN) != 0u &&
        (long)(now - s_rf_down_repeat_ms) >= 0) {
        queueRfKey(BH4TDV_RF_KEY_DOWN);
        s_rf_down_repeat_ms = now + kVolumeRepeatIntervalMs;
    }
}
#endif

#endif  // !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS

// Effective PTT auto-off timeout in milliseconds, from the persisted config.
static unsigned long pttTimeoutMs(void)
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg != nullptr && cfg->ptt_timeout_s > 0u) {
        return static_cast<unsigned long>(cfg->ptt_timeout_s) * 1000UL;
    }
    return kDefaultPttTimeoutMs;
}

// Runs the PTT button state machine and updates s_tx_active. A short press
// toggles the transmit latch; a long press is momentary transmit while held;
// either way transmit is forced off once it has been on for the PTT timeout.
static void updatePtt(const unsigned long now)
{
#if !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS
    const bool was_pressed = s_btn_ptt.pressed;
    pollButtonPressEdge(s_btn_ptt, now);  // refreshes s_btn_ptt.pressed
    const bool is_pressed = s_btn_ptt.pressed;

#if NRL_BOARD_IS_GEZIPAI_FAMILY
    if (FMO_QSO_IncomingRing()) {
        // FMO 来电振铃中：PTT 短按=接听（CALLANS,ACCEPT），长按=拒绝（REJECT），
        // 优先级高于 CW/菜单/发射。振铃期间 PTT 不得触达电台门控。
        if (is_pressed && !was_pressed) {
            s_ptt_press_ms = now;
        } else if (!is_pressed && was_pressed) {
            (void)FMO_QSO_Answer(now - s_ptt_press_ms < kPttLongPressMs);
        }
        s_tx_latched = false;
        s_tx_suppressed = false;
        s_tx_active = false;
        return;
    }
#endif

#if NRL_BOARD_IS_GEZIPAI_FAMILY && NRL_BOARD != NRL_BOARD_BH4TDV_RF
    if (Display_CwIsActive()) {
        if (is_pressed && !was_pressed) {
            s_ptt_press_ms = now;
        } else if (!is_pressed && was_pressed) {
            if (now - s_ptt_press_ms >= kPttLongPressMs) {
                Display_CwExit();
            } else {
                (void)CW_SERVICE_Send();
            }
        }
        s_tx_latched = false;
        s_tx_suppressed = false;
        s_tx_active = false;
        return;
    }
    if (Display_MenuIsActive()) {
        if (is_pressed && !was_pressed) {
            s_ptt_press_ms = now;
            Display_MenuConfirm();
            s_menu_ptt_suppressed_until_release = true;
        } else if (!is_pressed) {
            s_menu_ptt_suppressed_until_release = false;
        }
        // Entering the menu always drops a latched/held transmission. Menu PTT
        // presses are confirmations and must never reach the radio gate.
        s_tx_latched = false;
        s_tx_suppressed = false;
        s_tx_active = false;
        return;
    }
    if (s_menu_ptt_suppressed_until_release) {
        if (!is_pressed) s_menu_ptt_suppressed_until_release = false;
        s_tx_latched = false;
        s_tx_active = false;
        return;
    }
#endif

    if (is_pressed && !was_pressed) {
        // press down
        s_ptt_press_ms = now;
        s_tx_suppressed = false;
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
        STATUS_IO_Vibrate(30);
#endif
    } else if (!is_pressed && was_pressed) {
        // release
        const unsigned long held = now - s_ptt_press_ms;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
        (void)held;
        // BH4TDV-RF has a dedicated F1 PTT key: it is strictly momentary.
        s_tx_latched = false;
#else
        if (!s_tx_suppressed && held < kPttLongPressMs) {
            s_tx_latched = !s_tx_latched;  // short press toggles the latch
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
            // Haptic confirm: longer buzz when transmit latches on, short on off.
            STATUS_IO_Vibrate(s_tx_latched ? 60 : 20);
#endif
        } else {
            s_tx_latched = false;  // a long press always ends transmit
        }
#endif
        s_tx_suppressed = false;
    }
#else
    const bool is_pressed = false;
#endif

    // Effective transmit: the held PTT button or the on-screen soft-PTT hold
    // (unless the timeout suppressed it) or the latch left on by a short press.
    bool tx = ((is_pressed || s_soft_ptt_held) && !s_tx_suppressed) || s_tx_latched;

    if (tx && !s_tx_active) {
        s_tx_since_ms = now;  // transmit just switched on -> start the timer
    }
    if (tx && (now - s_tx_since_ms) >= pttTimeoutMs()) {
        // Timeout: force transmit off. s_tx_suppressed keeps a still-held
        // button from immediately re-keying until it is released.
        s_tx_latched = false;
        s_tx_suppressed = true;
        tx = false;
        ESP_LOGI(TAG, "PTT timeout, transmit forced off");
    }

    if (tx != s_tx_active) {
        ESP_LOGI(TAG, "transmit %s", tx ? "ON" : "OFF");
    }
    s_tx_active = tx;
}

} // namespace

extern "C" bool STATUS_IO_IsSqlActive(void)
{
    // 格子派 has no radio squelch: the PTT button state machine (short-press
    // latch / long-press momentary / timeout) decides when the microphone is
    // captured and streamed, mirroring the SQL-active gate.
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    return s_rf_sql_active || s_tx_active;
#else
    return s_tx_active;
#endif
}

extern "C" bool STATUS_IO_IsPttActive(void)
{
    return s_net_audio_active;
}

extern "C" void STATUS_IO_RefreshPttOutput(void)
{
    writeRadioPtt(s_net_audio_active);
}

extern "C" void STATUS_IO_Init(void)
{
    if (s_poll_mutex == nullptr) {
        s_poll_mutex = xSemaphoreCreateMutex();
    }

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    (void)BH4TDV_RF_IO_Init();
#endif

#if defined(NRL_HAS_ADC_BUTTONS) && NRL_HAS_ADC_BUTTONS
    initAdcButtons();
#elif !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS
    initInputPullupPin(NRL_PIN_BTN_VOL_UP);
    initInputPullupPin(NRL_PIN_BTN_VOL_DOWN);
    initInputPullupPin(NRL_PIN_BTN_PTT);
#endif
#if defined(NRL_PIN_EARPHONE_DET) && NRL_PIN_EARPHONE_DET >= 0
    initInputPullupPin(NRL_PIN_EARPHONE_DET);
#endif

    initOutputPin(NRL_PIN_LED_PTT);
    initOutputPin(NRL_PIN_LED_AUDIO);
    initOutputPin(pinLedNet());
    writeLed(NRL_PIN_LED_PTT,   false);
    writeLed(NRL_PIN_LED_AUDIO, false);
    writeLed(pinLedNet(),   false);

#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
    initOutputPin(NRL_PIN_VIBRATION_MOTOR);
    gpio_set_level((gpio_num_t)NRL_PIN_VIBRATION_MOTOR, 0);
#endif

#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    initOutputPin(NRL_PIN_PTT_OUT);
#endif
#if defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0
    initOutputPin(NRL_PIN_PTT2_OUT);
#endif
    writeRadioPtt(false);

#if NRL_BOARD == NRL_BOARD_S31_KORVO
    // The S31 has a single addressable WS2812 on GPIO37 instead of the three
    // discrete LEDs above. Drive it via the vendored BSP and clear it.
    if (bsp_led_init() == ESP_OK) {
        s_ws2812_ready = true;
        bsp_led_clear();
    } else {
        ESP_LOGW(TAG, "WS2812 status LED init failed");
    }
#elif NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_BH4TDV_RF || NRL_BOARD == NRL_BOARD_BI4UMD
    // Field-assignment init instead of a designated initializer: the managed
    // led_strip versions differ per board (newer ones add a `timings` member
    // to led_strip_config_t), and -Werror=missing-field-initializers rejects
    // partial designated initializers on those.
    led_strip_config_t strip_config = {};
    strip_config.strip_gpio_num = NRL_PIN_WS2812_STATUS;
    strip_config.max_leds = 1;
    strip_config.led_model = LED_MODEL_WS2812;
    strip_config.color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB;
    strip_config.flags.invert_out = NRL_WS2812_INVERT_OUT;
    const led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 0,
        .flags = {
            .with_dma = false,
        },
    };
    if (led_strip_new_rmt_device(&strip_config, &rmt_config, &s_ws2812) == ESP_OK) {
        (void)led_strip_clear(s_ws2812);
    } else {
        s_ws2812 = nullptr;
        ESP_LOGW(TAG, "WS2812 status LED init failed");
    }
#endif

    // Boot self-check: light every status LED for kLedSelftestMs. Pins defined
    // as -1 (bi4umd / bh4tdv_rf / gezipai_4g audio) no-op inside writeLed().
    s_led_selftest_start_ms = nrl_millis_now();
    writeLed(NRL_PIN_LED_PTT,   true);
    writeLed(NRL_PIN_LED_AUDIO, true);
    writeLed(pinLedNet(),   true);
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // The RF board's status LEDs hang off the PCA9555 instead of GPIOs.
    (void)BH4TDV_RF_IO_SetStatusLeds(true, true, true);
#endif
#if NRL_BOARD == NRL_BOARD_S31_KORVO
    if (s_ws2812_ready) {
        (void)bsp_led_set_rgb(BSP_LED_STATUS, 60, 60, 60);
    }
#elif NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_BH4TDV_RF || NRL_BOARD == NRL_BOARD_BI4UMD
    if (s_ws2812 != nullptr) {
        (void)led_strip_set_pixel(s_ws2812, 0, 60, 60, 60);
        (void)led_strip_refresh(s_ws2812);
    }
#endif
}

extern "C" void STATUS_IO_SetPttActive(const bool active)
{
    // On Gezipai, "PTT active" means inbound network voice is being played out.
    s_nrl_audio_active = active;
    s_net_audio_active = s_nrl_audio_active || s_fmo_audio_active ||
                         s_aprs_audio_active || s_dmr_audio_active;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    (void)BH4TDV_RF_IO_SetRadioPtt(s_net_audio_active);
#endif
#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    writeRadioPtt(s_net_audio_active);
#endif
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_LED_AUDIO, s_net_audio_active);
    }
}

extern "C" void STATUS_IO_SetFmoPttActive(const bool active)
{
    s_fmo_audio_active = active;
    s_net_audio_active = s_nrl_audio_active || s_fmo_audio_active ||
                         s_aprs_audio_active || s_dmr_audio_active;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    (void)BH4TDV_RF_IO_SetRadioPtt(s_net_audio_active);
#endif
#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    writeRadioPtt(s_net_audio_active);
#endif
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_LED_AUDIO, s_net_audio_active);
    }
}

extern "C" void STATUS_IO_SetAprsPttActive(const bool active)
{
    s_aprs_audio_active = active;
    s_net_audio_active = s_nrl_audio_active || s_fmo_audio_active ||
                         s_aprs_audio_active || s_dmr_audio_active;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    (void)BH4TDV_RF_IO_SetRadioPtt(s_net_audio_active);
#endif
#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    writeRadioPtt(s_net_audio_active);
#endif
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_LED_AUDIO, s_net_audio_active);
    }
}

extern "C" void STATUS_IO_SetDmrPttActive(const bool active)
{
    s_dmr_audio_active = active;
    s_net_audio_active = s_nrl_audio_active || s_fmo_audio_active ||
                         s_aprs_audio_active || s_dmr_audio_active;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    (void)BH4TDV_RF_IO_SetRadioPtt(s_net_audio_active);
#endif
#if defined(NRL_PIN_PTT_OUT) && NRL_PIN_PTT_OUT >= 0
    writeRadioPtt(s_net_audio_active);
#endif
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_LED_AUDIO, s_net_audio_active);
    }
}

extern "C" void STATUS_IO_NotifyHeartbeatReceived(void)
{
    s_last_heartbeat_rx_ms = nrl_millis_now();
}

extern "C" bool STATUS_IO_NrlServerLinked(void)
{
    return s_last_heartbeat_rx_ms != 0UL &&
           (nrl_millis_now() - s_last_heartbeat_rx_ms) <= kHeartbeatMissedBlinkMs;
}

// Hold-to-talk from the LCD "network" panel: press = transmit, release = stop.
// The PTT timeout still applies; releasing clears any timeout suppression so the
// next hold can key up again.
extern "C" void STATUS_IO_SetSoftPtt(const bool held)
{
    s_soft_ptt_held = held;
    if (!held) {
        s_tx_suppressed = false;
    }
}

extern "C" void STATUS_IO_Poll(void)
{
    // STATUS_IO_Poll() is called from both the main loop and the bridge task;
    // run the body single-threaded so the button / PTT state machine, and the
    // debounced inputs it reads, cannot be processed concurrently.
    if (s_poll_mutex != nullptr && xSemaphoreTake(s_poll_mutex, 0) != pdTRUE) {
        return;
    }

    const unsigned long now = nrl_millis_now();
    if (s_last_status_poll_ms != 0UL &&
        (now - s_last_status_poll_ms) < kStatusPollMinIntervalMs) {
        if (s_poll_mutex != nullptr) {
            xSemaphoreGive(s_poll_mutex);
        }
        return;
    }
    s_last_status_poll_ms = now;

#if !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS
#if defined(NRL_HAS_ADC_BUTTONS) && NRL_HAS_ADC_BUTTONS
    // All three keys share one resistor ladder. Sample/calibrate it once and
    // classify that one voltage for VOL+, VOL- and SET/PTT. The old path took
    // four ADC samples separately for each key (12 conversions per poll).
    s_button_adc_value = sampleAdcButtonValue();
#endif
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    pollBh4tdvRfKeys(now);
#elif NRL_BOARD_IS_GEZIPAI_FAMILY
    pollGezipaiMenuButtons(now);
#else
    pollVolumeButton(s_btn_vol_up,   s_btn_vol_up_repeat,   +1, now);
    pollVolumeButton(s_btn_vol_down, s_btn_vol_down_repeat, -1, now);
#endif
#endif
    updatePtt(now);
#if defined(NRL_PIN_EARPHONE_DET) && NRL_PIN_EARPHONE_DET >= 0 && \
    defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
    {
        static int8_t s_earphone_inserted = -1;
        static int8_t s_earphone_candidate = -1;
        static unsigned long s_earphone_changed_ms = 0UL;
        const int8_t raw_inserted =
            (gpio_get_level((gpio_num_t)NRL_PIN_EARPHONE_DET) == NRL_PIN_EARPHONE_DET_ACTIVE_LEVEL)
                ? 1 : 0;
        if (raw_inserted != s_earphone_candidate) {
            s_earphone_candidate = raw_inserted;
            s_earphone_changed_ms = now;
        } else if (raw_inserted != s_earphone_inserted &&
                   (now - s_earphone_changed_ms) >= 100UL) {
            s_earphone_inserted = raw_inserted;
            (void)ES8311_SetPaEnabled(raw_inserted == 0);
            ESP_LOGI(TAG, "earphone %s -> speaker PA %s",
                     raw_inserted ? "inserted" : "removed",
                     raw_inserted ? "muted" : "enabled");
        }
    }
#endif

    // During the boot self-check window the LEDs stay fully lit; normal
    // status indications resume afterwards. heartbeat_ok is also used by the
    // WS2812 path below, so keep it computed outside the guard.
    const bool heartbeat_ok = COMM_MODE_IsLinked();
    if (!ledSelftestActive(now)) {
    // Yellow LED follows the transmit state (mic uplink in progress).
    writeLed(NRL_PIN_LED_PTT, s_tx_active);
    // Green LED is refreshed from the latched network-audio state.
    writeLed(NRL_PIN_LED_AUDIO, s_net_audio_active);
    // White LED: solid while the server heartbeat is alive, slow blink while
    // it is missing (no link yet / lost).
    writeLed(pinLedNet(), heartbeat_ok ? true : blinkPhase(now, kSlowBlinkMs));

#if NRL_BOARD == NRL_BOARD_S31_KORVO
    // Fold the three discrete-LED meanings into the single RGB pixel:
    //   R = transmitting (mic uplink), G = inbound network audio playing,
    //   B = server link (solid when the heartbeat is alive, slow blink while it
    //   is missing). Kept dim so it is a soft indicator, not a flashlight.
    if (s_ws2812_ready) {
        const uint8_t r = s_tx_active ? 60 : 0;
        const uint8_t g = s_net_audio_active ? 60 : 0;
        const uint8_t b = heartbeat_ok ? 30 : (blinkPhase(now, kSlowBlinkMs) ? 30 : 0);
        const uint32_t rgb = (static_cast<uint32_t>(r) << 16u) |
                             (static_cast<uint32_t>(g) << 8u) | b;
        if (rgb != s_ws2812_rgb && bsp_led_set_rgb(BSP_LED_STATUS, r, g, b) == ESP_OK) {
            s_ws2812_rgb = rgb;
        }
    }
#elif NRL_BOARD == NRL_BOARD_S31_FUNCTION_COREBOARD || NRL_BOARD == NRL_BOARD_BI4UMD
    if (s_ws2812 != nullptr) {
        const uint8_t r = s_tx_active ? 60 : 0;
        const uint8_t g = s_net_audio_active ? 60 : 0;
        const uint8_t b = heartbeat_ok ? 30 : (blinkPhase(now, kSlowBlinkMs) ? 30 : 0);
        const uint32_t rgb = (static_cast<uint32_t>(r) << 16u) |
                             (static_cast<uint32_t>(g) << 8u) | b;
        if (rgb != s_ws2812_rgb &&
            led_strip_set_pixel(s_ws2812, 0, r, g, b) == ESP_OK &&
            led_strip_refresh(s_ws2812) == ESP_OK) {
            s_ws2812_rgb = rgb;
        }
    }
#endif
    } // !ledSelftestActive

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    if (!ledSelftestActive(now)) {
        // PCA9555 status LEDs: NET follows the server heartbeat (slow blink
        // while missing), SQL follows the radio squelch, PTT follows either
        // the local mic uplink (PTT button) or the radio retransmit latch
        // (inbound network audio keyed out through the SR-110U).
        const bool net_on = heartbeat_ok ? true : blinkPhase(now, kSlowBlinkMs);
        const bool sql_on = s_rf_sql_active;
        const bool ptt_on = s_tx_active || BH4TDV_RF_IO_IsTransmitting();
        (void)BH4TDV_RF_IO_SetStatusLeds(net_on, sql_on, ptt_on);
        // The mainboard's single WS2812 shows the audio direction:
        //   red   = inbound network audio retransmitted through the radio,
        //   green = local PTT uplink to the network (or RF squelch open),
        //   blue  = server link (slow blink while the heartbeat is missing).
        if (s_ws2812 != nullptr) {
            const bool radio_tx = BH4TDV_RF_IO_IsTransmitting();
            const bool uplink = s_tx_active || sql_on;
            const uint8_t r = radio_tx ? 60 : 0;
            const uint8_t g = (!radio_tx && uplink) ? 60 : 0;
            const uint8_t b = (!radio_tx && !uplink && net_on) ? 60 : 0;
            const uint32_t rgb = (static_cast<uint32_t>(r) << 16u) |
                                 (static_cast<uint32_t>(g) << 8u) | b;
            if (rgb != s_ws2812_rgb &&
                led_strip_set_pixel(s_ws2812, 0, r, g, b) == ESP_OK &&
                led_strip_refresh(s_ws2812) == ESP_OK) {
                s_ws2812_rgb = rgb;
            }
        }
    }
#endif

#if NRL_BOARD == NRL_BOARD_ESP_MOSAICO
    // FMO incoming call ring: pulse the vibration motor (150 ms every second)
    // so an incoming call is felt even with the volume down.
    static unsigned long s_last_ring_buzz_ms = 0UL;
    if (FMO_QSO_IncomingRing()) {
        if (now - s_last_ring_buzz_ms >= 1000UL) {
            s_last_ring_buzz_ms = now;
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
            // Ring bypasses the haptic-feedback switch (raw motor pulse).
            gpio_set_level((gpio_num_t)NRL_PIN_VIBRATION_MOTOR, 1);
            s_motor_off_ms = now + 150UL;
#endif
        }
    } else {
        s_last_ring_buzz_ms = 0UL;
    }
#endif

    // Persist the volume only after the user stops adjusting, so a burst of
    // button taps does not hammer the EEPROM.
#if !defined(NRL_HAS_USER_BUTTONS) || NRL_HAS_USER_BUTTONS
    if (s_volume_dirty && (now - s_volume_change_ms) >= kVolumeSaveDelayMs) {
        s_volume_dirty = false;
        EXTERNAL_RADIO_SaveConfig();
        ESP_LOGI(TAG, "line_out_volume saved");
    }
#endif

#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
    if (s_motor_off_ms != 0UL && (long)(now - s_motor_off_ms) >= 0) {
        s_motor_off_ms = 0UL;
        gpio_set_level((gpio_num_t)NRL_PIN_VIBRATION_MOTOR, 0);
    }
#endif

    if (s_poll_mutex != nullptr) {
        xSemaphoreGive(s_poll_mutex);
    }
}

#else // NRL_BOARD_BH4TDV

// ============================================================
// BH4TDV 3188 NRL: radio-facing status I/O (PTT out, squelch in, LEDs).
// ============================================================

namespace {

bool s_ptt_active = false;
bool s_nrl_ptt_active = false;
bool s_fmo_ptt_active = false;
bool s_aprs_ptt_active = false;
bool s_dmr_ptt_active = false;
bool s_soft_ptt_active = false;
// Loopback self-test is an independent PTT source: while the LOOP
// button is held the radio is keyed so the looped mic audio is transmitted.
bool s_loop_ptt_active = false;
unsigned long s_last_heartbeat_rx_ms = 0UL;
int s_last_sql1_level = -1;
int s_last_sql2_level = -1;

// Squelch polarity is runtime-configurable (AT+SQL1_POL / AT+SQL2_POL, web
// portal); the NRL_SQLx_ACTIVE_LEVEL macros are only the boot defaults. The
// pull direction always opposes the active level so a floating input never
// looks triggered.
static int sql1ActiveLevel()
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    return ((cfg != nullptr ? cfg->sql1_active_level : NRL_SQL1_ACTIVE_LEVEL) != 0u) ? 1 : 0;
}

static int sql2ActiveLevel()
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    return ((cfg != nullptr ? cfg->sql2_active_level : NRL_SQL2_ACTIVE_LEVEL) != 0u) ? 1 : 0;
}

static bool sql1Active()
{
    return gpio_get_level((gpio_num_t)NRL_PIN_SQL1) == sql1ActiveLevel();
}

static bool sql2Active()
{
    return NRL_PIN_SQL2 >= 0 &&
           gpio_get_level((gpio_num_t)NRL_PIN_SQL2) == sql2ActiveLevel();
}

static void applySqlPullModes()
{
    gpio_set_pull_mode((gpio_num_t)NRL_PIN_SQL1,
                       sql1ActiveLevel() ? GPIO_PULLDOWN_ONLY : GPIO_PULLUP_ONLY);
    if (NRL_PIN_SQL2 >= 0) {
        gpio_set_pull_mode((gpio_num_t)NRL_PIN_SQL2,
                           sql2ActiveLevel() ? GPIO_PULLDOWN_ONLY : GPIO_PULLUP_ONLY);
    }
}

#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
// Loop test button debounce: the level must hold for kLoopTestDebounceMs
// before the local mic->DAC loopback toggles.
constexpr unsigned long kLoopTestDebounceMs = 40UL;
bool s_loop_test_raw = false;
bool s_loop_test_active = false;
unsigned long s_loop_test_change_ms = 0UL;

static void pollLoopTestButton(const unsigned long now)
{
    const bool pressed = gpio_get_level((gpio_num_t)NRL_PIN_LOOP_TEST_BUTTON) == 0;
    if (pressed != s_loop_test_raw) {
        ESP_LOGI(TAG, "loop button raw=%u", pressed ? 1u : 0u);
        s_loop_test_raw = pressed;
        s_loop_test_change_ms = now;
        return;
    }
    if (pressed == s_loop_test_active ||
        (now - s_loop_test_change_ms) < kLoopTestDebounceMs) {
        return;
    }
    s_loop_test_active = pressed;
    ESP_LOGI(TAG, "loop test %s", pressed ? "on" : "off");
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
    if (pressed && (!ES8311_IsReady() || !AUDIO_IsPassthroughRunning())) {
        ESP_LOGW(TAG, "loop test: audio not ready, initializing ES8311");
        if (!ES8311_SetReceiveMode()) {
            ESP_LOGE(TAG, "loop test: ES8311 init failed");
        }
    }
#endif
    AUDIO_SetLocalLoopback(pressed);

    // Key the radio while the loop test runs: the looped mic audio leaves the
    // DAC into the radio's mic input, so holding PTT turns it into an
    // end-to-end self-test. The PTT LED follows the same combined state.
    s_loop_ptt_active = pressed;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u (loop=%u)", combined ? 1u : 0u, pressed ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}
#endif

} // namespace

extern "C" bool STATUS_IO_IsSqlActive(void)
{
    // VOX is a soft squelch on these radio-interface boards: voice detected on
    // the radio's audio feed opens the network uplink gate and lights the SQL
    // LED exactly like a hardware SQL line, so no physical SQL wire is needed.
    return sql1Active() || sql2Active() || VOX_IsActive();
}

extern "C" bool STATUS_IO_IsPttActive(void)
{
    return s_ptt_active;
}

extern "C" void STATUS_IO_RefreshPttOutput(void)
{
    writeRadioPtt(s_ptt_active);
}

extern "C" void STATUS_IO_Init(void)
{
    gpio_reset_pin((gpio_num_t)NRL_PIN_PTT_OUT);
    gpio_set_direction((gpio_num_t)NRL_PIN_PTT_OUT, GPIO_MODE_OUTPUT);
#if defined(NRL_PIN_PTT2_OUT) && NRL_PIN_PTT2_OUT >= 0
    gpio_reset_pin((gpio_num_t)NRL_PIN_PTT2_OUT);
    gpio_set_direction((gpio_num_t)NRL_PIN_PTT2_OUT, GPIO_MODE_OUTPUT);
#endif
    gpio_reset_pin((gpio_num_t)NRL_PIN_STATUS_PTT_LED);
    gpio_set_direction((gpio_num_t)NRL_PIN_STATUS_PTT_LED, GPIO_MODE_OUTPUT);
    gpio_reset_pin((gpio_num_t)NRL_PIN_STATUS_IO1);
    gpio_set_direction((gpio_num_t)NRL_PIN_STATUS_IO1, GPIO_MODE_OUTPUT);
    gpio_reset_pin((gpio_num_t)NRL_PIN_STATUS_IO2);
    gpio_set_direction((gpio_num_t)NRL_PIN_STATUS_IO2, GPIO_MODE_OUTPUT);

    gpio_reset_pin((gpio_num_t)NRL_PIN_SQL1);
    gpio_set_direction((gpio_num_t)NRL_PIN_SQL1, GPIO_MODE_INPUT);
    if (NRL_PIN_SQL2 >= 0) {
        gpio_reset_pin((gpio_num_t)NRL_PIN_SQL2);
        gpio_set_direction((gpio_num_t)NRL_PIN_SQL2, GPIO_MODE_INPUT);
    }
    applySqlPullModes();

#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
    initInputPullupPin(NRL_PIN_LOOP_TEST_BUTTON);
#endif

    writeRadioPtt(false);
    writeLed(NRL_PIN_STATUS_PTT_LED, false);
    writeLed(NRL_PIN_STATUS_IO1, false);
    writeLed(NRL_PIN_STATUS_IO2, false);

    // Boot self-check: light every status LED for kLedSelftestMs, then resume
    // normal status indication (PTT out itself is never held by the check).
    s_led_selftest_start_ms = nrl_millis_now();
    writeLed(NRL_PIN_STATUS_PTT_LED, true);
    writeLed(NRL_PIN_STATUS_IO1, true);
    writeLed(NRL_PIN_STATUS_IO2, true);
}

extern "C" void STATUS_IO_SetPttActive(const bool active)
{
    s_nrl_ptt_active = active;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u", combined ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}

extern "C" void STATUS_IO_SetFmoPttActive(const bool active)
{
    s_fmo_ptt_active = active;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u (FMO=%u)", combined ? 1u : 0u,
                 active ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}

extern "C" void STATUS_IO_SetAprsPttActive(const bool active)
{
    s_aprs_ptt_active = active;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u (APRS=%u)", combined ? 1u : 0u,
                 active ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}

extern "C" void STATUS_IO_SetDmrPttActive(const bool active)
{
    s_dmr_ptt_active = active;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u (DMR=%u)", combined ? 1u : 0u,
                 active ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}

extern "C" void STATUS_IO_SetSoftPtt(const bool held)
{
    s_soft_ptt_active = held;
    const bool combined = s_nrl_ptt_active || s_fmo_ptt_active || s_aprs_ptt_active ||
                          s_dmr_ptt_active || s_soft_ptt_active || s_loop_ptt_active;
    if (s_ptt_active != combined) {
        ESP_LOGI(TAG, "ptt_out=%u (soft=%u)", combined ? 1u : 0u,
                 held ? 1u : 0u);
    }
    s_ptt_active = combined;
    writeRadioPtt(combined);
    if (!ledSelftestActive(nrl_millis_now())) {
        writeLed(NRL_PIN_STATUS_PTT_LED, combined);
    }
}

extern "C" void STATUS_IO_NotifyHeartbeatReceived(void)
{
    s_last_heartbeat_rx_ms = nrl_millis_now();
}

extern "C" bool STATUS_IO_NrlServerLinked(void)
{
    return s_last_heartbeat_rx_ms != 0UL &&
           (nrl_millis_now() - s_last_heartbeat_rx_ms) <= kHeartbeatMissedBlinkMs;
}

extern "C" void STATUS_IO_Poll(void)
{
    static StaticSemaphore_t s_bh4_poll_mutex_buf;
    static SemaphoreHandle_t s_bh4_poll_mutex = nullptr;
    if (s_bh4_poll_mutex == nullptr) {
        s_bh4_poll_mutex = xSemaphoreCreateMutexStatic(&s_bh4_poll_mutex_buf);
    }
    if (s_bh4_poll_mutex != nullptr && xSemaphoreTake(s_bh4_poll_mutex, 0) != pdTRUE) {
        return;
    }
    const unsigned long now = nrl_millis_now();
#if defined(NRL_PIN_LOOP_TEST_BUTTON) && NRL_PIN_LOOP_TEST_BUTTON >= 0
    pollLoopTestButton(now);
#endif
    // Polarity is runtime-configurable; keep the opposing pull in sync.
    static int s_sql_pull_signature = -1;
    const int sql1_active_level = sql1ActiveLevel();
    const int sql2_active_level = sql2ActiveLevel();
    const int sql_pull_signature = (sql1_active_level << 1) | sql2_active_level;
    if (sql_pull_signature != s_sql_pull_signature) {
        s_sql_pull_signature = sql_pull_signature;
        applySqlPullModes();
        ESP_LOGI(TAG, "sql polarity: sql1=%s sql2=%s",
                 sql1_active_level ? "HI" : "LOW",
                 sql2_active_level ? "HI" : "LOW");
    }
    const int sql1_level = gpio_get_level((gpio_num_t)NRL_PIN_SQL1);
    // Boards without a physical SQL2 keep it parked at the inactive level.
    const int sql2_level = (NRL_PIN_SQL2 >= 0)
        ? gpio_get_level((gpio_num_t)NRL_PIN_SQL2)
        : (sql2_active_level ^ 1);
    if (sql1_level != s_last_sql1_level || sql2_level != s_last_sql2_level) {
        ESP_LOGI(TAG, "sql1=%u sql2=%u active=%u",
                 static_cast<unsigned>(sql1_level == sql1_active_level ? 1u : 0u),
                 static_cast<unsigned>(sql2_level == sql2_active_level ? 1u : 0u),
                 static_cast<unsigned>((sql1_level == sql1_active_level ||
                                        sql2_level == sql2_active_level) ? 1u : 0u));
        s_last_sql1_level = sql1_level;
        s_last_sql2_level = sql2_level;
    }

    const bool heartbeat_ok = COMM_MODE_IsLinked();

    // Keep these two outputs refreshed even if callers only update the latch state.
    // The radio PTT output must never be held by the boot LED self-check; only
    // the indicator LEDs are.
    writeRadioPtt(s_ptt_active);
    if (!ledSelftestActive(now)) {
        // IO1 is the blue status LED, used for server-alive indication.
        writeLed(NRL_PIN_STATUS_IO1, heartbeat_ok ? true : blinkPhase(now, kSlowBlinkMs));
        // IO2 is the green status LED: lit whenever the network uplink gate is
        // open (hardware SQL or VOX soft squelch), i.e. the mic is on the air.
        writeLed(NRL_PIN_STATUS_IO2, STATUS_IO_IsSqlActive());
        writeLed(NRL_PIN_STATUS_PTT_LED, s_ptt_active);
    }
    if (s_bh4_poll_mutex != nullptr) {
        xSemaphoreGive(s_bh4_poll_mutex);
    }
}

#endif // NRL_BOARD

extern "C" void STATUS_IO_SetHapticEnabled(const bool enabled)
{
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
    s_haptic_enabled = enabled;
#else
    (void)enabled;
#endif
}

extern "C" bool STATUS_IO_HapticEnabled(void)
{
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
    return s_haptic_enabled;
#else
    return false;
#endif
}

extern "C" void STATUS_IO_Vibrate(const uint32_t ms)
{
#if defined(NRL_PIN_VIBRATION_MOTOR) && NRL_PIN_VIBRATION_MOTOR >= 0
    if (ms == 0u || !s_haptic_enabled) {
        return;
    }
    gpio_set_level((gpio_num_t)NRL_PIN_VIBRATION_MOTOR, 1);
    s_motor_off_ms = nrl_millis_now() + ms;
#else
    (void)ms;
#endif
}
