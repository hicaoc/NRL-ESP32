// On-device LCD UI for the 格子派 board.
//
// Hardware: ST7789 240x240 SPI panel, identical wiring to the 小智 (xiaozhi)
// 格子派 board (see src/app/driver/board_pins.h). The panel is an IDF esp_lcd
// ST7789 device; rendering uses LVGL. LVGL is vendored as a local component
// (components/lvgl) and driven directly here -- no esp_lvgl_port -- so the
// build never has to download anything from the component registry.
//
// Layout (clean, dark "tech" theme):
//   +------------------------------------------+
//   | -72dB            75%             4.05V   |  <- status bar
//   |------------------------------------------|
//   |                RECEIVING                 |  <- caption (TX/RX state)
//   |               B G 7 X Y Z                 |  <- callsign (large)
//   |                 SSID 5                    |  <- callsign SSID (smaller)
//   |                10:24:37                   |  <- current time
//   |                                           |
//   |               192.168.1.50               |  <- address bar
//   +------------------------------------------+
//
// The callsign area shows the remote caller while a voice stream is being
// received, and this device's own callsign/SSID otherwise. The caption tracks
// the live state: STANDBY / RECEIVING / TRANSMITTING / FULL DUPLEX. Heartbeat
// packets never count as "receiving".
//
// The address bar normally shows the station IP; while transmitting OR
// receiving voice it shows the NRL server host instead (red for TX, cyan for
// RX). When WiFi cannot join a router and the device falls back to its config
// AP, the bar shows the AP hotspot address (192.168.4.1) in amber.

#include "display.h"

#include "board_pins.h"
#include "i2c1.h"
#if NRL_BOARD_IS_BI4UMD_FAMILY
#include "display_bi4umd.h"
#include "touch_bi4umd.h"
#endif

//============================ ADC battery sense ==============================
// Battery voltage sense is shared by display and headless boards: anything
// with NRL_HAS_BATTERY_ADC (gezipai family, BH4TDV 2900W). It lives outside
// the display gate below so no-screen boards can report battery over APRS/AT
// as well. The log tag stays "LCD" to match the historical output.
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_log.h>
#include <esp_timer.h>

#include "external_radio.h"

namespace {

const char *kBatteryTag = "LCD";

} // namespace

adc_oneshot_unit_handle_t s_adc = nullptr;
adc_cali_handle_t s_adc_cali = nullptr;
bool s_adc_ready = false;

void initBatteryAdc()
{
#if defined(NRL_HAS_BATTERY_ADC) && NRL_HAS_BATTERY_ADC
    adc_oneshot_unit_init_cfg_t unit_cfg = {};
    unit_cfg.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&unit_cfg, &s_adc) != ESP_OK) {
        ESP_LOGI(kBatteryTag,"[LCD] battery ADC unit init failed");
        return;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {};
    chan_cfg.atten = ADC_ATTEN_DB_12;
    chan_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_oneshot_config_channel(s_adc, NRL_BATTERY_ADC_CHANNEL, &chan_cfg) != ESP_OK) {
        ESP_LOGI(kBatteryTag,"[LCD] battery ADC channel config failed");
        return;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = ADC_UNIT_1;
    cali_cfg.chan = NRL_BATTERY_ADC_CHANNEL;
    cali_cfg.atten = ADC_ATTEN_DB_12;
    cali_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_adc_cali) == ESP_OK) {
        s_adc_ready = true;
    }
#endif
#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    if (!s_adc_ready) {
        adc_cali_line_fitting_config_t cali_cfg = {};
        cali_cfg.unit_id = ADC_UNIT_1;
        cali_cfg.atten = ADC_ATTEN_DB_12;
        cali_cfg.bitwidth = ADC_BITWIDTH_DEFAULT;
        if (adc_cali_create_scheme_line_fitting(&cali_cfg, &s_adc_cali) == ESP_OK) {
            s_adc_ready = true;
        }
    }
#endif
    if (!s_adc_ready) {
        ESP_LOGI(kBatteryTag,"[LCD] battery ADC not calibrated (eFuse missing) -- voltage hidden");
    }
#else
    ESP_LOGI(kBatteryTag,"[LCD] battery ADC not present on this board");
#endif
}

// Reads the raw (uncalibrated) battery voltage in millivolts, or 0 if
// unavailable. The sense pin sits behind a 1:2 divider, so the ADC reading is
// multiplied by 3 to match the 小智 格子派 board's measurement.
int readBatteryRawMv()
{
#if defined(NRL_HAS_BATTERY_ADC) && NRL_HAS_BATTERY_ADC
    if (!s_adc_ready || s_adc == nullptr || s_adc_cali == nullptr) {
        return 0;
    }

    long sum = 0;
    int samples = 0;
    for (int i = 0; i < 16; ++i) {
        int raw = 0;
        if (adc_oneshot_read(s_adc, NRL_BATTERY_ADC_CHANNEL, &raw) == ESP_OK) {
            sum += raw;
            ++samples;
        }
    }
    if (samples == 0) {
        return 0;
    }

    int voltage = 0;
    if (adc_cali_raw_to_voltage(s_adc_cali, static_cast<int>(sum / samples), &voltage) != ESP_OK) {
        return 0;
    }
    return voltage * 3;
#else
    return 0;
#endif
}

// Applies the persisted calibration multiplier (battery_cal_milli / 1000) to
// the raw voltage. Falls back to the raw value if the config cannot be read.
int applyBatteryCalibration(const int raw_mv)
{
    if (raw_mv <= 0) {
        return 0;
    }
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    const unsigned scale = (cfg != nullptr && cfg->battery_cal_milli != 0u)
                               ? cfg->battery_cal_milli
                               : 1000u;
    return static_cast<int>((static_cast<long>(raw_mv) * static_cast<long>(scale) + 500L) / 1000L);
}

int readBatteryMv()
{
    return applyBatteryCalibration(readBatteryRawMv());
}

#if defined(NRL_HAS_DISPLAY) && NRL_HAS_DISPLAY && NRL_BOARD_IS_GEZIPAI_FAMILY

#include "../../lib/nrl_audio_bridge.h"
#include "../../lib/ble_config.h"
#include "../../lib/nrl_psram.h"
#include "../../lib/wifi_config_portal.h"
#include "../../services/aprs_service.h"
#include "../../services/cellular_ml307_service.h"
#include "../../services/espnow_link.h"
#include "../../services/fmo_service.h"
#include "../../services/fmo_favorites.h"
#include "../../services/server_list_store.h"
#include "../../services/speaker_info.h"
#include "../../services/fmo_cert_store.h"
#include "../../services/comm_mode.h"
#include "../../services/dmr_service.h"
#include "../../services/fmo_qso.h"
#include "../../services/fmo_qso_core.h"
#include "../../services/fmo_station_broadcast.h"
#include "../../services/display_notice.h"
#include "../../services/cw_service.h"
#include "../../services/map_tiles.h"
#include "../../services/music_player.h"
#include "../../services/music_playlist.h"
#include "../../services/ota_service.h"
#include "../../services/radio_favorites.h"
#include "../../services/storage_service.h"
#include "../../services/time_sync_service.h"
#include "../../services/sstv_service.h"
#include "../../services/signaling_service.h"
#include "../../lib/nrl_version.h"
#include "external_radio.h"
#include "fonts/lv_font_cjk.h"
#include "status_io.h"
#include "environment_sensors.h"
#include "i2c_device_discovery.h"
#include "bh4tdv_rf_io.h"
#include "sr110u.h"
#include "../../services/radio_config.h"

#include "../../lib/nrl_net_compat.h"

#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <esp_heap_caps.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <nvs.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char *TAG = "LCD";
#include <esp_adc/adc_oneshot.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_rgb.h>
#if NRL_DISPLAY_BUS_RGB
// Touch is only wired on the RGB-panel path (all esp_lcd_touch* usage below is
// under NRL_DISPLAY_BUS_RGB). Keeping the include out of the ST7789 path avoids
// pulling the esp_lcd_touch component on gezipai, which has no touch.
#include <esp_lcd_touch.h>
#include <esp_lcd_touch_gt1151.h>
#endif
#include <esp_lcd_panel_vendor.h>

#include <lvgl.h>

namespace {

constexpr int kWidth = NRL_DISPLAY_WIDTH;
constexpr int kHeight = NRL_DISPLAY_HEIGHT;

#ifndef NRL_DISPLAY_BUS_ST7789
#define NRL_DISPLAY_BUS_ST7789 0
#endif
#ifndef NRL_DISPLAY_BUS_RGB
#define NRL_DISPLAY_BUS_RGB 0
#endif

// LVGL partial render buffer height, in scan lines.
// Keep SPI panels (Gezipai ST7789, BI4UMD/BH4TDV-RF ILI9341) compact enough
// to live in internal DMA SRAM so SPI3 GDMA never reads PSRAM across MSPI
// Flash cache disables (which can stall SPI3 DMA and hang spi_device_get_trans_result).
constexpr int kBufLines = NRL_DISPLAY_BUS_RGB ? 60 : 24;

// ---- Tech-style palette (0xRRGGBB) ----
constexpr uint32_t kColorBg       = 0x070B11;  // near-black screen background
constexpr uint32_t kColorBar      = 0x0E1622;  // status/IP bar fill
constexpr uint32_t kColorAccent   = 0x22D3EE;  // cyan accent line
constexpr uint32_t kColorCallIdle = 0xE6EDF3;  // callsign while idle
constexpr uint32_t kColorCallLive = 0x22D3EE;  // callsign while receiving
constexpr uint32_t kColorSub      = 0x6F8BA0;  // muted blue-gray (SSID, bars)
constexpr uint32_t kColorTime     = 0xBFE9F5;  // clock
constexpr uint32_t kColorCaption  = 0x46627A;  // dim caption above callsign
constexpr uint32_t kColorIp       = 0x46D6E6;  // IP address (STA mode)
constexpr uint32_t kColorApWarn   = 0xF5B453;  // amber: config / AP mode
constexpr uint32_t kColorGood     = 0x4ADE80;  // strong signal
constexpr uint32_t kColorWeak     = 0xF87171;  // weak signal / low battery
constexpr uint32_t kColorTx       = 0xFF6B6B;  // transmitting (PTT held)
constexpr uint32_t kColorDuplex   = 0xA78BFA;  // transmitting + receiving
constexpr uint32_t kColorFmo      = 0xF5B453;  // FMO caller / link
constexpr uint32_t kColorDmr      = 0x10B981;  // DMR caller / link (emerald)

// APRS packets may contain Chinese comments. Keep the normal Latin UI font,
// but fall back to the bundled 16px GB2312 font for the ticker only.
lv_font_t s_font_aprs_16;
// 14 px UI font with the CJK fallback: full GB2312 coverage like
// s_font_aprs_16 but montserrat_14's 16 px line height, so the NRL/FMO
// server rows can be packed tighter on the BH4TDV-RF home page.
lv_font_t s_font_server_14;
#if NRL_BOARD_IS_BI4UMD_FAMILY
lv_font_t s_font_music_20;
constexpr size_t kBi4umdMusicListMaxRows = 48u;
#endif

// Battery pack assumed to be a single Li-ion cell (3.0 V .. 4.2 V).
constexpr int kBatteryMinMv = 3000;
constexpr int kBatteryMaxMv = 4200;

constexpr uint32_t kRefreshIntervalMs = 500u;
constexpr uint32_t kBatteryIntervalMs = 10000u;
constexpr int kStatusBarHeight = 34;
constexpr int kContentY = 36;
constexpr int kBottomBarHeight = 34;
constexpr int kContentHeight = kHeight - kContentY - kBottomBarHeight;

bool s_ready = false;
bool s_provisioning_mode = false;
lv_obj_t *s_lbl_provision_ip = nullptr;
lv_obj_t *s_lbl_provision_ssid = nullptr;
lv_obj_t *s_lbl_provision_ble = nullptr;

esp_lcd_panel_io_handle_t s_panel_io = nullptr;
esp_lcd_panel_handle_t s_panel = nullptr;

lv_display_t *s_disp = nullptr;
uint8_t *s_draw_buf = nullptr;
#if NRL_DISPLAY_BUS_RGB
NRL_PSRAM_BSS uint8_t s_rgb_draw_buffer[kWidth * kBufLines * 2u];
esp_lcd_touch_handle_t s_touch = nullptr;
esp_lcd_panel_io_handle_t s_touch_io = nullptr;
lv_indev_t *s_touch_indev = nullptr;
#elif NRL_BOARD_IS_BI4UMD_FAMILY
lv_indev_t *s_touch_indev = nullptr;
uint8_t s_bi4umd_touch_count = 0u;
uint16_t s_bi4umd_touch_x[2] = {};
uint16_t s_bi4umd_touch_y[2] = {};
#endif

lv_obj_t *s_lbl_caption = nullptr;
lv_obj_t *s_lbl_callsign = nullptr;
lv_obj_t *s_lbl_ssid = nullptr;
lv_obj_t *s_lbl_time = nullptr;
lv_obj_t *s_lbl_wifi = nullptr;
lv_obj_t *s_lbl_4g = nullptr;
lv_obj_t *s_lbl_vol = nullptr;
lv_obj_t *s_lbl_batt = nullptr;
lv_obj_t *s_lbl_ip = nullptr;
// BH4TDV_RF home: current NRL / FMO server name lines under the IP row.
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
lv_obj_t *s_lbl_nrl_server = nullptr;
lv_obj_t *s_lbl_fmo_server = nullptr;
#endif
lv_obj_t *s_lbl_cpu = nullptr;
lv_obj_t *s_lbl_gps = nullptr;
lv_obj_t *s_lbl_rf_rssi = nullptr;
lv_obj_t *s_lbl_rf_cfg = nullptr;
lv_obj_t *s_lbl_hint = nullptr;
lv_obj_t *s_lbl_ota = nullptr;
lv_obj_t *s_bar_ota = nullptr;
lv_obj_t *s_content = nullptr;
lv_obj_t *s_lbl_signaling = nullptr;
#if NRL_BOARD_IS_BI4UMD_FAMILY
enum class Bi4umdPage : uint8_t {
    Radio, Music, MusicList, Settings, Debug, Sensors, I2cScan
};
Bi4umdPage s_bi4umd_page = Bi4umdPage::Radio;
lv_obj_t *s_lbl_music_title = nullptr;
lv_obj_t *s_lbl_music_artist = nullptr;
lv_obj_t *s_lbl_music_state = nullptr;
lv_obj_t *s_lbl_music_format = nullptr;
lv_obj_t *s_lbl_music_source = nullptr;
lv_obj_t *s_list_music = nullptr;
lv_obj_t *s_btn_music_play_label = nullptr;
lv_obj_t *s_btn_music_repeat_label = nullptr;
lv_obj_t *s_lbl_settings_mic = nullptr;
lv_obj_t *s_lbl_settings_volume = nullptr;
lv_obj_t *s_lbl_sensors = nullptr;
lv_obj_t *s_lbl_i2c_scan = nullptr;
NRL_PSRAM_BSS char s_shown_sensors[256];
NRL_PSRAM_BSS char s_shown_i2c_scan[1024];
uint32_t s_i2c_scan_revision = UINT32_MAX;
NRL_PSRAM_BSS char s_shown_music_path[256];
bool s_shown_music_playing = false;
size_t s_music_tap_index = SIZE_MAX;
size_t s_music_hw_index = 0u;
uint32_t s_music_tap_ms = 0u;
lv_obj_t *s_music_tap_row = nullptr;
bool s_bi4umd_aprs_from_settings = false;
bool s_bi4umd_sstv_from_settings = false;
bool s_bi4umd_map_from_settings = false;

// Map page (slippy tiles + APRS station overlay, touch-driven). The viewport
// sits between the EXIT/title row and the zoom button row; a 2x2 grid of
// 256 px tiles covers it at any sub-tile pan offset (240x180 + 255 px of
// offset fits inside 512x512).
constexpr int kMapCols = 2;
constexpr int kMapRows = 2;
constexpr int kMapTilePx = 256;
constexpr int kMapViewY = 28;   // below the EXIT/title row
constexpr int kMapViewH = 220;  // nearly fills the content area below the title
constexpr uint8_t kMapZoomMin = 3u;
constexpr uint8_t kMapZoomMax = 17u;
constexpr uint8_t kMapZoomDefault = 12u;
constexpr size_t kMapMarkerMax = 12u;
lv_obj_t *s_map_view = nullptr; // clipping container for tiles + markers
lv_obj_t *s_map_tiles[kMapCols * kMapRows] = {};
lv_image_dsc_t s_map_dsc[kMapCols * kMapRows] = {};
int32_t s_map_tile_x[kMapCols * kMapRows] = {}; // tile each widget currently shows
int32_t s_map_tile_y[kMapCols * kMapRows] = {};
bool s_map_tile_filled[kMapCols * kMapRows] = {};
lv_obj_t *s_map_markers[kMapMarkerMax] = {};
lv_obj_t *s_map_marker_labels[kMapMarkerMax] = {};
lv_obj_t *s_map_lbl_title = nullptr;
double s_map_cx = 0.0; // viewport center in global pixels at s_map_zoom
double s_map_cy = 0.0;
uint8_t s_map_zoom = kMapZoomDefault;
bool s_map_centered = false; // initial center picked once (GPS/default/station)
uint32_t s_map_tile_rev = 0u;
uint32_t s_map_station_rev = UINT32_MAX;

// SSTV TX page: SD-card JPEG picker + mode toggle + send/progress.
constexpr size_t kSstvMaxFiles = 24u;
constexpr size_t kSstvNameLen = 48u;
constexpr size_t kSstvRows = 6u;
NRL_PSRAM_BSS char s_sstv_files[kSstvMaxFiles][kSstvNameLen];
size_t s_sstv_file_count = 0u;
size_t s_sstv_page = 0u;
int s_sstv_selected = -1;
SSTV_Mode s_sstv_mode = SSTV_MODE_ROBOT36;
lv_obj_t *s_sstv_lbl_status = nullptr;
lv_obj_t *s_sstv_btn_send = nullptr;
uint32_t s_sstv_rev = UINT32_MAX;
volatile bool s_sstv_exit_requested = false;
bool s_sstv_rx_view = false;
lv_obj_t *s_sstv_rx_image = nullptr;
lv_obj_t *s_sstv_rx_status = nullptr;
lv_image_dsc_t s_sstv_rx_dsc = {};
uint32_t s_sstv_rx_revision = UINT32_MAX;
uint32_t s_sstv_rx_saved_revision = UINT32_MAX;
bool s_sstv_rx_save_ok = false;
SstvRxSource s_sstv_rx_source = SSTV_SOURCE_MIC;
char s_sstv_rx_status_cache[80] = {};
#endif

#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
// RX-only SSTV view for the 240x240, button-operated Gezipai boards. The
// service owns this 320x256 RGB565 buffer; LVGL scales it into the 240x170
// centre area without making another full-frame copy.
lv_obj_t *s_gezipai_sstv_image = nullptr;
lv_obj_t *s_gezipai_sstv_status = nullptr;
lv_image_dsc_t s_gezipai_sstv_dsc = {};
uint32_t s_gezipai_sstv_revision = UINT32_MAX;
SstvRxSource s_gezipai_sstv_source = SSTV_SOURCE_MIC;
char s_gezipai_sstv_status_cache[80] = {};
#endif

uint32_t s_last_refresh_ms = 0u;
uint32_t s_last_battery_ms = 0u;
int s_battery_mv = 0;
bool s_time_sync_started = false;

enum class MenuPage : uint8_t {
    Main,
    Language,
    Ota,
    About,
    Aprs,
    AprsSettings,
    AprsList,
    AprsGps,
    Signaling,
    Ctcss,
    Mdc,
    Dtmf,
    Cw,
    Map,
    Sstv,
    FmoServers,
    DmrTgs,
    DmrServers,
};

enum class MainMenuAction : uint8_t {
    Back,
    CommMode,
    DmrTg,
    DmrServers,
    PttMode,
    F2Ptt,
    Fmo,
    FmoServers,
    FmoBcast,
    NrlCodec,
    NowCodec,
    Cw,
    Signaling,
    Ota,
    Aprs,
    Language,
    About,
    Map,
    Sstv,
};

// Gezipai's six-row viewport puts the frequently used radio applications
// first, followed by link/audio settings and finally system maintenance.
// BI4UMD keeps its established touch-menu order.
constexpr MainMenuAction kMainMenuActions[] = {
    MainMenuAction::Back,
    MainMenuAction::CommMode,
    MainMenuAction::DmrTg,
    MainMenuAction::DmrServers,
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    MainMenuAction::Sstv,
    MainMenuAction::Aprs,
    MainMenuAction::Cw,
    MainMenuAction::Signaling,
    MainMenuAction::PttMode,
    MainMenuAction::Fmo,
    MainMenuAction::FmoServers,
    MainMenuAction::FmoBcast,
    MainMenuAction::NrlCodec,
    MainMenuAction::NowCodec,
    MainMenuAction::Ota,
    MainMenuAction::Language,
    MainMenuAction::About,
#else
    MainMenuAction::PttMode,
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    MainMenuAction::F2Ptt,
#endif
    MainMenuAction::Fmo,
    MainMenuAction::FmoServers,
    MainMenuAction::FmoBcast,
    MainMenuAction::NrlCodec,
    MainMenuAction::NowCodec,
    MainMenuAction::Cw,
    MainMenuAction::Signaling,
    MainMenuAction::Ota,
    MainMenuAction::Aprs,
    MainMenuAction::Language,
    MainMenuAction::About,
    MainMenuAction::Map,
    MainMenuAction::Sstv,
#endif
};
constexpr size_t kMainMenuActionCount =
    sizeof(kMainMenuActions) / sizeof(kMainMenuActions[0]);

// Written by STATUS_IO_Poll() and consumed only by Display_Poll(). Keeping
// LVGL out of the button/audio task avoids cross-task widget access.
volatile bool s_menu_active = false;
volatile bool s_menu_open_requested = false;
volatile int s_menu_nav_pending = 0;
volatile unsigned s_menu_confirm_pending = 0u;
volatile uint32_t s_hw_key_pending = 0u;
volatile bool s_cw_exit_requested = false;
// bi4umd map page touch EXIT; same deferred-teardown pattern as the CW exit
// (rebuilding inside the button's own CLICKED event would free the pressed
// widget mid-dispatch).
volatile bool s_map_exit_requested = false;
// Set while the bi4umd straight-key touch area is held; the CW page skips its
// revision-triggered rebuild during that time so the pressed widget is not
// destroyed under the finger.
bool s_cw_key_down = false;
MenuPage s_menu_page = MenuPage::Main;
bool s_menu_chinese = true;
size_t s_menu_index = 0u;
bool s_menu_ota_requested = false;
uint32_t s_menu_ota_check_baseline_ms = 0u;
uint32_t s_menu_ota_refresh_ms = 0u;
uint32_t s_menu_aprs_refresh_ms = 0u;
uint32_t s_menu_aprs_revision = 0u;
char s_menu_ota_state[224] = {};
char s_menu_message[64] = {};
uint32_t s_menu_message_until_ms = 0u;
// The full OTA manifest is about 3.7 KB. Keeping it as a local variable in
// processMenuInput() consumed most of nrl_main_loop's 6 KB stack even when the
// main menu (not the OTA page) was being opened, corrupting its return address.
NrlOtaStatus *s_ota_ui_status = nullptr;

const char *menuText(const char *english, const char *chinese)
{
    return s_menu_chinese ? chinese : english;
}

void localizeDisplayNotice(char *out, size_t out_size, const char *notice)
{
    if (out == nullptr || out_size == 0u) return;
    if (notice == nullptr) notice = "";
    if (!s_menu_chinese) {
        snprintf(out, out_size, "%s", notice);
        return;
    }

    struct NoticeTranslation {
        const char *english;
        const char *chinese;
    };
    static constexpr NoticeTranslation kOtaNotices[] = {
        {"OTA CHECKING...", "OTA检查中..."},
        {"FIRMWARE IS UP TO DATE", "固件已是最新版本"},
        {"OTA CHECK FAILED", "OTA检查失败"},
        {"OTA UPDATE FAILED", "OTA升级失败"},
        {"OTA UPDATING...", "OTA升级中..."},
        {"OTA UPLOADING...", "OTA上传中..."},
        {"OTA COMPLETE - REBOOTING", "OTA完成，正在重启"},
    };
    for (const auto &translation : kOtaNotices) {
        if (strcmp(notice, translation.english) == 0) {
            snprintf(out, out_size, "%s", translation.chinese);
            return;
        }
    }
    constexpr char kUpdatingPrefix[] = "OTA UPDATING ";
    if (strncmp(notice, kUpdatingPrefix, sizeof(kUpdatingPrefix) - 1u) == 0) {
        snprintf(out, out_size, "OTA升级中 %s", notice + sizeof(kUpdatingPrefix) - 1u);
        return;
    }
    constexpr char kNewFirmwarePrefix[] = "NEW FIRMWARE ";
    if (strncmp(notice, kNewFirmwarePrefix, sizeof(kNewFirmwarePrefix) - 1u) == 0) {
        snprintf(out, out_size, "发现新固件 %s", notice + sizeof(kNewFirmwarePrefix) - 1u);
        return;
    }
    snprintf(out, out_size, "%s", notice);
}

const lv_font_t *menuFont(const lv_font_t *english_font)
{
    return s_menu_chinese ? &s_font_aprs_16 : english_font;
}

void loadMenuLanguage()
{
    nvs_handle_t nvs;
    uint8_t language = 1u;
    if (nvs_open("display", NVS_READONLY, &nvs) == ESP_OK) {
        (void)nvs_get_u8(nvs, "language", &language);
        nvs_close(nvs);
    }
    s_menu_chinese = language != 0u;
}

void saveMenuLanguage()
{
    nvs_handle_t nvs;
    if (nvs_open("display", NVS_READWRITE, &nvs) == ESP_OK) {
        (void)nvs_set_u8(nvs, "language", s_menu_chinese ? 1u : 0u);
        (void)nvs_commit(nvs);
        nvs_close(nvs);
    }
}

// Cached on-screen text, so labels are only rewritten when a value changes.
char s_shown_callsign[16] = {};
NRL_PSRAM_BSS char s_shown_ssid[160];
char s_shown_time[16] = {};
char s_shown_wifi[28] = {};
char s_shown_4g[24] = {};
uint32_t s_shown_4g_color = 0u;
char s_shown_vol[16] = {};
char s_shown_batt[20] = {};
NRL_PSRAM_BSS char s_shown_ip[96];
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
NRL_PSRAM_BSS char s_shown_nrl_server[128];
NRL_PSRAM_BSS char s_shown_fmo_server[128];
#endif
char s_shown_cpu[12] = {};
char s_shown_gps[16] = {};
char s_shown_rf_rssi[12] = {};
char s_shown_rf_cfg[64] = {};
NRL_PSRAM_BSS char s_shown_ota[160]; // sized for a scrolling APRS monitor line
NRL_PSRAM_BSS char s_shown_signaling[160];
int s_shown_state = -1;  // caption: -1 unset, 0 standby, 1 last heard, 2 rx, 3 tx
char s_shown_caption[32] = {};
uint32_t s_shown_caption_color = UINT32_MAX;
uint32_t s_shown_call_color = UINT32_MAX;
bool s_shown_media = false;
NRL_PSRAM_BSS char s_cached_radio_path[256];
char s_cached_radio_name[RADIO_FAV_NAME_SIZE] = {};
uint32_t s_radio_name_refresh_ms = 0u;

void refreshVolume();
lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color);
lv_obj_t *prepareContent();
bool setLabel(lv_obj_t *label, char *cache, size_t cache_size, const char *text);
void buildUi();
void buildProvisioningUi();
void buildHomeContent();
void buildMenuUi();
size_t menuItemCount();
#if NRL_BOARD_IS_BI4UMD_FAMILY
void menuTouchPressed(lv_event_t *event);
void menuTouchReleased(lv_event_t *event);
void attachSwipeNav(lv_obj_t *root);
void processSwipeNav();
#endif
#if NRL_BOARD_IS_BI4UMD_FAMILY
void buildBi4umdMusicContent();
void buildBi4umdMusicListContent();
void buildBi4umdSettingsContent();
void buildBi4umdDebugContent();
void buildBi4umdSensorsContent();
void buildBi4umdI2cScanContent();
void refreshBi4umdSensors();
void refreshBi4umdI2cScan();
void refreshBi4umdMusic();
void rebuildBi4umdMusicList();
#endif

NrlOtaStatus *otaUiSnapshot()
{
    if (s_ota_ui_status == nullptr) {
        s_ota_ui_status = static_cast<NrlOtaStatus *>(
            heap_caps_calloc(1, sizeof(NrlOtaStatus), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (s_ota_ui_status == nullptr) {
            s_ota_ui_status = static_cast<NrlOtaStatus *>(
                heap_caps_calloc(1, sizeof(NrlOtaStatus), MALLOC_CAP_8BIT));
        }
    }
    if (s_ota_ui_status == nullptr) {
        return nullptr;
    }
    memset(s_ota_ui_status, 0, sizeof(*s_ota_ui_status));
    OtaService_GetStatus(s_ota_ui_status);
    return s_ota_ui_status;
}

//============================ Panel bring-up =================================

bool initPanel()
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (!BI4UMD_Display_Init(&s_panel_io)) {
        ESP_LOGI(TAG,"[LCD] BI4UMD ILI9341V init failed");
        return false;
    }
    return true;
#else
#if NRL_PIN_DISPLAY_BL >= 0
    // Backlight off until the first frame is drawn, to avoid a white flash.
    gpio_config_t bl_cfg = {};
    bl_cfg.pin_bit_mask = 1ULL << NRL_PIN_DISPLAY_BL;
    bl_cfg.mode = GPIO_MODE_OUTPUT;
    gpio_config(&bl_cfg);
    gpio_set_level(static_cast<gpio_num_t>(NRL_PIN_DISPLAY_BL), 0);
#endif

#if NRL_DISPLAY_BUS_RGB
    esp_lcd_rgb_panel_config_t panel_cfg = {};
    panel_cfg.clk_src = LCD_CLK_SRC_DEFAULT;
    panel_cfg.timings.pclk_hz = 26 * 1000 * 1000;
    panel_cfg.timings.h_res = kWidth;
    panel_cfg.timings.v_res = kHeight;
    panel_cfg.timings.hsync_pulse_width = 1;
    panel_cfg.timings.hsync_back_porch = 40;
    panel_cfg.timings.hsync_front_porch = 20;
    panel_cfg.timings.vsync_pulse_width = 1;
    panel_cfg.timings.vsync_back_porch = 10;
    panel_cfg.timings.vsync_front_porch = 5;
    panel_cfg.timings.flags.pclk_active_neg = true;
    panel_cfg.data_width = 16;
    panel_cfg.in_color_format = LCD_COLOR_FMT_RGB565;
    panel_cfg.out_color_format = LCD_COLOR_FMT_RGB565;
    panel_cfg.num_fbs = 2;
    panel_cfg.dma_burst_size = 128;
    panel_cfg.hsync_gpio_num = static_cast<gpio_num_t>(NRL_PIN_LCD_HSYNC);
    panel_cfg.vsync_gpio_num = static_cast<gpio_num_t>(NRL_PIN_LCD_VSYNC);
    panel_cfg.de_gpio_num = static_cast<gpio_num_t>(NRL_PIN_LCD_DE);
    panel_cfg.pclk_gpio_num = static_cast<gpio_num_t>(NRL_PIN_LCD_PCLK);
    panel_cfg.disp_gpio_num = static_cast<gpio_num_t>(NRL_PIN_LCD_DISP);
    panel_cfg.data_gpio_nums[0] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA0);
    panel_cfg.data_gpio_nums[1] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA1);
    panel_cfg.data_gpio_nums[2] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA2);
    panel_cfg.data_gpio_nums[3] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA3);
    panel_cfg.data_gpio_nums[4] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA4);
    panel_cfg.data_gpio_nums[5] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA5);
    panel_cfg.data_gpio_nums[6] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA6);
    panel_cfg.data_gpio_nums[7] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA7);
    panel_cfg.data_gpio_nums[8] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA8);
    panel_cfg.data_gpio_nums[9] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA9);
    panel_cfg.data_gpio_nums[10] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA10);
    panel_cfg.data_gpio_nums[11] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA11);
    panel_cfg.data_gpio_nums[12] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA12);
    panel_cfg.data_gpio_nums[13] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA13);
    panel_cfg.data_gpio_nums[14] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA14);
    panel_cfg.data_gpio_nums[15] = static_cast<gpio_num_t>(NRL_PIN_LCD_DATA15);
    panel_cfg.flags.fb_in_psram = true;
    if (esp_lcd_new_rgb_panel(&panel_cfg, &s_panel) != ESP_OK) {
        ESP_LOGI(TAG,"[LCD] RGB panel init failed");
        return false;
    }
#else
    spi_bus_config_t bus_cfg = {};
    bus_cfg.sclk_io_num = NRL_PIN_DISPLAY_SCLK;
    bus_cfg.mosi_io_num = NRL_PIN_DISPLAY_MOSI;
    bus_cfg.miso_io_num = -1;
    bus_cfg.quadwp_io_num = -1;
    bus_cfg.quadhd_io_num = -1;
    bus_cfg.max_transfer_sz = kWidth * kBufLines * static_cast<int>(sizeof(uint16_t));
    if (spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO) != ESP_OK) {
        ESP_LOGI(TAG,"[LCD] SPI bus init failed");
        return false;
    }

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.cs_gpio_num = static_cast<gpio_num_t>(NRL_PIN_DISPLAY_CS);
    io_cfg.dc_gpio_num = static_cast<gpio_num_t>(NRL_PIN_DISPLAY_DC);
    io_cfg.spi_mode = 3;
    io_cfg.pclk_hz = 40 * 1000 * 1000;
    io_cfg.trans_queue_depth = 10;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    if (esp_lcd_new_panel_io_spi(SPI3_HOST, &io_cfg, &s_panel_io) != ESP_OK) {
        ESP_LOGI(TAG,"[LCD] panel IO init failed");
        return false;
    }

    esp_lcd_panel_dev_config_t panel_cfg = {};
    panel_cfg.reset_gpio_num = static_cast<gpio_num_t>(NRL_PIN_DISPLAY_RST);
    panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
    panel_cfg.bits_per_pixel = 16;
    if (esp_lcd_new_panel_st7789(s_panel_io, &panel_cfg, &s_panel) != ESP_OK) {
        ESP_LOGI(TAG,"[LCD] ST7789 init failed");
        return false;
    }
#endif

    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
#if NRL_DISPLAY_BUS_RGB
    esp_lcd_panel_invert_color(s_panel, false);
#else
    esp_lcd_panel_invert_color(s_panel, true);
#endif
    esp_lcd_panel_swap_xy(s_panel, false);
    esp_lcd_panel_mirror(s_panel, false, false);
    esp_lcd_panel_disp_on_off(s_panel, true);
    return true;
#endif
}

//============================ LVGL <-> esp_lcd ===============================

// LVGL time base: millis() is a 32-bit millisecond counter, exactly what LVGL
// wants from its tick callback.
uint32_t lvglTick()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

// esp_lcd finished pushing a chunk over SPI -> let LVGL reuse the buffer.
// Runs in the SPI ISR; lv_display_flush_ready() only flips a flag, so this is
// safe here.
bool onColorTransDone(esp_lcd_panel_io_handle_t /*io*/,
                      esp_lcd_panel_io_event_data_t * /*edata*/,
                      void *user_ctx)
{
    lv_display_flush_ready(static_cast<lv_display_t *>(user_ctx));
    return false;
}

// LVGL hands us a rendered chunk; byte-swap it (ST7789-over-SPI is big-endian
// RGB565, LVGL renders little-endian) and DMA it to the panel.
void lvglFlush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    const int32_t count = (area->x2 - area->x1 + 1) * (area->y2 - area->y1 + 1);
    if (!BI4UMD_Display_Flush(s_panel_io, area->x1, area->y1,
                              area->x2, area->y2, px_map,
                              static_cast<size_t>(count))) {
        // A failed queued transfer has no completion callback. Release LVGL's
        // render buffer here so one SPI error cannot freeze all later frames.
        ESP_LOGE(TAG, "[LCD] BI4UMD flush failed (%ld pixels)",
                 static_cast<long>(count));
        lv_display_flush_ready(disp);
    }
#else
    esp_lcd_panel_handle_t panel =
        static_cast<esp_lcd_panel_handle_t>(lv_display_get_user_data(disp));

#if NRL_DISPLAY_BUS_ST7789
    const int32_t count = (area->x2 - area->x1 + 1) * (area->y2 - area->y1 + 1);
    uint16_t *pixels = reinterpret_cast<uint16_t *>(px_map);
    for (int32_t i = 0; i < count; ++i) {
        pixels[i] = static_cast<uint16_t>((pixels[i] >> 8) | (pixels[i] << 8));
    }
#endif

    if (esp_lcd_panel_draw_bitmap(panel, area->x1, area->y1,
                                  area->x2 + 1, area->y2 + 1, px_map) != ESP_OK) {
        // A rejected transfer (e.g. PSRAM buffer while the flash cache is
        // off for an NVS write) has no completion callback; release LVGL's
        // render buffer so one SPI error cannot freeze all later frames.
        lv_display_flush_ready(disp);
    }
#if NRL_DISPLAY_BUS_RGB
    lv_display_flush_ready(disp);
#endif
#endif
}

bool initLvgl()
{
    lv_init();

    size_t buf_bytes = static_cast<size_t>(kWidth) * kBufLines * 2u;
#if NRL_DISPLAY_BUS_RGB
    s_draw_buf = s_rgb_draw_buffer;
#else
    // Keep the SPI LCD render buffer strictly in internal DMA SRAM (11.5 KB for
    // 240x24). Sourcing SPI3 GDMA directly from PSRAM on ESP32-S3 risks a GDMA
    // stall whenever SPI1 Flash writes (LittleFS / NVS) disable the MSPI cache,
    // which would hang esp_lcd_panel_io_spi in spi_device_get_trans_result().
    s_draw_buf = static_cast<uint8_t *>(
        heap_caps_malloc(buf_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    if (s_draw_buf == nullptr) {
        buf_bytes /= 2u;
        s_draw_buf = static_cast<uint8_t *>(
            heap_caps_malloc(buf_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }
#endif
    if (s_draw_buf == nullptr) {
        ESP_LOGI(TAG,"[LCD] draw buffer alloc failed");
        return false;
    }

    s_disp = lv_display_create(kWidth, kHeight);
    if (s_disp == nullptr) {
        ESP_LOGI(TAG,"[LCD] lv_display_create failed");
        return false;
    }
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_user_data(s_disp, s_panel);
    lv_display_set_flush_cb(s_disp, lvglFlush);
    lv_display_set_buffers(s_disp, s_draw_buf, nullptr, buf_bytes,
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_tick_set_cb(lvglTick);

#if NRL_DISPLAY_BUS_ST7789 || NRL_DISPLAY_BUS_ILI9341
    esp_lcd_panel_io_callbacks_t io_cbs = {};
    io_cbs.on_color_trans_done = onColorTransDone;
    esp_lcd_panel_io_register_event_callbacks(s_panel_io, &io_cbs, s_disp);
#endif
    return true;
}

#if NRL_BOARD_IS_BI4UMD_FAMILY
void bi4umdTouchRead(lv_indev_t *, lv_indev_data_t *data)
{
    s_bi4umd_touch_count = BI4UMD_Touch_ReadPoints(
        s_bi4umd_touch_x, s_bi4umd_touch_y, 2u);
    if (data != nullptr && s_bi4umd_touch_count != 0u) {
        data->point.x = static_cast<int16_t>(s_bi4umd_touch_x[0]);
        data->point.y = static_cast<int16_t>(s_bi4umd_touch_y[0]);
        data->state = LV_INDEV_STATE_PRESSED;
    } else if (data != nullptr) {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

bool initBi4umdTouch()
{
    if (!BI4UMD_Touch_Init()) return false;
    s_touch_indev = lv_indev_create();
    if (s_touch_indev == nullptr) return false;
    lv_indev_set_type(s_touch_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(s_touch_indev, s_disp);
    lv_indev_set_read_cb(s_touch_indev, bi4umdTouchRead);
    return true;
}

void bi4umdPttEvent(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) STATUS_IO_SetSoftPtt(true);
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) STATUS_IO_SetSoftPtt(false);
}

bool bi4umdIsRadioPath(const char *path)
{
    return path != nullptr &&
           (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0);
}

size_t bi4umdScanSdMusic()
{
    if (!STORAGE_SdMounted() && !STORAGE_SdMountRetry()) {
        return 0u;
    }

    size_t tracks = PLAYLIST_Scan();
    if (PLAYLIST_AtRoot()) {
        const size_t dirs = PLAYLIST_DirCount();
        for (size_t i = 0; i < dirs; ++i) {
            const char *path = PLAYLIST_GetDirPath(i);
            if (path != nullptr && strncmp(path, "/sdcard", 7) == 0) {
                if (PLAYLIST_EnterDir(i)) {
                    tracks = PLAYLIST_Count();
                }
                break;
            }
        }
    }
    return tracks;
}

void bi4umdShowRadioPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Radio;
    buildHomeContent();
}

void bi4umdShowMusicPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Music;
    buildBi4umdMusicContent();
    if (!MUSIC_IsPlaying() && PLAYLIST_Count() == 0u) {
        const size_t tracks = bi4umdScanSdMusic();
        char status[40] = {};
        snprintf(status, sizeof(status), STORAGE_SdMounted() ? "SD: %u tracks" : "SD mount failed",
                 static_cast<unsigned>(tracks));
        lv_label_set_text(s_lbl_music_source, status);
        rebuildBi4umdMusicList();
    }
}

void bi4umdShowMusicListPage(lv_event_t *)
{
    const int current = PLAYLIST_CurrentIndex();
    s_music_hw_index = current >= 0 ? static_cast<size_t>(current) : 0u;
    s_bi4umd_page = Bi4umdPage::MusicList;
    buildBi4umdMusicListContent();
}

void bi4umdShowSettingsPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Settings;
    buildBi4umdSettingsContent();
}

void bi4umdShowDebugPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Debug;
    buildBi4umdDebugContent();
}

void bi4umdShowSensorsPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Sensors;
    buildBi4umdSensorsContent();
}

void bi4umdShowI2cScanPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::I2cScan;
    buildBi4umdI2cScanContent();
}

void bi4umdRunI2cScan(lv_event_t *)
{
    if (s_lbl_i2c_scan != nullptr) {
        lv_label_set_text(s_lbl_i2c_scan, "Scanning raw 0x00-0xFF...");
        lv_refr_now(nullptr);
    }
    if (!I2C_DEVICE_DISCOVERY_Scan()) {
        if (s_lbl_i2c_scan != nullptr) lv_label_set_text(s_lbl_i2c_scan, "SCAN FAILED");
        return;
    }
    // Rebind the safety-critical expander immediately. The sensor worker
    // observes the discovery revision and reinitializes itself asynchronously.
    (void)BH4TDV_RF_IO_Init();
    s_i2c_scan_revision = UINT32_MAX;
    refreshBi4umdI2cScan();
}

void bi4umdOpenMainMenu(lv_event_t *)
{
    s_bi4umd_aprs_from_settings = false;
    s_bi4umd_page = Bi4umdPage::Radio;
    Display_MenuOpen();
}

void bi4umdOpenAprsPage(const MenuPage page)
{
    STATUS_IO_SetSoftPtt(false);
    s_bi4umd_page = Bi4umdPage::Radio;
    s_menu_active = true;
    s_menu_open_requested = false;
    s_menu_nav_pending = 0;
    s_menu_confirm_pending = 0u;
    s_menu_message[0] = '\0';
    s_menu_page = page;
    s_menu_index = 0u;
    s_menu_aprs_refresh_ms = 0u;
    s_menu_aprs_revision = APRS_SERVICE_GetStationRevision();
    s_bi4umd_aprs_from_settings = true;
    buildMenuUi();
}

void bi4umdOpenGpsPage(lv_event_t *)
{
    bi4umdOpenAprsPage(MenuPage::AprsGps);
}

void bi4umdOpenAprsListPage(lv_event_t *)
{
    bi4umdOpenAprsPage(MenuPage::AprsList);
}

void bi4umdOpenMapPage(lv_event_t *)
{
    STATUS_IO_SetSoftPtt(false);
    s_menu_active = true;
    s_menu_open_requested = false;
    s_menu_nav_pending = 0;
    s_menu_confirm_pending = 0u;
    s_menu_message[0] = '\0';
    s_menu_page = MenuPage::Map;
    s_menu_index = 0u;
    s_bi4umd_map_from_settings = true;
    buildMenuUi();
}

void bi4umdMenuUp(lv_event_t *) { Display_MenuNavigate(1); }
void bi4umdMenuDown(lv_event_t *) { Display_MenuNavigate(-1); }
void bi4umdMenuConfirm(lv_event_t *) { Display_MenuConfirm(); }

void addBi4umdMenuButtons()
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_content == nullptr) return;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    return;
#endif
    if (s_menu_page == MenuPage::Cw) return;
    // The map page is fully touch-driven (drag + zoom/EXIT buttons).
    if (s_menu_page == MenuPage::Map) return;
    // The SSTV page is touch-driven too (picker + SEND/STOP buttons).
    if (s_menu_page == MenuPage::Sstv) return;
    auto menu_button = [](int x, const char *text, lv_event_cb_t callback,
                          int width = 64, int height = 38) {
        lv_obj_t *button = lv_button_create(s_content);
        lv_obj_set_pos(button, x,
                       s_menu_page == MenuPage::AprsList || s_menu_page == MenuPage::AprsGps
                           ? 208 : 178);
        lv_obj_set_size(button, width, height);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &s_font_aprs_16, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_menu_page == MenuPage::AprsList || s_menu_page == MenuPage::AprsGps) {
        menu_button(kWidth - 48, LV_SYMBOL_LEFT, bi4umdMenuConfirm, 40, 40);
        return;
    }
    if (s_menu_page == MenuPage::About) {
        menu_button((kWidth - 40) / 2, LV_SYMBOL_LEFT, bi4umdMenuConfirm, 40, 40);
        return;
    }
#endif
    menu_button(10, menuText("UP", "上"), bi4umdMenuUp);
    menu_button(88, menuText("DOWN", "下"), bi4umdMenuDown);
    menu_button(166, menuText("OK", "确认"), bi4umdMenuConfirm);
#endif
}

void bi4umdMusicPrev(lv_event_t *)
{
    if (bi4umdIsRadioPath(MUSIC_CurrentPath())) (void)RADIO_FAV_Prev();
    else (void)PLAYLIST_Prev();
}

void bi4umdMusicNext(lv_event_t *)
{
    if (bi4umdIsRadioPath(MUSIC_CurrentPath())) (void)RADIO_FAV_Next();
    else (void)PLAYLIST_Next();
}

void bi4umdMusicToggle(lv_event_t *)
{
    if (MUSIC_IsPlaying()) {
        MUSIC_Stop();
        return;
    }

    char path[256] = {};
    snprintf(path, sizeof(path), "%s", MUSIC_CurrentPath());
    if (path[0] != '\0') {
        (void)MUSIC_PlayFile(path);
        return;
    }

    MUSIC_GetRadioUrl(path, sizeof(path));
    if (path[0] != '\0') (void)MUSIC_PlayFile(path);
    else (void)PLAYLIST_Next();
}

void bi4umdMusicRepeat(lv_event_t *)
{
    (void)PLAYLIST_ToggleRepeatMode();
    refreshBi4umdMusic();
}

void bi4umdMusicRefresh(lv_event_t *)
{
    lv_label_set_text(s_lbl_music_source, "Scanning SD...");
    lv_refr_now(nullptr);
    const size_t tracks = bi4umdScanSdMusic();
    char status[40] = {};
    snprintf(status, sizeof(status), STORAGE_SdMounted() ? "SD: %u tracks" : "SD mount failed",
             static_cast<unsigned>(tracks));
    lv_label_set_text(s_lbl_music_source, status);
    rebuildBi4umdMusicList();
}

void bi4umdMusicAdjustVolume(const int delta)
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) return;
    int volume = static_cast<int>(cfg->line_out_volume) + delta;
    if (volume < 0) volume = 0;
    if (volume > 255) volume = 255;
    if (volume != static_cast<int>(cfg->line_out_volume)) {
        EXTERNAL_RADIO_SetLineOutVolume(static_cast<uint8_t>(volume), true);
        refreshVolume();
    }
}

void bi4umdMusicVolumeDown(lv_event_t *) { bi4umdMusicAdjustVolume(-3); }
void bi4umdMusicVolumeUp(lv_event_t *) { bi4umdMusicAdjustVolume(3); }

void refreshBi4umdSettingsValues()
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) return;
    char text[12] = {};
    if (s_lbl_settings_mic != nullptr) {
        snprintf(text, sizeof(text), "%u", static_cast<unsigned>(cfg->mic_volume));
        lv_label_set_text(s_lbl_settings_mic, text);
    }
    if (s_lbl_settings_volume != nullptr) {
        snprintf(text, sizeof(text), "%u", static_cast<unsigned>(cfg->line_out_volume));
        lv_label_set_text(s_lbl_settings_volume, text);
    }
}

void bi4umdSettingsAdjustMic(const int delta)
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) return;
    int value = static_cast<int>(cfg->mic_volume) + delta;
    if (value < 0) value = 0;
    if (value > 255) value = 255;
    if (value != static_cast<int>(cfg->mic_volume)) {
        EXTERNAL_RADIO_SetMicVolume(static_cast<uint8_t>(value), true);
        refreshBi4umdSettingsValues();
    }
}

void bi4umdSettingsMicDown(lv_event_t *) { bi4umdSettingsAdjustMic(-16); }
void bi4umdSettingsMicUp(lv_event_t *) { bi4umdSettingsAdjustMic(16); }
void bi4umdSettingsVolumeDown(lv_event_t *)
{
    bi4umdMusicAdjustVolume(-3);
    refreshBi4umdSettingsValues();
}
void bi4umdSettingsVolumeUp(lv_event_t *)
{
    bi4umdMusicAdjustVolume(3);
    refreshBi4umdSettingsValues();
}

void refreshBi4umdSensors()
{
    if (s_lbl_sensors == nullptr) return;
    EnvironmentSensorSnapshot sensor = {};
    (void)ENV_SENSORS_GetSnapshot(&sensor);
    char text[sizeof(s_shown_sensors)] = {};
    char temp[20] = "--";
    char temp2[24] = "--";
    char pressure[24] = "--";
    char lux[24] = "--";
    char humidity[24] = "AHT20 CONFLICT";
    char heading[24] = "--";
    char magnetic[64] = "-- / -- / -- uT";
    if (sensor.aht20_valid) {
        snprintf(temp2, sizeof(temp2), "%.1f C", sensor.aht20_temperature_c);
    }
    if (sensor.bmp280_valid) {
        snprintf(temp, sizeof(temp), "%.1f C", sensor.temperature_c);
        snprintf(pressure, sizeof(pressure), "%.1f hPa", sensor.pressure_hpa);
    }
    if (sensor.bh1750_valid) snprintf(lux, sizeof(lux), "%.0f lx", sensor.illuminance_lux);
    if (sensor.bme280_humidity_valid || sensor.aht20_valid) {
        snprintf(humidity, sizeof(humidity), "%.0f %%RH", sensor.humidity_percent);
    }
    if (sensor.qmc5883l_valid) {
        snprintf(heading, sizeof(heading), "%.1f deg (UNCAL)", sensor.heading_deg);
        snprintf(magnetic, sizeof(magnetic), "%.1f / %.1f / %.1f uT",
                 sensor.magnetic_x_ut, sensor.magnetic_y_ut, sensor.magnetic_z_ut);
    }
    snprintf(text, sizeof(text),
             "TEMP   %s\nTEMP2  %s\nPRESS  %s\nHUM    %s\nLIGHT  %s\nHEAD   %s\nMAG    %s",
             temp, temp2, pressure, humidity, lux, heading, magnetic);
    setLabel(s_lbl_sensors, s_shown_sensors, sizeof(s_shown_sensors), text);
}

void buildBi4umdSensorsContent()
{
    lv_obj_t *content = prepareContent();
    lv_obj_t *heading = makeLabel(content, &s_font_aprs_16, kColorAccent);
    lv_obj_set_pos(heading, 54, 8);
    lv_label_set_text(heading, menuText("SENSORS", "传感器"));

    lv_obj_t *back = lv_button_create(content);
    lv_obj_set_pos(back, 8, 4);
    lv_obj_set_size(back, 40, 36);
    lv_obj_set_style_radius(back, 6, 0);
    lv_obj_add_event_cb(back, bi4umdShowSettingsPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *back_label = makeLabel(back, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);

    lv_obj_t *home = lv_button_create(content);
    lv_obj_set_pos(home, kWidth - 48, 4);
    lv_obj_set_size(home, 40, 36);
    lv_obj_set_style_radius(home, 6, 0);
    lv_obj_add_event_cb(home, bi4umdShowRadioPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *home_label = makeLabel(home, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(home_label, LV_SYMBOL_HOME);
    lv_obj_center(home_label);

    s_lbl_sensors = makeLabel(content, &lv_font_montserrat_16, kColorCallIdle);
    lv_obj_set_pos(s_lbl_sensors, 12, 48);
    lv_obj_set_width(s_lbl_sensors, kWidth - 24);
    lv_obj_set_style_text_line_space(s_lbl_sensors, 7, 0);
    s_shown_sensors[0] = '\0';
    refreshBi4umdSensors();
}

void refreshBi4umdI2cScan()
{
    if (s_lbl_i2c_scan == nullptr) return;
    I2CDiscoveredDevice devices[32] = {};
    uint32_t revision = 0u;
    const size_t count = I2C_DEVICE_DISCOVERY_GetSnapshot(
        devices, sizeof(devices) / sizeof(devices[0]), &revision);
    if (revision == s_i2c_scan_revision) return;
    s_i2c_scan_revision = revision;

    char text[sizeof(s_shown_i2c_scan)] = {};
    int used = snprintf(text, sizeof(text),
                        "RAW 00-FF / 7-bit 00-7F\nFound %u device(s)\n7b   W/R     MODEL",
                        static_cast<unsigned>(count));
    const size_t shown = count < (sizeof(devices) / sizeof(devices[0]))
                             ? count : (sizeof(devices) / sizeof(devices[0]));
    for (size_t i = 0u; i < shown && used > 0 &&
                        static_cast<size_t>(used) < sizeof(text); ++i) {
        const I2CDiscoveredDevice &device = devices[i];
        const int added = device.identity_valid
            ? snprintf(text + used, sizeof(text) - static_cast<size_t>(used),
                       "\n%02X   %02X/%02X   %s ID=%02X",
                       device.address_7bit, device.write_address_8bit,
                       device.read_address_8bit,
                       I2C_DEVICE_DISCOVERY_ModelName(device.model),
                       device.identity)
            : snprintf(text + used, sizeof(text) - static_cast<size_t>(used),
                       "\n%02X   %02X/%02X   %s",
                       device.address_7bit, device.write_address_8bit,
                       device.read_address_8bit,
                       I2C_DEVICE_DISCOVERY_ModelName(device.model));
        if (added < 0) break;
        used += added;
    }
    setLabel(s_lbl_i2c_scan, s_shown_i2c_scan,
             sizeof(s_shown_i2c_scan), text);
}

void buildBi4umdI2cScanContent()
{
    lv_obj_t *content = prepareContent();

    lv_obj_t *back = lv_button_create(content);
    lv_obj_set_pos(back, 8, 4);
    lv_obj_set_size(back, 40, 36);
    lv_obj_set_style_radius(back, 6, 0);
    lv_obj_add_event_cb(back, bi4umdShowSettingsPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *back_label = makeLabel(back, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);

    lv_obj_t *heading = makeLabel(content, &lv_font_montserrat_16, kColorAccent);
    lv_obj_set_pos(heading, 54, 13);
    lv_label_set_text(heading, "I2C DEVICES");

    lv_obj_t *scan = lv_button_create(content);
    lv_obj_set_pos(scan, kWidth - 72, 4);
    lv_obj_set_size(scan, 64, 36);
    lv_obj_set_style_radius(scan, 6, 0);
    lv_obj_add_event_cb(scan, bi4umdRunI2cScan, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *scan_label = makeLabel(scan, &lv_font_montserrat_14, kColorCallIdle);
    lv_label_set_text(scan_label, "SCAN");
    lv_obj_center(scan_label);

    lv_obj_t *list = lv_obj_create(content);
    lv_obj_set_pos(list, 6, 44);
    lv_obj_set_size(list, kWidth - 12, kContentHeight - 50);
    lv_obj_set_style_bg_color(list, lv_color_hex(0x09151C), 0);
    lv_obj_set_style_border_color(list, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_pad_all(list, 5, 0);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    s_lbl_i2c_scan = makeLabel(list, &lv_font_montserrat_14, kColorCallIdle);
    lv_obj_set_width(s_lbl_i2c_scan, kWidth - 28);
    lv_obj_set_style_text_line_space(s_lbl_i2c_scan, 4, 0);
    s_shown_i2c_scan[0] = '\0';
    s_i2c_scan_revision = UINT32_MAX;
    refreshBi4umdI2cScan();
}
#endif

#if NRL_DISPLAY_BUS_RGB
void touchRead(lv_indev_t * /*indev*/, lv_indev_data_t *data)
{
    if (s_touch == nullptr || data == nullptr) {
        return;
    }

    uint16_t x = 0;
    uint16_t y = 0;
    uint16_t strength = 0;
    uint8_t count = 0;
    esp_lcd_touch_read_data(s_touch);
    const bool pressed = esp_lcd_touch_get_coordinates(s_touch, &x, &y, &strength, &count, 1);
    if (pressed && count > 0) {
        data->point.x = static_cast<int16_t>(x);
        data->point.y = static_cast<int16_t>(y);
        data->state = LV_INDEV_STATE_PRESSED;
    } else {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

bool initTouch()
{
    i2c_master_bus_handle_t i2c_bus = nullptr;
    if (!I2C_MasterGetBus(&i2c_bus)) {
        ESP_LOGW(TAG, "[LCD] touch I2C unavailable");
        return false;
    }

    esp_lcd_touch_config_t touch_cfg = {};
    touch_cfg.x_max = kWidth;
    touch_cfg.y_max = kHeight;
    touch_cfg.rst_gpio_num = GPIO_NUM_NC;
    touch_cfg.int_gpio_num = GPIO_NUM_NC;
    touch_cfg.levels.reset = 0;
    touch_cfg.levels.interrupt = 0;

    esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT1151_CONFIG();
    io_cfg.scl_speed_hz = 400000;
    io_cfg.transaction_timeout_ms = 100;
    if (esp_lcd_new_panel_io_i2c(i2c_bus, &io_cfg, &s_touch_io) != ESP_OK) {
        ESP_LOGW(TAG, "[LCD] touch IO init failed");
        return false;
    }
    if (esp_lcd_touch_new_i2c_gt1151(s_touch_io, &touch_cfg, &s_touch) != ESP_OK) {
        ESP_LOGW(TAG, "[LCD] GT1151 init failed");
        esp_lcd_panel_io_del(s_touch_io);
        s_touch_io = nullptr;
        return false;
    }

    s_touch_indev = lv_indev_create();
    if (s_touch_indev == nullptr) {
        ESP_LOGW(TAG, "[LCD] touch LVGL indev init failed");
        return false;
    }
    lv_indev_set_type(s_touch_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(s_touch_indev, s_disp);
    lv_indev_set_read_cb(s_touch_indev, touchRead);
    ESP_LOGI(TAG, "[LCD] GT1151 touch ready");
    return true;
}

void adjustTouchVolume(const int delta)
{
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg == nullptr) {
        return;
    }
    int volume = static_cast<int>(cfg->line_out_volume) + delta;
    if (volume < 0) {
        volume = 0;
    } else if (volume > 255) {
        volume = 255;
    }
    if (volume == static_cast<int>(cfg->line_out_volume)) {
        return;
    }
    EXTERNAL_RADIO_SetLineOutVolume(static_cast<uint8_t>(volume), true);
    refreshVolume();
}

void onTouchButton(lv_event_t *event)
{
    const intptr_t id = reinterpret_cast<intptr_t>(lv_event_get_user_data(event));
    if (id < 0) {
        adjustTouchVolume(-3);
    } else if (id > 0) {
        adjustTouchVolume(3);
    } else {
        ESP_LOGI(TAG, "[LCD] config touch action");
    }
}
#endif

//============================ ADC battery sense ==============================
// (moved above the display gate so headless boards with NRL_HAS_BATTERY_ADC
// share the same implementation)

//================================ UI build ===================================

lv_obj_t *makeBar(lv_obj_t *parent, int y, int height)
{
    lv_obj_t *bar = lv_obj_create(parent);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, kWidth, height);
    lv_obj_set_pos(bar, 0, y);
    lv_obj_set_style_bg_color(bar, lv_color_hex(kColorBar), 0);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
    return bar;
}

lv_obj_t *makeLabel(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_letter_space(label, 0, 0);
    return label;
}

void resetCenterWidgets()
{
    s_lbl_caption = nullptr;
    s_lbl_callsign = nullptr;
    s_lbl_ssid = nullptr;
    s_lbl_time = nullptr;
    s_lbl_hint = nullptr;
    s_lbl_ota = nullptr;
    s_bar_ota = nullptr;
    s_shown_callsign[0] = '\0';
    s_shown_ssid[0] = '\0';
    s_shown_time[0] = '\0';
    s_shown_ota[0] = '\0';
    s_shown_state = -1;
    s_shown_caption[0] = '\0';
    s_shown_caption_color = UINT32_MAX;
    s_shown_call_color = UINT32_MAX;
    s_shown_media = false;
    s_lbl_signaling = nullptr;
    s_shown_signaling[0] = '\0';
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // On this board the IP line and the two server-name lines live in the
    // CONTENT area (created by buildHomeContent, not in the bottom bar), so
    // lv_obj_clean(s_content) just destroyed them. Mirror that here: without
    // it the dangling labels are written by refreshers on other pages, and
    // the stale caches suppress the redraw when the home page rebuilds the
    // labels ("---" forever after any menu visit).
    s_lbl_ip = nullptr;
    s_shown_ip[0] = '\0';
    s_lbl_nrl_server = nullptr;
    s_lbl_fmo_server = nullptr;
    s_shown_nrl_server[0] = '\0';
    s_shown_fmo_server[0] = '\0';
#endif
#if NRL_BOARD_IS_BI4UMD_FAMILY
    s_lbl_music_title = nullptr;
    s_lbl_music_artist = nullptr;
    s_lbl_music_state = nullptr;
    s_lbl_music_format = nullptr;
    s_lbl_music_source = nullptr;
    s_list_music = nullptr;
    s_btn_music_play_label = nullptr;
    s_btn_music_repeat_label = nullptr;
    s_lbl_settings_mic = nullptr;
    s_lbl_settings_volume = nullptr;
    s_lbl_sensors = nullptr;
    s_lbl_i2c_scan = nullptr;
    s_shown_sensors[0] = '\0';
    s_sstv_rx_image = nullptr;
    s_sstv_rx_status = nullptr;
    s_sstv_rx_status_cache[0] = '\0';
#endif
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    s_gezipai_sstv_image = nullptr;
    s_gezipai_sstv_status = nullptr;
    s_gezipai_sstv_status_cache[0] = '\0';
#endif
}

void resetHomeWidgets()
{
    resetCenterWidgets();
    s_content = nullptr;
    s_lbl_wifi = nullptr;
    s_lbl_4g = nullptr;
    s_lbl_vol = nullptr;
    s_lbl_batt = nullptr;
    s_lbl_ip = nullptr;
    s_lbl_cpu = nullptr;
    s_lbl_gps = nullptr;
    s_lbl_provision_ip = nullptr;
    s_lbl_provision_ssid = nullptr;
    s_lbl_provision_ble = nullptr;
    s_shown_wifi[0] = '\0';
    s_shown_4g[0] = '\0';
    s_shown_4g_color = 0u;
    s_shown_vol[0] = '\0';
    s_shown_batt[0] = '\0';
    s_shown_ip[0] = '\0';
    s_shown_cpu[0] = '\0';
    s_shown_gps[0] = '\0';
    s_shown_rf_rssi[0] = '\0';
    s_lbl_rf_rssi = nullptr;
    s_shown_rf_cfg[0] = '\0';
    s_lbl_rf_cfg = nullptr;
}

lv_obj_t *prepareScreen()
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_clean(scr);
    resetHomeWidgets();
    lv_obj_set_style_bg_color(scr, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

// Replace only the 240x170 centre area. The top status bar and bottom IP bar
// remain alive and keep updating while the physical-button menu is open.
lv_obj_t *prepareContent()
{
    if (s_content == nullptr) {
        s_content = lv_obj_create(lv_screen_active());
        lv_obj_remove_style_all(s_content);
        lv_obj_set_pos(s_content, 0, kContentY);
        lv_obj_set_size(s_content, kWidth, kContentHeight);
        lv_obj_set_style_bg_color(s_content, lv_color_hex(kColorBg), 0);
        lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, 0);
        lv_obj_remove_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);
#if NRL_BOARD_IS_BI4UMD_FAMILY
        lv_obj_add_flag(s_content, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_content, menuTouchPressed, LV_EVENT_PRESSED, nullptr);
        lv_obj_add_event_cb(s_content, menuTouchReleased, LV_EVENT_RELEASED, nullptr);
#endif
    } else {
        lv_obj_clean(s_content);
    }
    resetCenterWidgets();
    return s_content;
}

#if NRL_BOARD_IS_BI4UMD_FAMILY
struct MenuRowInfo { int y; int item_index; };
constexpr size_t kMaxMenuRows = 12;
MenuRowInfo s_menu_rows[kMaxMenuRows];
size_t s_menu_row_count = 0;
int s_menu_touch_start_y = 0;
bool s_menu_touch_active = false;

void menuTouchPressed(lv_event_t *)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    s_menu_touch_start_y = p.y;
    s_menu_touch_active = true;
}

void menuTouchReleased(lv_event_t *)
{
    if (!s_menu_touch_active) return;
    s_menu_touch_active = false;
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) return;
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    const int delta_y = p.y - s_menu_touch_start_y;
    if (delta_y > 24 || delta_y < -24) {
        const int distance = delta_y > 0 ? delta_y : -delta_y;
        const size_t item_count = menuItemCount();
        int steps = distance / 28;
        if (steps < 1) steps = 1;
        if (item_count > 1u && steps >= static_cast<int>(item_count)) {
            steps = static_cast<int>(item_count - 1u);
        }
        for (int i = 0; i < steps; ++i) {
            Display_MenuNavigate(delta_y > 0 ? 1 : -1);
        }
    } else {
        const int rel_y = p.y - kContentY;
        for (size_t i = 0; i < s_menu_row_count; ++i) {
            if (rel_y >= s_menu_rows[i].y && rel_y < s_menu_rows[i].y + 22) {
                s_menu_index = static_cast<size_t>(s_menu_rows[i].item_index);
                Display_MenuConfirm();
                break;
            }
        }
    }
}

void bi4umdScrollableMenuItemClicked(lv_event_t *event)
{
    s_menu_index = static_cast<size_t>(
        reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
    Display_MenuConfirm();
}

void buildBi4umdScrollableMenu(lv_obj_t *parent, const char *const *items,
                               const size_t item_count)
{
    lv_obj_t *list = lv_obj_create(parent);
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, 0, 0);
    // Fill the content area, stopping just above the UP/DOWN/OK row (y=178).
    lv_obj_set_size(list, kWidth, kContentHeight - 76);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLL_MOMENTUM);
    lv_obj_set_style_bg_color(list, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_width(list, 3, LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_color(list, lv_color_hex(kColorAccent), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);

    lv_obj_t *selected_row = nullptr;
    for (size_t i = 0; i < item_count; ++i) {
        lv_obj_t *row = lv_button_create(list);
        lv_obj_set_pos(row, 4, 2 + static_cast<int>(i) * 28);
        lv_obj_set_size(row, kWidth - 12, 25);
        lv_obj_set_style_radius(row, 4, 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(s_menu_index == i ? 0x17364A : kColorBg), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_outline_width(row, 0, 0);
        lv_obj_set_style_shadow_width(row, 0, 0);
        lv_obj_add_event_cb(row, bi4umdScrollableMenuItemClicked, LV_EVENT_CLICKED,
                            reinterpret_cast<void *>(static_cast<uintptr_t>(i)));

        lv_obj_t *label = makeLabel(row, &s_font_aprs_16,
                                    s_menu_index == i ? kColorCallIdle : kColorSub);
        lv_obj_set_width(label, kWidth - 28);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 5, 0);
        lv_label_set_text(label, items[i]);
        if (s_menu_index == i) selected_row = row;
    }
    lv_obj_update_layout(list);
    if (selected_row != nullptr) lv_obj_scroll_to_view(selected_row, LV_ANIM_OFF);
}
#endif

void menuRow(lv_obj_t *scr, int y, const char *text, bool selected,
             const lv_font_t *override_font = nullptr, int item_index = -1)
{
    lv_obj_t *row = lv_obj_create(scr);
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 4, y);
    lv_obj_set_size(row, kWidth - 8, 22);
    lv_obj_set_style_bg_color(row, lv_color_hex(selected ? 0x17364A : kColorBg), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(row, lv_color_hex(selected ? kColorAccent : kColorBg), 0);
    lv_obj_set_style_border_width(row, selected ? 1 : 0, 0);
    lv_obj_set_style_radius(row, 4, 0);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
#if NRL_BOARD_IS_BI4UMD_FAMILY
    lv_obj_remove_flag(row, LV_OBJ_FLAG_CLICKABLE);
    if (item_index >= 0 && s_menu_row_count < kMaxMenuRows) {
        s_menu_rows[s_menu_row_count].y = y;
        s_menu_rows[s_menu_row_count].item_index = item_index;
        ++s_menu_row_count;
    }
#endif

    const lv_font_t *font = override_font != nullptr
                                ? override_font
                                : menuFont(&lv_font_montserrat_16);
    lv_obj_t *lbl = makeLabel(row, font,
                              selected ? kColorCallIdle : kColorSub);
    lv_obj_set_size(lbl, kWidth - 24,
                    lv_font_get_line_height(font));
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 7, 0);
    char line[64] = {};
    snprintf(line, sizeof(line), "%s%s", selected ? "> " : "  ", text);
    lv_label_set_text(lbl, line);
}

void menuFooter(lv_obj_t *scr, const char *text, uint32_t color = kColorCaption)
{
    lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_16), color);
    lv_obj_set_width(lbl, kWidth - 8);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(lbl, LV_ALIGN_BOTTOM_MID, 0, -3);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
    lv_label_set_text(lbl, text);
}

void setMenuMessage(const char *text, uint32_t duration_ms = 3000u)
{
    snprintf(s_menu_message, sizeof(s_menu_message), "%s", text ? text : "");
    s_menu_message_until_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL) + duration_ms;
}

void menuStatusFooter(lv_obj_t *scr, const char *default_text)
{
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    if (s_menu_message[0] != '\0' && static_cast<int32_t>(s_menu_message_until_ms - now) > 0) {
        menuFooter(scr, s_menu_message, kColorApWarn);
    } else {
        menuFooter(scr, default_text);
    }
}

size_t menuWindowStart(const size_t item_count, const size_t visible_count)
{
    if (item_count <= visible_count || s_menu_index < visible_count) return 0u;
    size_t start = s_menu_index - visible_count + 1u;
    if (start + visible_count > item_count) start = item_count - visible_count;
    return start;
}

void menuScrollBar(lv_obj_t *scr, const size_t item_count,
                   const size_t visible_count, const size_t start)
{
    if (item_count <= visible_count) return;

    constexpr int kTrackHeight = 142;
    lv_obj_t *track = lv_obj_create(scr);
    lv_obj_remove_style_all(track);
    lv_obj_set_pos(track, kWidth - 4, 2);
    lv_obj_set_size(track, 3, kTrackHeight);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x21384A), 0);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(track, 2, 0);
    lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);

    const int thumb_height = static_cast<int>(kTrackHeight * visible_count / item_count);
    const size_t max_start = item_count - visible_count;
    const int thumb_y = static_cast<int>((kTrackHeight - thumb_height) * start / max_start);
    lv_obj_t *thumb = lv_obj_create(track);
    lv_obj_remove_style_all(thumb);
    lv_obj_set_pos(thumb, 0, thumb_y);
    lv_obj_set_size(thumb, 3, thumb_height);
    lv_obj_set_style_bg_color(thumb, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_bg_opa(thumb, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(thumb, 2, 0);
}

void buildMainMenu()
{
    lv_obj_t *scr = prepareContent();
    char mode_item[32] = {};
    char dmr_tg_item[36] = {};
    char dmr_srv_item[44] = {};
    char ptt[32] = {};
    char fmo_item[24] = {};
    char fmo_bcast[28] = {};
    char nrl_codec[32] = {};
    char now_codec[32] = {};
    snprintf(mode_item, sizeof(mode_item), menuText("MODE: %s", "通联模式: %s"),
             COMM_MODE_Name(COMM_MODE_Get()));
    DmrConfig dmr_cfg = {};
    DMR_GetConfig(&dmr_cfg);
    snprintf(dmr_tg_item, sizeof(dmr_tg_item), menuText("DMR TG: %s%lu", "DMR群组: %s%lu"),
             dmr_cfg.private_call ? "P" : "",
             static_cast<unsigned long>(dmr_cfg.tg_id));
    snprintf(dmr_srv_item, sizeof(dmr_srv_item), menuText("DMR SRV: %.14s", "DMR服务器: %.14s"),
             dmr_cfg.host[0] != '\0' ? dmr_cfg.host : "---");
    const uint8_t ptt_mode = ESPNOW_LINK_GetPttMode();
    snprintf(ptt, sizeof(ptt), menuText("PTT: %s", "PTT模式: %s"),
             ptt_mode == 3u ? "DMR" : ptt_mode == 2u ? "FMO" : ptt_mode == 1u ? "ESP-NOW" : "NRL");
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    char f2_ptt[28] = {};
    snprintf(f2_ptt, sizeof(f2_ptt), menuText("F2 PTT: %s", "F2发射: %s"),
             ESPNOW_LINK_GetF2PttTarget() == 1u ? "ESP-NOW" : "FMO");
#endif
    FmoConfig fmo_config = {};
    FMO_GetConfig(&fmo_config);
    snprintf(fmo_item, sizeof(fmo_item), "FMO: %s", fmo_config.enabled ? "ON" : "OFF");
    char fmo_server[44] = {};
    snprintf(fmo_server, sizeof(fmo_server), menuText("FMO SERVER: %.16s", "FMO服务器: %.16s"),
             fmo_config.server.name[0] != '\0' ? fmo_config.server.name : "---");
    FmoStationBroadcastConfig bcast_config = {};
    FMO_STATION_BCAST_GetConfig(&bcast_config);
    snprintf(fmo_bcast, sizeof(fmo_bcast), menuText("FMO BCAST: %s", "FMO广播: %s"),
             bcast_config.enabled ? "ON" : "OFF");
    snprintf(nrl_codec, sizeof(nrl_codec), menuText("NRL CODEC: %s", "NRL编码: %s"),
             NRLAudioBridge_GetVoiceCodec() == 1u ? "OPUS" : "G711");
    snprintf(now_codec, sizeof(now_codec), menuText("NOW CODEC: %s", "NOW编码: %s"),
             ESPNOW_LINK_GetTxCodec() == 1u ? "OPUS" : "G711");
    const char *items[kMainMenuActionCount] = {};
    for (size_t i = 0u; i < kMainMenuActionCount; ++i) {
        switch (kMainMenuActions[i]) {
            case MainMenuAction::Back: items[i] = menuText("< BACK", "< 返回"); break;
            case MainMenuAction::CommMode: items[i] = mode_item; break;
            case MainMenuAction::DmrTg: items[i] = dmr_tg_item; break;
            case MainMenuAction::DmrServers: items[i] = dmr_srv_item; break;
            case MainMenuAction::PttMode: items[i] = ptt; break;
            case MainMenuAction::F2Ptt:
                // Only in the RF board's action list, but the enum value must
                // be handled on every board (-Werror=switch).
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
                items[i] = f2_ptt;
#endif
                break;
            case MainMenuAction::Fmo: items[i] = fmo_item; break;
            case MainMenuAction::FmoServers: items[i] = fmo_server; break;
            case MainMenuAction::FmoBcast: items[i] = fmo_bcast; break;
            case MainMenuAction::NrlCodec: items[i] = nrl_codec; break;
            case MainMenuAction::NowCodec: items[i] = now_codec; break;
            case MainMenuAction::Cw: items[i] = "CW MORSE"; break;
            case MainMenuAction::Signaling:
                items[i] = menuText("SIGNALING", "信令设置");
                break;
            case MainMenuAction::Ota:
                items[i] = menuText("CHECK UPDATE", "检查更新");
                break;
            case MainMenuAction::Aprs: items[i] = "APRS"; break;
            case MainMenuAction::Language:
                items[i] = menuText("LANGUAGE", "语言");
                break;
            case MainMenuAction::About: items[i] = menuText("ABOUT", "关于"); break;
            case MainMenuAction::Map: items[i] = menuText("MAP", "地图"); break;
            case MainMenuAction::Sstv:
#if NRL_BOARD_IS_BI4UMD_FAMILY
                items[i] = "SSTV";
#else
                items[i] = "SSTV RX";
#endif
                break;
        }
    }
    constexpr size_t kItemCount = kMainMenuActionCount;
#if NRL_BOARD_IS_BI4UMD_FAMILY
    buildBi4umdScrollableMenu(scr, items, kItemCount);
#else
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    constexpr size_t kVisibleRows = 6u;
#else
    constexpr size_t kVisibleRows = 7u;
#endif
    const size_t start = menuWindowStart(kItemCount, kVisibleRows);
    const size_t end = (start + kVisibleRows < kItemCount) ? start + kVisibleRows : kItemCount;
    for (size_t i = start; i < end; ++i) {
        menuRow(scr, 1 + static_cast<int>(i - start) * 24, items[i], s_menu_index == i,
                nullptr, static_cast<int>(i));
    }
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G || \
    NRL_BOARD_IS_BI4UMD_FAMILY
    menuScrollBar(scr, kItemCount, kVisibleRows, start);
#endif
#endif
    menuStatusFooter(scr, menuText("VOL+/- SELECT   PTT OK", "音量+/- 选择  PTT确认"));
}

void buildLanguageMenu()
{
    lv_obj_t *scr = prepareContent();
    const char *items[] = {
        menuText("< BACK / LANGUAGE", "< 返回 / 语言"),
        s_menu_chinese ? "> 中文" : "  中文",
        !s_menu_chinese ? "> English" : "  English",
    };
    for (size_t i = 0; i < 3u; ++i) {
        menuRow(scr, 1 + static_cast<int>(i) * 28, items[i], s_menu_index == i,
                i == 1u ? &s_font_aprs_16 : nullptr, static_cast<int>(i));
    }
    menuStatusFooter(scr, menuText("PTT SELECT", "PTT选择"));
}

void buildAboutMenu()
{
    lv_obj_t *scr = prepareContent();
    menuRow(scr, 1, menuText("< BACK", "< 返回"), true, nullptr, 0);

    lv_obj_t *name = makeLabel(scr, &lv_font_montserrat_20, kColorAccent);
    lv_obj_set_width(name, kWidth);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 38);
    lv_label_set_text(name, NRL_FIRMWARE_NAME);

    char version_text[48] = {};
    snprintf(version_text, sizeof(version_text), menuText("VERSION %s", "版本 %s"), NRL_FIRMWARE_VERSION);
    lv_obj_t *version = makeLabel(scr, menuFont(&lv_font_montserrat_20), kColorCallIdle);
    lv_obj_set_width(version, kWidth);
    lv_obj_set_style_text_align(version, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(version, LV_ALIGN_TOP_MID, 0, 72);
    lv_label_set_text(version, version_text);

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // SR-110U module firmware, next to the radio firmware version.
    char rf_version_text[48] = {};
    snprintf(rf_version_text, sizeof(rf_version_text), "RF %s",
             SR110U_GetVersion()[0] != '\0' ? SR110U_GetVersion() : "OFFLINE");
    lv_obj_t *rf_version = makeLabel(scr, &lv_font_montserrat_16, kColorSub);
    lv_obj_set_width(rf_version, kWidth);
    lv_obj_set_style_text_align(rf_version, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(rf_version, LV_ALIGN_TOP_MID, 0, 100);
    lv_label_set_text(rf_version, rf_version_text);
#endif

    // STA MAC, the identity registered/bound on the certificate platform.
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char mac_text[40] = {};
    snprintf(mac_text, sizeof(mac_text), "MAC %02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    lv_obj_t *mac_label = makeLabel(scr, &lv_font_montserrat_16, kColorSub);
    lv_obj_set_width(mac_label, kWidth);
    lv_obj_set_style_text_align(mac_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(mac_label, LV_ALIGN_TOP_MID, 0,
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
                 122);
#else
                 100);
#endif
    lv_label_set_text(mac_label, mac_text);

    lv_obj_t *board = makeLabel(scr, &lv_font_montserrat_16, kColorSub);
    lv_obj_set_width(board, kWidth);
    lv_obj_set_style_text_align(board, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(board, LV_ALIGN_TOP_MID, 0,
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
                 148);
#else
                 122);
#endif
    lv_label_set_text(board, "GEZIPAI");
    menuFooter(scr, menuText("PTT BACK", "PTT返回"));
}

void buildOtaMenu()
{
    lv_obj_t *scr = prepareContent();
    const NrlOtaStatus *ota = otaUiSnapshot();
    if (ota == nullptr) {
        s_menu_index = 0u;
        menuRow(scr, 1, menuText("< BACK / OTA", "< 返回 / OTA"), true, nullptr, 0);
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_16), kColorWeak);
        lv_obj_set_width(lbl, kWidth - 20);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 64);
        lv_label_set_text(lbl, menuText("OTA STATUS UNAVAILABLE", "OTA状态不可用"));
        menuFooter(scr, menuText("PTT BACK", "PTT返回"));
        return;
    }
    if (s_menu_index > ota->release_count) s_menu_index = 0u;
#if NRL_BOARD_IS_BI4UMD_FAMILY
    const bool scroll_releases = !ota->checking && !s_menu_ota_requested &&
                                 !ota->updating && ota->release_count > 0u;
    if (!scroll_releases) {
        menuRow(scr, 1, menuText("< BACK / OTA", "< 返回 / OTA"),
                s_menu_index == 0u, nullptr, 0);
    }
#else
    menuRow(scr, 1, menuText("< BACK / OTA", "< 返回 / OTA"), s_menu_index == 0u, nullptr, 0);
#endif

    if (ota->checking || s_menu_ota_requested) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_20), kColorApWarn);
        lv_obj_set_width(lbl, kWidth);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 64);
        lv_label_set_text(lbl, ota->checking
            ? menuText("CHECKING...", "正在检查...")
            : menuText("CHECK REQUESTED...", "已请求检查..."));
    } else if (ota->updating) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_20), kColorTx);
        lv_obj_set_width(lbl, kWidth);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 54);
        char progress[32] = {};
        if (ota->update_size > 0u) {
            snprintf(progress, sizeof(progress), menuText("INSTALLING %u%%", "正在安装 %u%%"),
                     static_cast<unsigned>(ota->update_percent));
        } else {
            snprintf(progress, sizeof(progress), "%s", menuText("INSTALLING...", "正在安装..."));
        }
        lv_label_set_text(lbl, progress);
        if (ota->update_size > 0u) {
            lv_obj_t *bar = lv_bar_create(scr);
            lv_obj_set_pos(bar, 20, 94);
            lv_obj_set_size(bar, kWidth - 40, 10);
            lv_bar_set_range(bar, 0, 100);
            lv_bar_set_value(bar, ota->update_percent, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(bar, lv_color_hex(kColorTx), LV_PART_INDICATOR);
        }
    } else if (ota->release_count == 0u) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_16), kColorSub);
        lv_obj_set_width(lbl, kWidth - 20);
        lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 58);
        lv_label_set_text(lbl, ota->last_error[0] ? ota->last_error
                                                  : menuText("NO VERSIONS FOUND", "未找到版本"));
    } else {
#if NRL_BOARD_IS_BI4UMD_FAMILY
        char version_lines[NRL_OTA_RELEASE_MAX][48] = {};
        const char *items[NRL_OTA_RELEASE_MAX + 1u] = {};
        items[0] = menuText("< BACK / OTA", "< 返回 / OTA");
        for (size_t i = 0; i < ota->release_count; ++i) {
            snprintf(version_lines[i], sizeof(version_lines[i]), "%.36s%s",
                     ota->releases[i].version,
                     strcmp(ota->releases[i].version, NRL_FIRMWARE_VERSION) == 0
                         ? menuText("  CURRENT", "  当前")
                         : "");
            items[i + 1u] = version_lines[i];
        }
        buildBi4umdScrollableMenu(scr, items, ota->release_count + 1u);
#else
        constexpr size_t kVisibleVersions = 4u;
        size_t selected_release = s_menu_index > 0u ? s_menu_index - 1u : 0u;
        size_t start = 0u;
        if (selected_release >= kVisibleVersions) start = selected_release - kVisibleVersions + 1u;
        if (start + kVisibleVersions > ota->release_count && ota->release_count > kVisibleVersions) {
            start = ota->release_count - kVisibleVersions;
        }
        const size_t end = (start + kVisibleVersions < ota->release_count)
                               ? start + kVisibleVersions
                               : ota->release_count;
        for (size_t i = start; i < end; ++i) {
            char version[48] = {};
            snprintf(version, sizeof(version), "%.36s%s",
                     ota->releases[i].version,
                     strcmp(ota->releases[i].version, NRL_FIRMWARE_VERSION) == 0
                         ? menuText("  CURRENT", "  当前")
                         : "");
            menuRow(scr, 29 + static_cast<int>(i - start) * 27, version,
                    s_menu_index == i + 1u, nullptr, static_cast<int>(i + 1u));
        }
#endif
    }

    if (ota->last_error[0] != '\0' && ota->release_count > 0u) {
        menuFooter(scr, ota->last_error, kColorWeak);
    } else if (s_menu_message[0] != '\0') {
        menuFooter(scr, s_menu_message, kColorApWarn);
    } else if (ota->release_count > 0u) {
        menuFooter(scr, menuText("SELECT VERSION   PTT INSTALL", "选择版本  PTT安装"));
    } else {
        menuFooter(scr, menuText("PTT BACK", "PTT返回"));
    }
}

void buildAprsMenu()
{
    lv_obj_t *scr = prepareContent();
    const char *items[] = {
        menuText("< BACK / APRS", "< 返回 / APRS"),
        menuText("APRS SETTINGS", "APRS设置"),
        menuText("STATION LIST", "电台列表"),
        menuText("GPS LIVE INFO", "GPS实时信息"),
        menuText("SEND BEACON NOW", "立即发送信标"),
    };
    for (size_t i = 0; i < 5u; ++i) {
        menuRow(scr, 1 + static_cast<int>(i) * 28, items[i], s_menu_index == i,
                nullptr, static_cast<int>(i));
    }

    AprsConfig cfg{};
    APRS_SERVICE_GetConfig(&cfg);
    char status[64];
    snprintf(status, sizeof(status), "%s  IS:%s  RX:%lu TX:%lu",
             cfg.enabled ? "ON" : "OFF",
             APRS_SERVICE_IsNetConnected() ? "UP" : "DOWN",
             static_cast<unsigned long>(APRS_SERVICE_GetRxCount()),
             static_cast<unsigned long>(APRS_SERVICE_GetTxCount()));
    menuStatusFooter(scr, status);
}

void buildAprsSettingsMenu()
{
    lv_obj_t *scr = prepareContent();
    AprsConfig cfg{};
    APRS_SERVICE_GetConfig(&cfg);
    constexpr size_t kItemCount = 18u;
#if !NRL_BOARD_IS_BI4UMD_FAMILY
    constexpr size_t kVisibleRows = 5u;
    const size_t start = menuWindowStart(kItemCount, kVisibleRows);
    const size_t end = (start + kVisibleRows < kItemCount) ? start + kVisibleRows : kItemCount;
#endif
    const char *names[] = {
        menuText("MASTER", "总开关"), "APRS-IS", menuText("RF TX", "射频发送"),
        menuText("RF RX", "射频接收"), menuText("AUTO PERIOD", "自动周期"),
        menuText("FIXED POS", "固定位置"), menuText("NRL TX", "NRL网络发送"),
        menuText("NRL RX", "NRL网络接收"), menuText("GW RF>IS", "网关RF>IS"),
        menuText("GW IS>RF", "网关IS>RF"), menuText("GW NRL>IS", "网关NRL>IS"),
        menuText("GW IS>NRL", "网关IS>NRL"), menuText("GW RF>NRL", "网关RF>NRL"),
        menuText("GW NRL>RF", "网关NRL>RF"), menuText("GPS POWER", "GPS电源")};
    const bool values[] = {cfg.enabled, cfg.net_enabled, cfg.rf_tx_enabled,
                           cfg.rf_rx_enabled, cfg.auto_interval,
                           cfg.fixed_beacon_without_gps, cfg.nrl_tx_enabled,
                           cfg.nrl_rx_enabled, cfg.fwd[APRS_FWD_RF_TO_IS],
                           cfg.fwd[APRS_FWD_IS_TO_RF], cfg.fwd[APRS_FWD_NRL_TO_IS],
                           cfg.fwd[APRS_FWD_IS_TO_NRL], cfg.fwd[APRS_FWD_RF_TO_NRL],
                           cfg.fwd[APRS_FWD_NRL_TO_RF], cfg.gps_power_enabled};
#if NRL_BOARD_IS_BI4UMD_FAMILY
    char lines[kItemCount][48] = {};
    const char *items[kItemCount] = {};
    for (size_t item = 0; item < kItemCount; ++item) {
        if (item == 0u) {
            snprintf(lines[item], sizeof(lines[item]), "%s",
                     menuText("< BACK / APRS SET", "< 返回 / APRS设置"));
        } else if (item <= 6u) {
            snprintf(lines[item], sizeof(lines[item]), "%s: %s", names[item - 1u],
                     values[item - 1u] ? menuText("ON", "开") : menuText("OFF", "关"));
        } else if (item == 7u) {
            snprintf(lines[item], sizeof(lines[item]),
                     menuText("PERIOD: %us", "周期: %u秒"),
                     static_cast<unsigned>(cfg.beacon_interval_s));
        } else if (item == 8u) {
            snprintf(lines[item], sizeof(lines[item]), "SSID: %u",
                     static_cast<unsigned>(cfg.ssid));
        } else {
            snprintf(lines[item], sizeof(lines[item]), "%s: %s", names[item - 3u],
                     values[item - 3u] ? menuText("ON", "开") : menuText("OFF", "关"));
        }
        items[item] = lines[item];
    }
    buildBi4umdScrollableMenu(scr, items, kItemCount);
#else
    for (size_t item = start; item < end; ++item) {
        char line[40];
        if (item == 0u) {
            snprintf(line, sizeof(line), "%s", menuText("< BACK / APRS SET", "< 返回 / APRS设置"));
        } else if (item <= 6u) {
            snprintf(line, sizeof(line), "%s: %s", names[item - 1u],
                     values[item - 1u] ? menuText("ON", "开") : menuText("OFF", "关"));
        } else if (item == 7u) {
            snprintf(line, sizeof(line), menuText("PERIOD: %us", "周期: %u秒"),
                     static_cast<unsigned>(cfg.beacon_interval_s));
        } else if (item == 8u) {
            snprintf(line, sizeof(line), "SSID: %u", static_cast<unsigned>(cfg.ssid));
        } else {
            snprintf(line, sizeof(line), "%s: %s", names[item - 3u],
                     values[item - 3u] ? menuText("ON", "开") : menuText("OFF", "关"));
        }
        menuRow(scr, 1 + static_cast<int>(item - start) * 28, line,
                s_menu_index == item, nullptr, static_cast<int>(item));
    }
#endif
    char footer[40];
    snprintf(footer, sizeof(footer), menuText("ITEM %u/%u  PTT TOGGLE/NEXT",
                                              "项目 %u/%u  PTT切换"),
             static_cast<unsigned>(s_menu_index + 1u),
             static_cast<unsigned>(kItemCount));
    menuStatusFooter(scr, footer);
}

// Dedicated APRS station page: BACK row plus the most recent stations heard,
// one compact line per station (callsign, distance, source, age).
void buildAprsListMenu()
{
    lv_obj_t *scr = prepareContent();
    menuRow(scr, 1, menuText("< BACK / STATIONS", "< 返回 / 电台列表"), true, nullptr, 0);

    AprsStationInfo stations[8];
    const size_t count = APRS_SERVICE_GetStations(stations, 8);
    if (!APRS_SERVICE_IsEnabled()) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_14), kColorSub);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 60);
        lv_label_set_text(lbl, menuText("APRS OFF (web/AT+APRS=ON)", "APRS未开启"));
    } else if (count == 0u) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_14), kColorSub);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 60);
        lv_label_set_text(lbl, menuText("NO STATIONS HEARD YET", "尚未收到电台"));
    }
    for (size_t i = 0; i < count; ++i) {
        const AprsStationInfo &s = stations[i];
        char dist[16] = "--";
        if (!isnan(s.distance_km)) {
            snprintf(dist, sizeof(dist), "%.1fkm", static_cast<double>(s.distance_km));
        }
        char age[12];
        if (s.age_s < 60u) snprintf(age, sizeof(age), "%lus", static_cast<unsigned long>(s.age_s));
        else snprintf(age, sizeof(age), "%lum", static_cast<unsigned long>(s.age_s / 60u));
        char line[64];
        // Keep explicit precision bounds here: GCC 16's interprocedural
        // format analysis cannot prove that every APRS field is terminated,
        // even though the service sanitizes them before returning the array.
        snprintf(line, sizeof(line), "%.9s %.15s %.2s %.11s",
                 s.name, dist, s.via_rf ? "RF" : "IS", age);
        menuRow(scr, 25 + static_cast<int>(i) * 22, line, false);
    }
#if !NRL_BOARD_IS_BI4UMD_FAMILY
    // bi4umd draws a touch BACK button over the footer area instead.
    menuFooter(scr, menuText("PTT BACK", "PTT返回"));
#else
    attachSwipeNav(scr);
#endif
}

void gpsInfoLine(lv_obj_t *scr, const int y, const char *text, const uint32_t color)
{
    lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_14), color);
    lv_obj_set_width(lbl, kWidth - 10);
    lv_obj_set_style_text_align(lbl, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 5, y);
    lv_label_set_long_mode(lbl, LV_LABEL_LONG_CLIP);
    lv_label_set_text(lbl, text);
}

void buildGpsInfoMenu()
{
    lv_obj_t *scr = prepareContent();
    menuRow(scr, 1, menuText("< BACK / GPS", "< 返回 / GPS"), true, nullptr, 0);

    AprsGpsInfo gps{};
    APRS_SERVICE_GetGpsInfo(&gps);

    char line[80];
    snprintf(line, sizeof(line), menuText("UART:%s  NMEA:%s", "串口:%s  NMEA:%s"),
             gps.uart_enabled ? menuText("ON", "开") : menuText("OFF", "关"),
             gps.connected ? menuText("OK", "正常") : "--");
    gpsInfoLine(scr, 25, line, gps.connected ? kColorGood : kColorApWarn);

    char sat_used[8] = "--";
    char sat_visible[8] = "--";
    if (gps.satellites >= 0) {
        snprintf(sat_used, sizeof(sat_used), "%d", static_cast<int>(gps.satellites));
    }
    if (gps.visible_satellites >= 0) {
        snprintf(sat_visible, sizeof(sat_visible), "%d",
                 static_cast<int>(gps.visible_satellites));
    }
    char gsv_age[16] = "--";
    if (gps.gsv_age_ms != UINT32_MAX) {
        snprintf(gsv_age, sizeof(gsv_age), "%.1fs",
                 static_cast<double>(gps.gsv_age_ms) / 1000.0);
    }
    snprintf(line, sizeof(line), menuText("FIX:%s Q:%u SAT:%s/%s", "定位:%s 质量:%u 卫星:%s/%s"),
             gps.has_fix ? menuText("YES", "是") : menuText("NO", "否"),
             static_cast<unsigned>(gps.fix_quality), sat_used, sat_visible);
    gpsInfoLine(scr, 43, line, gps.has_fix ? kColorGood : kColorApWarn);

    if (!isnan(gps.hdop)) {
        snprintf(line, sizeof(line), menuText("HDOP:%.1f  GSV:%s", "精度:%.1f  GSV:%s"),
                 static_cast<double>(gps.hdop), gsv_age);
    } else {
        snprintf(line, sizeof(line), menuText("HDOP:--  GSV:%s", "精度:--  GSV:%s"), gsv_age);
    }
    gpsInfoLine(scr, 61, line, kColorSub);

    if (gps.has_fix) {
        snprintf(line, sizeof(line), menuText("LAT: %.6f", "纬度: %.6f"), gps.latitude);
        gpsInfoLine(scr, 79, line, kColorCallIdle);
        snprintf(line, sizeof(line), menuText("LON: %.6f", "经度: %.6f"), gps.longitude);
        gpsInfoLine(scr, 97, line, kColorCallIdle);
    } else {
        gpsInfoLine(scr, 79, menuText("LAT: --", "纬度: --"), kColorWeak);
        gpsInfoLine(scr, 97, menuText("LON: --", "经度: --"), kColorWeak);
    }

    if (gps.has_fix && !isnan(gps.altitude_m)) {
        snprintf(line, sizeof(line), menuText("ALT:%.1fm SPD:%.1fkm/h", "海拔:%.1fm 速度:%.1fkm/h"),
                 gps.altitude_m, static_cast<double>(gps.speed_kmh));
    } else {
        snprintf(line, sizeof(line), "%s", menuText("ALT:-- SPD:--", "海拔:-- 速度:--"));
    }
    gpsInfoLine(scr, 115, line, kColorSub);

    char nmea_age[16] = "--";
    if (gps.age_ms != UINT32_MAX) {
        snprintf(nmea_age, sizeof(nmea_age), "%.1fs",
                 static_cast<double>(gps.age_ms) / 1000.0);
    }
    if (gps.course_valid) {
        snprintf(line, sizeof(line), menuText("CRS:%u AGE:%s SIG:%u", "航向:%u 更新:%s 信号:%u"),
                 static_cast<unsigned>(gps.course_deg), nmea_age,
                 static_cast<unsigned>(gps.satellite_detail_count));
    } else {
        snprintf(line, sizeof(line), menuText("CRS:-- AGE:%s SIG:%u", "航向:-- 更新:%s 信号:%u"),
                 nmea_age, static_cast<unsigned>(gps.satellite_detail_count));
    }
    gpsInfoLine(scr, 133, line, kColorSub);
#if !NRL_BOARD_IS_BI4UMD_FAMILY
    // bi4umd draws a touch BACK button over the footer area instead.
    menuFooter(scr, menuText("PTT BACK", "PTT返回"));
#endif
}

// FMO server favorites: BACK row plus one row per favorite; confirm switches
// the link to that server and enables it. Edited on the web FMO page.
void buildFmoServersMenu()
{
    lv_obj_t *scr = prepareContent();
    const size_t count = FMO_FAV_Count();
    if (s_menu_index > count) s_menu_index = 0u;
    FmoConfig fmo_config = {};
    FMO_GetConfig(&fmo_config);
    char lines[FMO_FAV_MAX][40] = {};
    for (size_t i = 0; i < count; ++i) {
        FmoFavorite fav = {};
        if (!FMO_FAV_Get(i, &fav)) continue;
        const bool current = fav.uid != 0u && fav.uid == fmo_config.server.uid &&
                             strcmp(fav.host, fmo_config.server.host) == 0 &&
                             fav.port == fmo_config.server.port;
        snprintf(lines[i], sizeof(lines[i]), "%.9s %.18s%s",
                 fav.callsign, fav.name,
                 current ? menuText(" *", " *") : "");
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    const char *items[FMO_FAV_MAX + 1u] = {};
    items[0] = menuText("< BACK / FMO SERVER", "< 返回 / FMO服务器");
    for (size_t i = 0; i < count; ++i) {
        items[i + 1u] = lines[i];
    }
    buildBi4umdScrollableMenu(scr, items, count + 1u);
#else
    constexpr size_t kVisibleRows = 5u;
    const size_t start = menuWindowStart(count + 1u, kVisibleRows);
    const size_t end = (start + kVisibleRows < count + 1u) ? start + kVisibleRows : count + 1u;
    for (size_t item = start; item < end; ++item) {
        if (item == 0u) {
            menuRow(scr, 1, menuText("< BACK / FMO SERVER", "< 返回 / FMO服务器"),
                    s_menu_index == 0u, nullptr, 0);
        } else {
            menuRow(scr, 1 + static_cast<int>(item - start) * 28, lines[item - 1u],
                    s_menu_index == item, nullptr, static_cast<int>(item));
        }
    }
#endif
    if (count == 0u) {
        lv_obj_t *lbl = makeLabel(scr, menuFont(&lv_font_montserrat_14), kColorSub);
        lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 60);
        lv_label_set_text(lbl, menuText("NO FAVORITES (ADD IN WEB)", "无收藏（在网页添加）"));
    }
#if !NRL_BOARD_IS_BI4UMD_FAMILY
    menuFooter(scr, menuText("PTT SELECT/BACK", "PTT选择/返回"));
#endif
}

// DMR talkgroup presets (built-in TG91/46001/46025/4601 + custom groups).
void buildDmrTgsMenu()
{
    lv_obj_t *scr = prepareContent();
    DmrTgPreset presets[DMR_TG_PRESET_MAX] = {};
    const size_t count = DMR_GetTgPresets(presets, DMR_TG_PRESET_MAX);
    if (s_menu_index > count) s_menu_index = 0u;
    DmrConfig dmr_cfg = {};
    DMR_GetConfig(&dmr_cfg);
    char lines[DMR_TG_PRESET_MAX][40] = {};
    for (size_t i = 0u; i < count; ++i) {
        const bool current = (presets[i].tg_id == dmr_cfg.tg_id &&
                              presets[i].private_call == dmr_cfg.private_call);
        if (presets[i].name[0] != '\0') {
            snprintf(lines[i], sizeof(lines[i]), "%s%lu %.14s%s",
                     presets[i].private_call ? "PC " : "TG ",
                     static_cast<unsigned long>(presets[i].tg_id),
                     presets[i].name,
                     current ? " *" : "");
        } else {
            snprintf(lines[i], sizeof(lines[i]), "%s%lu%s",
                     presets[i].private_call ? "PC " : "TG ",
                     static_cast<unsigned long>(presets[i].tg_id),
                     current ? " *" : "");
        }
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    const char *items[DMR_TG_PRESET_MAX + 1u] = {};
    items[0] = menuText("< BACK / DMR TG", "< 返回 / DMR群组");
    for (size_t i = 0u; i < count; ++i) {
        items[i + 1u] = lines[i];
    }
    buildBi4umdScrollableMenu(scr, items, count + 1u);
#else
    constexpr size_t kVisibleRows = 5u;
    const size_t start = menuWindowStart(count + 1u, kVisibleRows);
    const size_t end = (start + kVisibleRows < count + 1u) ? start + kVisibleRows : count + 1u;
    for (size_t item = start; item < end; ++item) {
        if (item == 0u) {
            menuRow(scr, 1, menuText("< BACK / DMR TG", "< 返回 / DMR群组"),
                    s_menu_index == 0u, nullptr, 0);
        } else {
            menuRow(scr, 1 + static_cast<int>(item - start) * 28, lines[item - 1u],
                    s_menu_index == item, nullptr, static_cast<int>(item));
        }
    }
    menuFooter(scr, menuText("PTT SELECT/BACK", "PTT选择/返回"));
#endif
}

// DMR server presets (built-in 4602 BM + dmr.nrlptt.com + custom servers).
void buildDmrServersMenu()
{
    lv_obj_t *scr = prepareContent();
    DmrServerPreset presets[DMR_SERVER_PRESET_MAX] = {};
    const size_t count = DMR_GetServerPresets(presets, DMR_SERVER_PRESET_MAX);
    if (s_menu_index > count) s_menu_index = 0u;
    DmrConfig dmr_cfg = {};
    DMR_GetConfig(&dmr_cfg);
    char lines[DMR_SERVER_PRESET_MAX][44] = {};
    for (size_t i = 0u; i < count; ++i) {
        const bool current = (strcasecmp(presets[i].host, dmr_cfg.host) == 0 &&
                              presets[i].port == dmr_cfg.port);
        snprintf(lines[i], sizeof(lines[i]), "%.16s%s",
                 presets[i].name[0] != '\0' ? presets[i].name : presets[i].host,
                 current ? " *" : "");
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    const char *items[DMR_SERVER_PRESET_MAX + 1u] = {};
    items[0] = menuText("< BACK / DMR SRV", "< 返回 / DMR服务器");
    for (size_t i = 0u; i < count; ++i) {
        items[i + 1u] = lines[i];
    }
    buildBi4umdScrollableMenu(scr, items, count + 1u);
#else
    constexpr size_t kVisibleRows = 5u;
    const size_t start = menuWindowStart(count + 1u, kVisibleRows);
    const size_t end = (start + kVisibleRows < count + 1u) ? start + kVisibleRows : count + 1u;
    for (size_t item = start; item < end; ++item) {
        if (item == 0u) {
            menuRow(scr, 1, menuText("< BACK / DMR SRV", "< 返回 / DMR服务器"),
                    s_menu_index == 0u, nullptr, 0);
        } else {
            menuRow(scr, 1 + static_cast<int>(item - start) * 28, lines[item - 1u],
                    s_menu_index == item, nullptr, static_cast<int>(item));
        }
    }
    menuFooter(scr, menuText("PTT SELECT/BACK", "PTT选择/返回"));
#endif
}

bool signalingRouteEnabled(const SignalingConfig &cfg, bool mdc, size_t index)
{
    if (mdc) {
        if (index == 0u) return cfg.mdc_rx_mic;
        if (index == 1u) return cfg.mdc_rx_nrl;
        if (index == 2u) return cfg.mdc_tx_nrl;
        return cfg.mdc_tx_speaker;
    }
    if (index == 0u) return cfg.dtmf_rx_mic;
    if (index == 1u) return cfg.dtmf_rx_nrl;
    if (index == 2u) return cfg.dtmf_tx_nrl;
    return cfg.dtmf_tx_speaker;
}

void buildSignalingMenu()
{
    lv_obj_t *scr = prepareContent();
    const char *items[] = {
        menuText("< BACK / SIGNAL", "< 返回 / 信令"),
        menuText("MDC1200 SETTINGS", "MDC1200设置"),
        menuText("DTMF SETTINGS", "DTMF设置"),
        menuText("CTCSS RX SETTINGS", "CTCSS接收设置")};
    for (size_t i = 0; i < 4u; ++i) menuRow(scr, 1 + static_cast<int>(i) * 28, items[i], s_menu_index == i, nullptr, static_cast<int>(i));
    menuStatusFooter(scr, menuText("VOL+/- SELECT   PTT OK", "音量+/- 选择  PTT确认"));
}

void buildCtcssMenu()
{
    lv_obj_t *scr = prepareContent();
    SignalingConfig cfg{};
    SIGNALING_GetConfig(&cfg);
    menuRow(scr, 1, menuText("< BACK / CTCSS", "< 返回 / CTCSS"), s_menu_index == 0u, nullptr, 0);
    char line[40];
    snprintf(line, sizeof(line), menuText("MIC RX: %s", "麦克风接收: %s"),
             cfg.ctcss_rx_mic ? menuText("ON", "开") : menuText("OFF", "关"));
    menuRow(scr, 35, line, s_menu_index == 1u, nullptr, 1);
    snprintf(line, sizeof(line), menuText("NRL RX: %s", "NRL接收: %s"),
             cfg.ctcss_rx_nrl ? menuText("ON", "开") : menuText("OFF", "关"));
    menuRow(scr, 69, line, s_menu_index == 2u, nullptr, 2);
    menuStatusFooter(scr, menuText("PTT TOGGLE", "PTT切换"));
}

void buildProtocolMenu(bool mdc)
{
    lv_obj_t *scr = prepareContent();
    SignalingConfig cfg{};
    SIGNALING_GetConfig(&cfg);
    menuRow(scr, 1, mdc
        ? menuText("< BACK / MDC1200", "< 返回 / MDC1200")
        : menuText("< BACK / DTMF", "< 返回 / DTMF"), s_menu_index == 0u, nullptr, 0);
    const char *names[] = {
        menuText("MIC RX", "麦克风接收"), menuText("NRL RX", "NRL接收"),
        menuText("NRL TX", "NRL发送"), menuText("SPEAKER TX", "扬声器发送")};
    for (size_t i = 0; i < 4u; ++i) {
        char line[40];
        snprintf(line, sizeof(line), "%s: %s", names[i], signalingRouteEnabled(cfg, mdc, i)
            ? menuText("ON", "开") : menuText("OFF", "关"));
        menuRow(scr, 29 + static_cast<int>(i) * 28, line, s_menu_index == i + 1u,
                nullptr, static_cast<int>(i + 1u));
    }
    char footer[48];
    if (mdc) {
        snprintf(footer, sizeof(footer), menuText("ID:%04X  PTT TOGGLE", "ID:%04X  PTT切换"),
                 static_cast<unsigned>(cfg.mdc_unit_id));
    } else {
        snprintf(footer, sizeof(footer), menuText("ID:%.16s  PTT TOGGLE", "ID:%.16s  PTT切换"), cfg.dtmf_digits);
    }
    menuStatusFooter(scr, footer);
}

#if NRL_BOARD_IS_BI4UMD_FAMILY
// Straight-key touch input: the large key area measures press duration; the
// service classifies dit/dah and gates the sidetone. PRESS_LOST is treated as
// release so a UI rebuild can never leave the tone stuck on.
void cwKeyPressed(lv_event_t *)
{
    s_cw_key_down = true;
    CW_SERVICE_KeyDown();
}
void cwKeyReleased(lv_event_t *)
{
    if (!s_cw_key_down) return;
    s_cw_key_down = false;
    CW_SERVICE_KeyUp();
}
void cwDeleteClicked(lv_event_t *) { CW_SERVICE_Delete(); }
void cwSendClicked(lv_event_t *) { (void)CW_SERVICE_Send(); }
void cwPracticeClicked(lv_event_t *)
{
    CwSnapshot snapshot{};
    CW_SERVICE_GetSnapshot(&snapshot);
    // Cycle OFF -> TX (key the shown letter) -> RX (copy the sounded letter).
    const CwPracticeMode next =
        snapshot.practice_mode == CW_PRACTICE_OFF ? CW_PRACTICE_TX :
        snapshot.practice_mode == CW_PRACTICE_TX ? CW_PRACTICE_RX : CW_PRACTICE_OFF;
    CW_SERVICE_SetPracticeMode(next);
}
void cwReplayClicked(lv_event_t *) { CW_SERVICE_ReplayTarget(); }
// Touch exit for buttonless boards; the PTT long-press exit only works when
// something drives the PTT pin.
void cwExitClicked(lv_event_t *) { Display_CwExit(); }
// Score view: per-letter accuracy grid with charset/adaptive toggles.
bool s_cw_show_score = false;
void cwScoreClicked(lv_event_t *) { s_cw_show_score = true; buildMenuUi(); }
void cwScoreBackClicked(lv_event_t *) { s_cw_show_score = false; buildMenuUi(); }
void cwScoreSetClicked(lv_event_t *)
{
    CwSnapshot cw{};
    CW_SERVICE_GetSnapshot(&cw);
    const CwCharset next =
        cw.charset == CW_CHARSET_KOCH ? CW_CHARSET_LETTERS :
        cw.charset == CW_CHARSET_LETTERS ? CW_CHARSET_DIGITS :
        cw.charset == CW_CHARSET_DIGITS ? CW_CHARSET_CUSTOM : CW_CHARSET_KOCH;
    CW_SERVICE_SetCharset(next, nullptr);
    buildMenuUi();
}
void cwScoreAdaptClicked(lv_event_t *)
{
    CwSnapshot cw{};
    CW_SERVICE_GetSnapshot(&cw);
    CW_SERVICE_SetAdaptiveWpm(!cw.adaptive_wpm);
    buildMenuUi();
}

// Per-letter accuracy grid: cell color encodes copy accuracy (green >=90%,
// amber >=70%, red below, dim = untried); charset and adaptive-speed toggles.
void buildCwScoreView(lv_obj_t *scr, const CwSnapshot &cw)
{
    static const char *const kSetNames[] = {"KOCH", "LET", "DIG", "CUST"};
    const uint8_t charset = cw.charset <= CW_CHARSET_CUSTOM ? cw.charset : 0u;
    char line[96];
    lv_obj_t *title = makeLabel(scr, &lv_font_montserrat_16, kColorAccent);
    lv_obj_set_width(title, kWidth - 8);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(title, 4, 2);
    snprintf(line, sizeof(line), "CW %s  WPM %u%s", kSetNames[charset],
             static_cast<unsigned>(cw.wpm), cw.adaptive_wpm ? "(A)" : "");
    lv_label_set_text(title, line);

    auto mini = [scr](int x, const char *text, lv_event_cb_t cb) {
        lv_obj_t *button = lv_button_create(scr);
        lv_obj_set_pos(button, x, 30);
        lv_obj_set_size(button, 72, 28);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, menuFont(&lv_font_montserrat_14), kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    char set_label[16];
    char adapt_label[16];
    snprintf(set_label, sizeof(set_label), "SET:%s", kSetNames[charset]);
    snprintf(adapt_label, sizeof(adapt_label), "ADP:%s", cw.adaptive_wpm ? "ON" : "OFF");
    mini(5, set_label, cwScoreSetClicked);
    mini(82, adapt_label, cwScoreAdaptClicked);
    mini(159, menuText("BACK", "返回"), cwScoreBackClicked);

    CwLetterStat stats[36];
    const size_t count = CW_SERVICE_GetLetterStats(stats, 36u);
    uint32_t total_attempts = 0u;
    uint32_t total_correct = 0u;
    for (size_t i = 0u; i < count; ++i) {
        total_attempts += stats[i].attempts;
        total_correct += stats[i].correct;
        uint32_t color = 0x20262E; // untried
        if (stats[i].attempts > 0u) {
            const unsigned acc = (100u * stats[i].correct) / stats[i].attempts;
            color = acc >= 90u ? 0x1E6B34 : acc >= 70u ? 0x8A6D1A : 0x7A2A2A;
        }
        lv_obj_t *cell = makeLabel(scr, &lv_font_montserrat_14, kColorCallIdle);
        lv_obj_set_pos(cell, 7 + static_cast<int>(i % 6u) * 38,
                       66 + static_cast<int>(i / 6u) * 30);
        lv_obj_set_size(cell, 36, 28);
        lv_obj_set_style_radius(cell, 4, 0);
        lv_obj_set_style_bg_color(cell, lv_color_hex(color), 0);
        lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, 0);
        lv_obj_set_style_text_align(cell, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_pad_top(cell, 4, 0);
        char letter[2] = {stats[i].letter, '\0'};
        lv_label_set_text(cell, letter);
    }

    lv_obj_t *foot = makeLabel(scr, &lv_font_montserrat_14, kColorCaption);
    lv_obj_set_width(foot, kWidth - 8);
    lv_obj_set_style_text_align(foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(foot, 4, 250);
    snprintf(line, sizeof(line), "ACC %u%%/%u  TIM %u%%  Lv%u/36",
             total_attempts > 0u ? static_cast<unsigned>(100u * total_correct / total_attempts)
                                 : 100u,
             static_cast<unsigned>(total_attempts),
             static_cast<unsigned>(cw.timing_percent),
             static_cast<unsigned>(cw.koch_unlocked));
    lv_label_set_text(foot, line);
}
#endif

void buildCwMenu()
{
    lv_obj_t *scr = prepareContent();
    CwSnapshot cw{};
    CW_SERVICE_GetSnapshot(&cw);
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_cw_show_score) {
        buildCwScoreView(scr, cw);
        return;
    }
#endif
    char line[128];

    lv_obj_t *title = makeLabel(scr, &lv_font_montserrat_16, kColorAccent);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
#if NRL_BOARD_IS_BI4UMD_FAMILY
    // Buttonless board: the PTT long-press exit is unavailable, so the title
    // row carries a touch EXIT button and the title shrinks to make room.
    lv_obj_t *exit_btn = lv_button_create(scr);
    lv_obj_set_pos(exit_btn, 5, 0);
    lv_obj_set_size(exit_btn, 48, 24);
    lv_obj_set_style_radius(exit_btn, 6, 0);
    lv_obj_set_style_bg_color(exit_btn, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(exit_btn, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_add_event_cb(exit_btn, cwExitClicked, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *exit_label = makeLabel(exit_btn, menuFont(&lv_font_montserrat_14), kColorCallIdle);
    lv_label_set_text(exit_label, menuText("EXIT", "退出"));
    lv_obj_center(exit_label);
    lv_obj_set_width(title, kWidth - 64);
    lv_obj_set_pos(title, 56, 2);
#else
    lv_obj_set_width(title, kWidth - 8);
    lv_obj_set_pos(title, 4, 2);
#endif
    snprintf(line, sizeof(line), "CW  %u WPM", static_cast<unsigned>(cw.wpm));
    lv_label_set_text(title, line);

    lv_obj_t *rx = makeLabel(scr, &lv_font_montserrat_16, kColorCallIdle);
    lv_obj_set_width(rx, kWidth - 12);
    lv_obj_set_pos(rx, 6, 26);
    lv_label_set_long_mode(rx, LV_LABEL_LONG_SCROLL_CIRCULAR);
    snprintf(line, sizeof(line), "RX  %s", cw.rx_letters[0] != '\0' ? cw.rx_letters : "-");
    lv_label_set_text(rx, line);

    lv_obj_t *rx_code = makeLabel(scr, &lv_font_montserrat_14, kColorSub);
    lv_obj_set_width(rx_code, kWidth - 12);
    lv_obj_set_pos(rx_code, 6, 47);
    lv_label_set_long_mode(rx_code, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(rx_code, cw.rx_code[0] != '\0' ? cw.rx_code : ".- / -...");

    lv_obj_t *tx = makeLabel(scr, &lv_font_montserrat_16, kColorCallIdle);
    lv_obj_set_width(tx, kWidth - 12);
    lv_obj_set_pos(tx, 6, 73);
    lv_label_set_long_mode(tx, LV_LABEL_LONG_SCROLL_CIRCULAR);
    snprintf(line, sizeof(line), "TX  %s%s%s", cw.tx_letters,
             cw.current_pattern[0] != '\0' ? " [" : "",
             cw.current_pattern[0] != '\0' ? cw.current_pattern : "");
    if (cw.current_pattern[0] != '\0') strncat(line, "]", sizeof(line) - strlen(line) - 1u);
    lv_label_set_text(tx, line);

    lv_obj_t *tx_code = makeLabel(scr, &lv_font_montserrat_14, kColorSub);
    lv_obj_set_width(tx_code, kWidth - 12);
    lv_obj_set_pos(tx_code, 6, 94);
    lv_label_set_long_mode(tx_code, LV_LABEL_LONG_SCROLL_CIRCULAR);
    snprintf(line, sizeof(line), "%s%s", cw.tx_code, cw.current_pattern);
    lv_label_set_text(tx_code, line[0] != '\0' ? line : "KEY:  . DIT   - DAH");

    lv_obj_t *score = makeLabel(scr, menuFont(&lv_font_montserrat_14),
                                cw.practice_enabled ? kColorGood : kColorCaption);
    lv_obj_set_width(score, kWidth - 8);
    lv_obj_set_style_text_align(score, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(score, 4, 119);
    if (cw.practice_mode == CW_PRACTICE_RX) {
        char feedback[20];
        if (cw.copy_revealed != '\0') {
            snprintf(feedback, sizeof(feedback), "= %c %s", cw.copy_revealed,
                     cw.copy_last_correct ? "OK" : "X");
        } else {
            snprintf(feedback, sizeof(feedback), "%s", menuText("listen...", "听抄..."));
        }
        snprintf(line, sizeof(line), "COPY %u/36 %u%% %s%s",
                 static_cast<unsigned>(cw.koch_unlocked),
                 static_cast<unsigned>(cw.accuracy_percent), feedback,
                 cw.sending ? " TX..." : "");
    } else if (cw.practice_mode == CW_PRACTICE_TX) {
        snprintf(line, sizeof(line), "SEND %c %u%%/%u TIM%u%%%s", cw.practice_target,
                 static_cast<unsigned>(cw.accuracy_percent),
                 static_cast<unsigned>(cw.practice_attempts),
                 static_cast<unsigned>(cw.timing_percent), cw.sending ? " TX..." : "");
    } else {
        snprintf(line, sizeof(line), "TRAIN OFF%s", cw.sending ? "  TX..." : "");
    }
    lv_label_set_text(score, line);

#if NRL_BOARD_IS_BI4UMD_FAMILY
    auto cw_button = [scr](int x, int y, int w, int h, const char *text,
                           lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(scr);
        lv_obj_set_pos(button, x, y);
        lv_obj_set_size(button, w, h);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &lv_font_montserrat_16, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    cw_button(5, 140, 50, 32, "DEL", cwDeleteClicked);
    cw_button(60, 140, 50, 32, "SEND", cwSendClicked);
    if (cw.practice_mode == CW_PRACTICE_RX) {
        cw_button(115, 140, 50, 32, "RPT", cwReplayClicked);
    } else {
        cw_button(115, 140, 50, 32, "SCR", cwScoreClicked);
    }
    cw_button(170, 140, 65, 32,
              cw.practice_mode == CW_PRACTICE_TX ? "TRN TX" :
              cw.practice_mode == CW_PRACTICE_RX ? "TRN RX" : "TRAIN",
              cwPracticeClicked);

    // Straight key: hold for dah, tap for dit. The whole bottom strip is the
    // contact so rhythm keying does not depend on hitting a small button.
    lv_obj_t *key = lv_button_create(scr);
    lv_obj_set_pos(key, 5, 178);
    lv_obj_set_size(key, kWidth - 10, 58);
    lv_obj_set_style_radius(key, 8, 0);
    lv_obj_set_style_bg_color(key, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(key, lv_color_hex(0xB8860B), LV_STATE_PRESSED);
    lv_obj_add_event_cb(key, cwKeyPressed, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(key, cwKeyReleased, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(key, cwKeyReleased, LV_EVENT_PRESS_LOST, nullptr);
    lv_obj_t *key_label = makeLabel(key, menuFont(&lv_font_montserrat_16), kColorCallIdle);
    lv_label_set_text(key_label, menuText("KEY: TAP=DIT HOLD=DAH", "电键: 轻点=DIT 按住=DAH"));
    lv_obj_center(key_label);
#else
    menuFooter(scr, "VOL+=DAH VOL-=DIT  PTT SEND/HOLD EXIT");
#endif
}

#if NRL_BOARD_IS_BI4UMD_FAMILY
// ---- map page ---------------------------------------------------------------
// Slippy-Map viewport fed by MAP_TILES (TF card first, HTTP download
// otherwise): a kMapCols x kMapRows grid of 256 px lv_image widgets inside a
// clipping container. The container itself is the drag target (tiles and
// markers are not clickable, so PRESSING always lands here). Missing tiles
// show the widget's dark placeholder until the worker delivers them.

void layoutMapTiles();
void layoutMapMarkers();
void mapZoomStep(int delta);

bool s_map_pinching = false;
float s_map_pinch_distance = 0.0f;

void clampMapCenter()
{
    const double world = ldexp(256.0, s_map_zoom);
    while (s_map_cx < 0.0) {
        s_map_cx += world;
    }
    while (s_map_cx >= world) {
        s_map_cx -= world;
    }
    if (s_map_cy < 0.0) {
        s_map_cy = 0.0;
    }
    if (s_map_cy > world) {
        s_map_cy = world;
    }
}

void mapSetCenterLonLat(double lon, double lat)
{
    MAP_TILES_LonLatToPixel(lon, lat, s_map_zoom, &s_map_cx, &s_map_cy);
    clampMapCenter();
}

void mapUpdateTitle()
{
    if (s_map_lbl_title == nullptr) {
        return;
    }
    char line[24];
    snprintf(line, sizeof(line), menuText("MAP  z%u", "地图  z%u"),
             static_cast<unsigned>(s_map_zoom));
    lv_label_set_text(s_map_lbl_title, line);
}

// Position every widget from the current center and (re)bind tile sources.
// A widget re-queries its tile while it shows the placeholder, so tiles that
// finish downloading appear without any explicit invalidation.
void layoutMapTiles()
{
    if (s_map_tiles[0] == nullptr) {
        return;
    }
    const double left = s_map_cx - kWidth / 2.0;
    const double top = s_map_cy - kMapViewH / 2.0;
    const int32_t zlimit = 1 << s_map_zoom;
    const int32_t tx0 = static_cast<int32_t>(floor(left / kMapTilePx));
    const int32_t ty0 = static_cast<int32_t>(floor(top / kMapTilePx));
    const int frac_x = static_cast<int>(floor(left - static_cast<double>(tx0) * kMapTilePx));
    const int frac_y = static_cast<int>(floor(top - static_cast<double>(ty0) * kMapTilePx));
    for (int r = 0; r < kMapRows; ++r) {
        for (int c = 0; c < kMapCols; ++c) {
            const int i = r * kMapCols + c;
            lv_obj_set_pos(s_map_tiles[i], c * kMapTilePx - frac_x, r * kMapTilePx - frac_y);
            int32_t tx = (tx0 + c) % zlimit; // longitude wraps around the world
            if (tx < 0) {
                tx += zlimit;
            }
            const int32_t ty = ty0 + r;
            const bool valid = ty >= 0 && ty < zlimit;
            if (valid && s_map_tile_x[i] == tx && s_map_tile_y[i] == ty &&
                s_map_tile_filled[i]) {
                continue; // already showing this tile
            }
            const uint8_t *pixels = valid ? MAP_TILES_Get(s_map_zoom, tx, ty) : nullptr;
            s_map_tile_x[i] = tx;
            s_map_tile_y[i] = ty;
            s_map_tile_filled[i] = pixels != nullptr;
            if (pixels != nullptr) {
                memset(&s_map_dsc[i], 0, sizeof(s_map_dsc[i]));
                s_map_dsc[i].header.magic = LV_IMAGE_HEADER_MAGIC;
                s_map_dsc[i].header.cf = LV_COLOR_FORMAT_RGB565;
                s_map_dsc[i].header.w = kMapTilePx;
                s_map_dsc[i].header.h = kMapTilePx;
                s_map_dsc[i].header.stride = kMapTilePx * 2u;
                s_map_dsc[i].data = pixels;
                s_map_dsc[i].data_size = kMapTilePx * kMapTilePx * 2u;
                lv_image_set_src(s_map_tiles[i], &s_map_dsc[i]);
            } else {
                lv_image_set_src(s_map_tiles[i], nullptr); // dark placeholder
            }
        }
    }
}

void layoutMapMarkers()
{
    if (s_map_markers[0] == nullptr) {
        return;
    }
    // Static: the station struct carries a 220-byte comment, so a snapshot
    // array would eat the UI task's stack. PSRAM: display-task context only.
    NRL_PSRAM_BSS static AprsStationInfo stations[kMapMarkerMax];
    const size_t count = APRS_SERVICE_GetStations(stations, kMapMarkerMax);
    const double left = s_map_cx - kWidth / 2.0;
    const double top = s_map_cy - kMapViewH / 2.0;
    size_t used = 0u;
    for (size_t i = 0u; i < count && used < kMapMarkerMax; ++i) {
        double px = 0.0;
        double py = 0.0;
        MAP_TILES_LonLatToPixel(stations[i].lon, stations[i].lat, s_map_zoom, &px, &py);
        const int sx = static_cast<int>(px - left);
        const int sy = static_cast<int>(py - top);
        // Skip stations outside the viewport (the label sticks out right/up).
        if (sx < -48 || sx >= kWidth + 8 || sy < -12 || sy >= kMapViewH + 8) {
            continue;
        }
        lv_obj_set_pos(s_map_markers[used], sx - 3, sy - 3);
        lv_obj_set_pos(s_map_marker_labels[used], sx + 6, sy - 8);
        lv_label_set_text(s_map_marker_labels[used], stations[i].name);
        lv_obj_remove_flag(s_map_markers[used], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_map_marker_labels[used], LV_OBJ_FLAG_HIDDEN);
        ++used;
    }
    for (size_t i = used; i < kMapMarkerMax; ++i) {
        lv_obj_add_flag(s_map_markers[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_map_marker_labels[i], LV_OBJ_FLAG_HIDDEN);
    }
}

// Drag panning: the clipping container gets PRESSING on every indev read;
// the vect is the pixel delta since the previous read.
void mapPanEvent(lv_event_t *event)
{
    if (s_bi4umd_touch_count >= 2u) {
        const float dx = static_cast<float>(s_bi4umd_touch_x[1]) - s_bi4umd_touch_x[0];
        const float dy = static_cast<float>(s_bi4umd_touch_y[1]) - s_bi4umd_touch_y[0];
        const float distance = sqrtf(dx * dx + dy * dy);
        if (!s_map_pinching) {
            s_map_pinching = true;
            s_map_pinch_distance = distance;
        } else if (distance > s_map_pinch_distance * 1.25f) {
            mapZoomStep(1);
            s_map_pinch_distance = distance;
        } else if (distance < s_map_pinch_distance * 0.80f) {
            mapZoomStep(-1);
            s_map_pinch_distance = distance;
        }
        return;
    }
    if (s_map_pinching) {
        s_map_pinching = false;
        return;
    }
    lv_indev_t *indev = lv_event_get_indev(event);
    if (indev == nullptr) {
        return;
    }
    lv_point_t vect = {};
    lv_indev_get_vect(indev, &vect);
    if (vect.x == 0 && vect.y == 0) {
        return;
    }
    s_map_cx -= vect.x;
    s_map_cy -= vect.y;
    clampMapCenter();
    layoutMapTiles();
    layoutMapMarkers();
}

void mapZoomStep(int delta)
{
    const int next = static_cast<int>(s_map_zoom) + delta;
    if (next < kMapZoomMin || next > kMapZoomMax) {
        return;
    }
    // Keep the geographic center across the scale change.
    double lon = 0.0;
    double lat = 0.0;
    MAP_TILES_PixelToLonLat(s_map_cx, s_map_cy, s_map_zoom, &lon, &lat);
    s_map_zoom = static_cast<uint8_t>(next);
    mapSetCenterLonLat(lon, lat);
    for (size_t i = 0u; i < sizeof(s_map_tiles) / sizeof(s_map_tiles[0]); ++i) {
        s_map_tile_x[i] = INT32_MIN; // force tile reassignment
        s_map_tile_filled[i] = false;
    }
    layoutMapTiles();
    layoutMapMarkers();
    mapUpdateTitle();
}

void mapZoomInClicked(lv_event_t *) { mapZoomStep(1); }
void mapZoomOutClicked(lv_event_t *) { mapZoomStep(-1); }
// Touch exit for the buttonless board; the actual teardown runs deferred in
// processMenuInput (see s_cw_exit_requested for the same pattern).
void mapExitClicked(lv_event_t *) { s_map_exit_requested = true; }

void refreshMapMenu()
{
    const uint32_t tile_rev = MAP_TILES_Revision();
    const uint32_t station_rev = APRS_SERVICE_GetStationRevision();
    // Re-run layout even when the revision is unchanged: failed/offline tile
    // requests are placed in a cooldown and need a later pass to be queued
    // again after Wi-Fi or TLS has recovered. Filled tiles are skipped by
    // layoutMapTiles(), so this does not reload successful tiles.
    layoutMapTiles();
    if (tile_rev != s_map_tile_rev || station_rev != s_map_station_rev) {
        s_map_tile_rev = tile_rev;
        s_map_station_rev = station_rev;
        layoutMapMarkers();
    }
}

void buildMapMenu()
{
    lv_obj_t *scr = prepareContent();

    // First visit: center on the GPS fix, else the configured APRS default
    // position, else the first heard station, else the world origin.
    if (!s_map_centered) {
        double lat = 0.0;
        double lon = 0.0;
        bool have = APRS_SERVICE_GetOwnPosition(&lat, &lon, nullptr);
        if (!have) {
            // No live fix: the getter already fell back to the configured
            // default; 0/0 means none is configured.
            have = lat != 0.0 || lon != 0.0;
        }
        if (!have) {
            AprsStationInfo first = {};
            if (APRS_SERVICE_GetStations(&first, 1u) > 0u) {
                lat = first.lat;
                lon = first.lon;
                have = true;
            }
        }
        s_map_zoom = kMapZoomDefault;
        mapSetCenterLonLat(lon, lat);
        s_map_centered = true;
    }

    s_map_lbl_title = makeLabel(scr, menuFont(&lv_font_montserrat_16), kColorAccent);
    lv_obj_set_width(s_map_lbl_title, kWidth);
    lv_obj_set_style_text_align(s_map_lbl_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_map_lbl_title, 0, 2);
    mapUpdateTitle();

    s_map_view = lv_obj_create(scr);
    lv_obj_remove_style_all(s_map_view);
    lv_obj_set_pos(s_map_view, 0, kMapViewY);
    lv_obj_set_size(s_map_view, kWidth, kMapViewH);
    lv_obj_set_style_bg_color(s_map_view, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(s_map_view, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_map_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_map_view, LV_OBJ_FLAG_OVERFLOW_VISIBLE); // clip panning tiles
    lv_obj_add_flag(s_map_view, LV_OBJ_FLAG_CLICKABLE); // receives the drag PRESSING
    lv_obj_add_event_cb(s_map_view, mapPanEvent, LV_EVENT_PRESSING, nullptr);

    for (int i = 0; i < kMapCols * kMapRows; ++i) {
        lv_obj_t *img = lv_image_create(s_map_view);
        lv_obj_set_size(img, kMapTilePx, kMapTilePx);
        lv_obj_set_style_bg_color(img, lv_color_hex(0x0B1220), 0);
        lv_obj_set_style_bg_opa(img, LV_OPA_COVER, 0);
        s_map_tiles[i] = img;
        s_map_tile_x[i] = INT32_MIN;
        s_map_tile_filled[i] = false;
    }

    // Own-position reticle at the viewport center.
    lv_obj_t *center_dot = lv_obj_create(s_map_view);
    lv_obj_remove_style_all(center_dot);
    lv_obj_set_size(center_dot, 7, 7);
    lv_obj_set_style_radius(center_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(center_dot, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_bg_opa(center_dot, LV_OPA_COVER, 0);
    lv_obj_set_pos(center_dot, kWidth / 2 - 3, kMapViewH / 2 - 3);

    for (size_t i = 0u; i < kMapMarkerMax; ++i) {
        lv_obj_t *dot = lv_obj_create(s_map_view);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 7, 7);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(kColorTx), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_add_flag(dot, LV_OBJ_FLAG_HIDDEN);
        s_map_markers[i] = dot;

        lv_obj_t *tag = makeLabel(s_map_view, &lv_font_montserrat_14, kColorCallIdle);
        lv_obj_set_style_bg_color(tag, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(tag, LV_OPA_50, 0);
        lv_obj_set_style_pad_all(tag, 1, 0);
        lv_obj_add_flag(tag, LV_OBJ_FLAG_HIDDEN);
        s_map_marker_labels[i] = tag;
    }

    auto zoom_button = [scr](int y, const char *text, lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(scr);
        lv_obj_set_pos(button, kWidth - 41, y);
        lv_obj_set_size(button, 36, 36);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &lv_font_montserrat_16, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    zoom_button(kContentHeight - 120, "+", mapZoomInClicked);
    zoom_button(kContentHeight - 80, "-", mapZoomOutClicked);
    zoom_button(kContentHeight - 40, LV_SYMBOL_LEFT, mapExitClicked);

    layoutMapTiles();
    layoutMapMarkers();
    s_map_tile_rev = MAP_TILES_Revision();
    s_map_station_rev = APRS_SERVICE_GetStationRevision();
}

// ---- SSTV TX page ------------------------------------------------------------

void sstvExitClicked(lv_event_t *) { s_sstv_exit_requested = true; }

void sstvRxSourceClicked(lv_event_t *)
{
    s_sstv_rx_source = s_sstv_rx_source == SSTV_SOURCE_MIC
                           ? SSTV_SOURCE_NRL : SSTV_SOURCE_MIC;
    (void)SSTV_SERVICE_StartRx(s_sstv_rx_source);
    buildMenuUi();
}

void sstvRxClearClicked(lv_event_t *)
{
    (void)SSTV_SERVICE_ClearRxImage();
}

void refreshBi4umdSstvRx()
{
    if (s_sstv_rx_status == nullptr) return;
    SstvSnapshot snap{};
    SSTV_SERVICE_GetSnapshot(&snap);
    if (snap.rx_state == SSTV_RX_DONE &&
        snap.rx_revision != s_sstv_rx_saved_revision) {
        // JPEG encoding and TF writes belong on the display/main task, not in
        // the real-time audio decoder callback. Mark the revision first so a
        // failed write is not retried on every display refresh.
        s_sstv_rx_saved_revision = snap.rx_revision;
        char saved_path[160];
        s_sstv_rx_save_ok = SSTV_SERVICE_SaveRxJpeg(saved_path, sizeof(saved_path));
    }
    char text[80];
    const char *source = snap.rx_source == SSTV_SOURCE_MIC ? "MIC" : "NRL";
    if (SSTV_SERVICE_RxImage() == nullptr) {
        snprintf(text, sizeof(text), "NO RX BUFFER");
    } else if (!snap.rx_active) {
        snprintf(text, sizeof(text), "RX START FAILED");
    } else if (snap.rx_state == SSTV_RX_LINES || snap.rx_state == SSTV_RX_DONE) {
        const char *state = snap.rx_state == SSTV_RX_DONE
                                ? (s_sstv_rx_save_ok ? "SAVED" : "SAVE ERR")
                                : "RX";
        snprintf(text, sizeof(text), "%s %s %s %u/%u Q%u", state, source,
                 snap.rx_mode == SSTV_MODE_ROBOT36 ? "R36" : "M1",
                 static_cast<unsigned>(snap.rx_lines),
                 static_cast<unsigned>(snap.rx_lines_total),
                 static_cast<unsigned>(snap.rx_quality));
    } else {
        snprintf(text, sizeof(text), "%s %s Q%u",
                 snap.rx_state == SSTV_RX_VIS ? "VIS" : "LISTEN", source,
                 static_cast<unsigned>(snap.rx_quality));
    }
    if (strncmp(s_sstv_rx_status_cache, text, sizeof(s_sstv_rx_status_cache)) != 0) {
        snprintf(s_sstv_rx_status_cache, sizeof(s_sstv_rx_status_cache), "%s", text);
        lv_label_set_text(s_sstv_rx_status, text);
    }
    if (snap.rx_revision != s_sstv_rx_revision) {
        s_sstv_rx_revision = snap.rx_revision;
        if (s_sstv_rx_image != nullptr) lv_obj_invalidate(s_sstv_rx_image);
    }
}

void buildBi4umdSstvRxMenu()
{
    lv_obj_t *content = prepareContent();
    const uint16_t *frame = SSTV_SERVICE_RxImage();
    s_sstv_rx_image = lv_image_create(content);
    lv_obj_set_size(s_sstv_rx_image, 320, 256);
    lv_obj_align(s_sstv_rx_image, LV_ALIGN_CENTER, 0, -15);
    lv_image_set_scale(s_sstv_rx_image, 160u);
    lv_obj_set_style_bg_color(s_sstv_rx_image, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(s_sstv_rx_image, LV_OPA_COVER, 0);
    if (frame != nullptr) {
        memset(&s_sstv_rx_dsc, 0, sizeof(s_sstv_rx_dsc));
        s_sstv_rx_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_sstv_rx_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_sstv_rx_dsc.header.w = 320;
        s_sstv_rx_dsc.header.h = 256;
        s_sstv_rx_dsc.header.stride = 320u * 2u;
        s_sstv_rx_dsc.data = reinterpret_cast<const uint8_t *>(frame);
        s_sstv_rx_dsc.data_size = 320u * 256u * 2u;
        lv_image_set_src(s_sstv_rx_image, &s_sstv_rx_dsc);
    }
    lv_obj_t *title = makeLabel(content, &lv_font_montserrat_16, kColorAccent);
    lv_obj_set_pos(title, 58, 2);
    lv_obj_set_width(title, kWidth - 116);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(title, "SSTV RX");
    s_sstv_rx_status = makeLabel(content, &s_font_aprs_16, kColorCaption);
    lv_obj_set_pos(s_sstv_rx_status, 4, 192);
    lv_obj_set_size(s_sstv_rx_status, kWidth - 8, 22);
    lv_obj_set_style_text_align(s_sstv_rx_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(s_sstv_rx_status, lv_color_hex(0x070B11), 0);
    lv_obj_set_style_bg_opa(s_sstv_rx_status, LV_OPA_80, 0);
    s_sstv_rx_revision = UINT32_MAX;
    s_sstv_rx_status_cache[0] = '\0';
    refreshBi4umdSstvRx();

    auto button = [content](int x, int w, const char *text, lv_event_cb_t cb) {
        lv_obj_t *obj = lv_button_create(content);
        lv_obj_set_pos(obj, x, kContentHeight - 36);
        lv_obj_set_size(obj, w, 32);
        lv_obj_set_style_radius(obj, 6, 0);
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(obj, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_add_event_cb(obj, cb, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(obj, &lv_font_montserrat_14, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    button(5, 90, s_sstv_rx_source == SSTV_SOURCE_MIC ? "MIC" : "NRL", sstvRxSourceClicked);
    button(100, 60, "CLR", sstvRxClearClicked);
    button(kWidth - 45, 40, LV_SYMBOL_LEFT, sstvExitClicked);
    attachSwipeNav(content);
}

void sstvScanFiles()
{
    s_sstv_file_count = 0u;
    s_sstv_page = 0u;
    s_sstv_selected = -1;
    if (!STORAGE_SdMounted()) return;
    char dir_path[96];
    if (!SSTV_SERVICE_GetImageDirectory(dir_path, sizeof(dir_path))) return;
    DIR *dir = opendir(dir_path);
    if (dir == nullptr) return;
    struct dirent *entry = nullptr;
    while (s_sstv_file_count < kSstvMaxFiles &&
           (entry = readdir(dir)) != nullptr) {
        const char *name = entry->d_name;
        const size_t len = strlen(name);
        if (len < 5u || len >= kSstvNameLen) continue;
        const char *ext = name + len - 4u;
        const bool jpg = strcasecmp(ext, ".jpg") == 0 ||
                         (len >= 5u && strcasecmp(name + len - 5u, ".jpeg") == 0);
        if (!jpg) continue;
        // FatFS commonly reports DT_UNKNOWN, so d_type cannot reliably tell
        // files from directories on the TF card. Verify the full path instead.
        char file_path[160];
        const int path_len = snprintf(file_path, sizeof(file_path), "%s/%s",
                                      dir_path, name);
        if (path_len < 0 || static_cast<size_t>(path_len) >= sizeof(file_path)) continue;
        struct stat info = {};
        if (stat(file_path, &info) != 0 || !S_ISREG(info.st_mode)) continue;
        snprintf(s_sstv_files[s_sstv_file_count], kSstvNameLen, "%s", name);
        ++s_sstv_file_count;
    }
    closedir(dir);
    // Insertion sort so the picker is deterministic.
    for (size_t i = 1u; i < s_sstv_file_count; ++i) {
        char key[kSstvNameLen];
        snprintf(key, sizeof(key), "%s", s_sstv_files[i]);
        size_t j = i;
        while (j > 0u && strcmp(s_sstv_files[j - 1u], key) > 0) {
            snprintf(s_sstv_files[j], kSstvNameLen, "%s", s_sstv_files[j - 1u]);
            --j;
        }
        snprintf(s_sstv_files[j], kSstvNameLen, "%s", key);
    }
    if (s_sstv_file_count > 0u) s_sstv_selected = 0;
}

void bi4umdOpenSstvPage(const bool receive)
{
    STATUS_IO_SetSoftPtt(false);
    s_menu_active = true;
    s_menu_open_requested = false;
    s_menu_nav_pending = 0;
    s_menu_confirm_pending = 0u;
    s_menu_message[0] = '\0';
    s_menu_page = MenuPage::Sstv;
    s_menu_index = 0u;
    s_bi4umd_sstv_from_settings = true;
    s_sstv_rx_view = receive;
    if (receive) {
        (void)SSTV_SERVICE_StartRx(s_sstv_rx_source);
    } else {
        (void)SSTV_SERVICE_StopRx();
        sstvScanFiles();
    }
    buildMenuUi();
}

void bi4umdOpenSstvRxPage(lv_event_t *) { bi4umdOpenSstvPage(true); }
void bi4umdOpenSstvTxPage(lv_event_t *) { bi4umdOpenSstvPage(false); }

void sstvFileClicked(lv_event_t *event)
{
    s_sstv_selected = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    buildMenuUi();
}

void sstvPageClicked(lv_event_t *event)
{
    const int dir = static_cast<int>(reinterpret_cast<intptr_t>(lv_event_get_user_data(event)));
    const size_t pages = (s_sstv_file_count + kSstvRows - 1u) / kSstvRows;
    if (pages == 0u) return;
    if (dir < 0) {
        s_sstv_page = s_sstv_page == 0u ? pages - 1u : s_sstv_page - 1u;
    } else {
        s_sstv_page = (s_sstv_page + 1u) % pages;
    }
    buildMenuUi();
}

void sstvModeClicked(lv_event_t *)
{
    s_sstv_mode = s_sstv_mode == SSTV_MODE_ROBOT36 ? SSTV_MODE_MARTIN_M1 : SSTV_MODE_ROBOT36;
    buildMenuUi();
}

void sstvSendClicked(lv_event_t *)
{
    SstvSnapshot snap{};
    SSTV_SERVICE_GetSnapshot(&snap);
    if (snap.state == SSTV_STATE_PREPARING || snap.state == SSTV_STATE_SENDING) {
        if (s_sstv_lbl_status != nullptr) {
            lv_label_set_text(s_sstv_lbl_status,
                              SSTV_SERVICE_Stop() ? "STOPPING..." : "STOP FAILED");
        }
        return;
    }
    if (s_sstv_selected < 0 ||
        static_cast<size_t>(s_sstv_selected) >= s_sstv_file_count) {
        // The SD card may have mounted or changed after the page was opened.
        // Rescan here and use the first JPEG so SEND never silently depends on
        // a separate picker tap when an image is already available.
        sstvScanFiles();
        if (s_sstv_file_count == 0u) {
            if (s_sstv_lbl_status != nullptr) {
                lv_label_set_text(s_sstv_lbl_status, "NO JPEG IN /SSTV");
            }
            return;
        }
        s_sstv_selected = 0;
    }
    char directory[96];
    if (!SSTV_SERVICE_GetImageDirectory(directory, sizeof(directory))) {
        if (s_sstv_lbl_status != nullptr) {
            lv_label_set_text(s_sstv_lbl_status, "SSTV DIR ERROR");
        }
        return;
    }
    char path[128];
    snprintf(path, sizeof(path), "%s/%s", directory, s_sstv_files[s_sstv_selected]);
    if (snap.rx_active) {
        (void)SSTV_SERVICE_StopRx();
    }
    if (!SSTV_SERVICE_IsReady()) {
        if (s_sstv_lbl_status != nullptr) {
            lv_label_set_text(s_sstv_lbl_status, "SERVICE NOT READY");
        }
        return;
    }
    // SSTV owns both the speaker and NRL uplink for the duration. Stop any
    // background player first so it cannot retain media-uplink exclusivity or
    // mix music into the modulation waveform.
    if (MUSIC_IsPlaying()) {
        MUSIC_Stop();
    }
    const bool queued = SSTV_SERVICE_SendJpeg(path, s_sstv_mode);
    if (s_sstv_lbl_status != nullptr) {
        lv_label_set_text(s_sstv_lbl_status, queued ? "STARTING..." : "SEND FAILED");
    }
}

void buildSstvMenu()
{
    lv_obj_t *scr = prepareContent();
    SstvSnapshot snap{};
    SSTV_SERVICE_GetSnapshot(&snap);
    const bool busy = snap.state == SSTV_STATE_PREPARING || snap.state == SSTV_STATE_SENDING;

    lv_obj_t *title = makeLabel(scr, menuFont(&lv_font_montserrat_16), kColorAccent);
    lv_obj_set_width(title, kWidth);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(title, 0, 2);
    lv_label_set_text(title, "SSTV TX");

    // JPEG picker: 6 rows, paged; tap selects (highlighted).
    const size_t first = s_sstv_page * kSstvRows;
    for (size_t row = 0u; row < kSstvRows; ++row) {
        const size_t idx = first + row;
        if (idx >= s_sstv_file_count && row != 0u) break;
        lv_obj_t *item = lv_button_create(scr);
        lv_obj_set_pos(item, 5, 30 + static_cast<int>(row) * 27);
        lv_obj_set_size(item, kWidth - 10, 25);
        lv_obj_set_style_radius(item, 4, 0);
        const bool selected = static_cast<int>(idx) == s_sstv_selected;
        lv_obj_set_style_bg_color(item, lv_color_hex(selected ? 0x1D4E63 : 0x10212A), 0);
        lv_obj_set_style_bg_color(item, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        if (idx < s_sstv_file_count) {
            lv_obj_add_event_cb(item, sstvFileClicked, LV_EVENT_CLICKED,
                                reinterpret_cast<void *>(static_cast<intptr_t>(idx)));
        }
        lv_obj_t *label = makeLabel(item, &s_font_aprs_16, kColorCallIdle);
        lv_obj_set_width(label, kWidth - 28);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 6, 0);
        lv_label_set_text(label, idx < s_sstv_file_count ? s_sstv_files[idx]
                          : (!STORAGE_SdMounted() ? menuText("NO SD CARD", "无TF卡")
                                                  : menuText("NO JPEG", "无图片")));
    }

    s_sstv_lbl_status = makeLabel(scr, &s_font_aprs_16, kColorCaption);
    lv_obj_set_width(s_sstv_lbl_status, kWidth - 8);
    lv_label_set_long_mode(s_sstv_lbl_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_sstv_lbl_status, LV_TEXT_ALIGN_CENTER, 0);
    constexpr int kSstvButtonHeight = 32;
    constexpr int kSstvButtonY = kContentHeight - kSstvButtonHeight - 4;
    constexpr int kSstvStatusY = kSstvButtonY - 22;
    lv_obj_set_pos(s_sstv_lbl_status, 4, kSstvStatusY);
    char line[96];
    if (busy) {
        snprintf(line, sizeof(line), "TX %s %u%%",
                 snap.mode == SSTV_MODE_ROBOT36 ? "R36" : "M1",
                 static_cast<unsigned>(snap.progress_percent));
    } else if (snap.state == SSTV_STATE_DONE) {
        snprintf(line, sizeof(line), "%s", menuText("DONE", "发送完成"));
    } else if (snap.state == SSTV_STATE_ERROR) {
        snprintf(line, sizeof(line), "ERR %.24s", snap.error);
    } else {
        snprintf(line, sizeof(line), "%s",
                 s_sstv_selected >= 0 ? s_sstv_files[s_sstv_selected]
                                      : menuText("SELECT FILE", "选择图片"));
    }
    lv_label_set_text(s_sstv_lbl_status, line);

    auto small_button = [scr](int x, int w, const char *text,
                              lv_event_cb_t callback, void *user_data) {
        lv_obj_t *button = lv_button_create(scr);
        lv_obj_set_pos(button, x, kSstvButtonY);
        lv_obj_set_size(button, w, kSstvButtonHeight);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);
        lv_obj_t *label = makeLabel(button, &lv_font_montserrat_14, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
        return button;
    };
    constexpr int kSstvBottomButtonWidth = 42;
    constexpr int kSstvBottomButtonStep = 47;
    small_button(5, kSstvBottomButtonWidth, "<",
                 sstvPageClicked, reinterpret_cast<void *>(static_cast<intptr_t>(-1)));
    small_button(5 + kSstvBottomButtonStep, kSstvBottomButtonWidth, ">",
                 sstvPageClicked, reinterpret_cast<void *>(static_cast<intptr_t>(1)));
    small_button(5 + kSstvBottomButtonStep * 2, kSstvBottomButtonWidth,
                 s_sstv_mode == SSTV_MODE_ROBOT36 ? "R36" : "M1",
                 sstvModeClicked, nullptr);
    s_sstv_btn_send = small_button(5 + kSstvBottomButtonStep * 3,
                                   kSstvBottomButtonWidth,
                                   busy ? "STOP" : "SEND",
                                   sstvSendClicked, nullptr);
    small_button(5 + kSstvBottomButtonStep * 4, kSstvBottomButtonWidth,
                 LV_SYMBOL_LEFT, sstvExitClicked, nullptr);
    if (busy) {
        lv_obj_set_style_bg_color(s_sstv_btn_send, lv_color_hex(0x7A2A2A), 0);
    }
    s_sstv_rev = snap.revision;
    attachSwipeNav(scr);
}
#endif // NRL_BOARD_IS_BI4UMD_FAMILY

#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
void refreshGezipaiSstvRx()
{
    if (s_gezipai_sstv_status == nullptr) return;

    SstvSnapshot snap{};
    SSTV_SERVICE_GetSnapshot(&snap);
    char text[80];
    const char *source = snap.rx_source == SSTV_SOURCE_MIC ? "MIC" : "NRL";
    if (SSTV_SERVICE_RxImage() == nullptr) {
        snprintf(text, sizeof(text), "NO RX BUFFER  PTT EXIT");
    } else if (!snap.rx_active) {
        snprintf(text, sizeof(text), "RX START FAILED  PTT EXIT");
    } else if (snap.rx_state == SSTV_RX_LINES || snap.rx_state == SSTV_RX_DONE) {
        snprintf(text, sizeof(text), "%s %s %s %u/%u Q%u",
                 snap.rx_state == SSTV_RX_DONE ? "DONE" : "RX",
                 source,
                 snap.rx_mode == SSTV_MODE_ROBOT36 ? "R36" : "M1",
                 static_cast<unsigned>(snap.rx_lines),
                 static_cast<unsigned>(snap.rx_lines_total),
                 static_cast<unsigned>(snap.rx_quality));
    } else {
        snprintf(text, sizeof(text), "%s %s Q%u  +SRC -CLR PTT",
                 snap.rx_state == SSTV_RX_VIS ? "VIS" : "LISTEN",
                 source,
                 static_cast<unsigned>(snap.rx_quality));
    }
    if (strncmp(s_gezipai_sstv_status_cache, text,
                sizeof(s_gezipai_sstv_status_cache)) != 0) {
        snprintf(s_gezipai_sstv_status_cache,
                 sizeof(s_gezipai_sstv_status_cache), "%s", text);
        lv_label_set_text(s_gezipai_sstv_status, text);
    }

    if (snap.rx_revision != s_gezipai_sstv_revision) {
        s_gezipai_sstv_revision = snap.rx_revision;
        if (s_gezipai_sstv_image != nullptr) {
            lv_obj_invalidate(s_gezipai_sstv_image);
        }
    }
}

void buildGezipaiSstvRxMenu()
{
    lv_obj_t *content = prepareContent();
    const uint16_t *frame = SSTV_SERVICE_RxImage();

    s_gezipai_sstv_image = lv_image_create(content);
    lv_obj_set_size(s_gezipai_sstv_image, 320, 256);
    lv_obj_align(s_gezipai_sstv_image, LV_ALIGN_CENTER, 0, 0);
    // 160/256 = 0.625: renders the frame at 200x160 and preserves aspect.
    lv_image_set_scale(s_gezipai_sstv_image, 160u);
    lv_obj_set_style_bg_color(s_gezipai_sstv_image, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(s_gezipai_sstv_image, LV_OPA_COVER, 0);
    if (frame != nullptr) {
        memset(&s_gezipai_sstv_dsc, 0, sizeof(s_gezipai_sstv_dsc));
        s_gezipai_sstv_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_gezipai_sstv_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_gezipai_sstv_dsc.header.w = 320;
        s_gezipai_sstv_dsc.header.h = 256;
        s_gezipai_sstv_dsc.header.stride = 320u * 2u;
        s_gezipai_sstv_dsc.data = reinterpret_cast<const uint8_t *>(frame);
        s_gezipai_sstv_dsc.data_size = 320u * 256u * 2u;
        lv_image_set_src(s_gezipai_sstv_image, &s_gezipai_sstv_dsc);
    }

    s_gezipai_sstv_status = makeLabel(content, &lv_font_montserrat_14,
                                      kColorCallIdle);
    lv_obj_set_pos(s_gezipai_sstv_status, 0, kContentHeight - 22);
    lv_obj_set_size(s_gezipai_sstv_status, kWidth, 22);
    lv_obj_set_style_text_align(s_gezipai_sstv_status, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_gezipai_sstv_status, 3, 0);
    lv_obj_set_style_bg_color(s_gezipai_sstv_status, lv_color_hex(0x070B11), 0);
    lv_obj_set_style_bg_opa(s_gezipai_sstv_status, LV_OPA_80, 0);

    s_gezipai_sstv_revision = UINT32_MAX;
    s_gezipai_sstv_status_cache[0] = '\0';
    refreshGezipaiSstvRx();
}
#endif

void buildMenuUi()
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    s_menu_row_count = 0;
#endif
    if (s_menu_page == MenuPage::Language) buildLanguageMenu();
    else if (s_menu_page == MenuPage::About) buildAboutMenu();
    else if (s_menu_page == MenuPage::Ota) buildOtaMenu();
    else if (s_menu_page == MenuPage::Aprs) buildAprsMenu();
    else if (s_menu_page == MenuPage::AprsSettings) buildAprsSettingsMenu();
    else if (s_menu_page == MenuPage::AprsList) buildAprsListMenu();
    else if (s_menu_page == MenuPage::AprsGps) buildGpsInfoMenu();
    else if (s_menu_page == MenuPage::FmoServers) buildFmoServersMenu();
    else if (s_menu_page == MenuPage::DmrTgs) buildDmrTgsMenu();
    else if (s_menu_page == MenuPage::DmrServers) buildDmrServersMenu();
    else if (s_menu_page == MenuPage::Signaling) buildSignalingMenu();
    else if (s_menu_page == MenuPage::Ctcss) buildCtcssMenu();
    else if (s_menu_page == MenuPage::Mdc) buildProtocolMenu(true);
    else if (s_menu_page == MenuPage::Dtmf) buildProtocolMenu(false);
    else if (s_menu_page == MenuPage::Cw) buildCwMenu();
#if NRL_BOARD_IS_BI4UMD_FAMILY
    else if (s_menu_page == MenuPage::Map) buildMapMenu();
    else if (s_menu_page == MenuPage::Sstv) {
        if (s_sstv_rx_view) buildBi4umdSstvRxMenu();
        else buildSstvMenu();
    }
#elif NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    else if (s_menu_page == MenuPage::Sstv) buildGezipaiSstvRxMenu();
#endif
    else buildMainMenu();
#if NRL_BOARD_IS_BI4UMD_FAMILY
    addBi4umdMenuButtons();
#endif
}

#if NRL_DISPLAY_BUS_RGB
lv_obj_t *makePanel(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, w, h);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x0B1220), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x1C2B3D), 0);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_radius(panel, 8, 0);
    lv_obj_set_style_pad_all(panel, 14, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    return panel;
}

lv_obj_t *makeTouchButton(lv_obj_t *parent, int x, int y, int w, int h,
                          const char *text, intptr_t id)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_pos(btn, x, y);
    lv_obj_set_size(btn, w, h);
    lv_obj_set_style_radius(btn, 8, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x142033), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x1D4E63), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(btn, lv_color_hex(0x29445E), 0);
    lv_obj_set_style_border_width(btn, 1, 0);
    lv_obj_add_event_cb(btn, onTouchButton, LV_EVENT_CLICKED, reinterpret_cast<void *>(id));
    if (id != 0) {
        // Hold-to-repeat: LVGL keeps firing LONG_PRESSED_REPEAT while held.
        lv_obj_add_event_cb(btn, onTouchButton, LV_EVENT_LONG_PRESSED_REPEAT, reinterpret_cast<void *>(id));
    }

    lv_obj_t *label = makeLabel(btn, &lv_font_montserrat_20, kColorCallIdle);
    lv_obj_center(label);
    lv_label_set_text(label, text);
    return btn;
}

void buildWideUi()
{
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *top = makeBar(scr, 0, 52);
    lv_obj_set_style_bg_color(top, lv_color_hex(0x0A111B), 0);

    s_lbl_wifi = makeLabel(top, &lv_font_montserrat_20, kColorSub);
    lv_obj_align(s_lbl_wifi, LV_ALIGN_LEFT_MID, 22, 0);
    lv_label_set_text(s_lbl_wifi, "--");

    s_lbl_time = makeLabel(top, &lv_font_montserrat_28, kColorTime);
    lv_obj_center(s_lbl_time);
    lv_label_set_text(s_lbl_time, "--:--:--");

    s_lbl_vol = makeLabel(top, &lv_font_montserrat_20, kColorSub);
    lv_obj_align(s_lbl_vol, LV_ALIGN_RIGHT_MID, -22, 0);
    lv_label_set_text(s_lbl_vol, "--");

    lv_obj_t *accent = lv_obj_create(scr);
    lv_obj_remove_style_all(accent);
    lv_obj_set_pos(accent, 0, 52);
    lv_obj_set_size(accent, kWidth, 2);
    lv_obj_set_style_bg_color(accent, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_bg_opa(accent, LV_OPA_COVER, 0);

    lv_obj_t *left = makePanel(scr, 22, 76, 456, 260);
    s_lbl_caption = makeLabel(left, menuFont(&lv_font_montserrat_20), kColorCaption);
    lv_obj_align(s_lbl_caption, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_label_set_text(s_lbl_caption, menuText("STANDBY", "待机"));

    s_lbl_callsign = makeLabel(left, &lv_font_montserrat_48, kColorCallIdle);
    lv_obj_set_width(s_lbl_callsign, 428);
    lv_obj_set_style_text_align(s_lbl_callsign, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(s_lbl_callsign, LV_ALIGN_TOP_LEFT, 0, 46);
    lv_label_set_text(s_lbl_callsign, "----");

    s_lbl_ssid = makeLabel(left, &lv_font_montserrat_28, kColorSub);
    lv_obj_align(s_lbl_ssid, LV_ALIGN_TOP_LEFT, 2, 118);
    lv_label_set_text(s_lbl_ssid, "SSID -");

    s_lbl_hint = makeLabel(left, &lv_font_montserrat_16, kColorSub);
    lv_obj_set_width(s_lbl_hint, 428);
    lv_obj_align(s_lbl_hint, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_label_set_text(s_lbl_hint, "NRL voice bridge");

    lv_obj_t *right = makePanel(scr, 500, 76, 278, 260);
    lv_obj_t *net_title = makeLabel(right, &lv_font_montserrat_16, kColorCaption);
    lv_obj_align(net_title, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_label_set_text(net_title, "NETWORK");

    s_lbl_ip = makeLabel(right, &lv_font_montserrat_20, kColorIp);
    lv_obj_set_width(s_lbl_ip, 250);
    lv_obj_align(s_lbl_ip, LV_ALIGN_TOP_LEFT, 0, 34);
    lv_label_set_long_mode(s_lbl_ip, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_lbl_ip, "---");

    lv_obj_t *audio_title = makeLabel(right, &lv_font_montserrat_16, kColorCaption);
    lv_obj_align(audio_title, LV_ALIGN_TOP_LEFT, 0, 104);
    lv_label_set_text(audio_title, "POWER");

    s_lbl_batt = makeLabel(right, &lv_font_montserrat_20, kColorSub);
    lv_obj_align(s_lbl_batt, LV_ALIGN_TOP_LEFT, 0, 138);
    lv_label_set_text(s_lbl_batt, "--");

    makeTouchButton(scr, 22, 362, 180, 78, "VOL-", -1);
    makeTouchButton(scr, 222, 362, 356, 78, "CONFIG", 0);
    makeTouchButton(scr, 598, 362, 180, 78, "VOL+", 1);
}
#endif

#if NRL_BOARD_IS_BI4UMD_FAMILY
lv_obj_t *makeBi4umdMusicButton(lv_obj_t *parent, int x, const char *text,
                                lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_pos(button, x, kContentHeight - 52);
    lv_obj_set_size(button, 38, 44);
    lv_obj_set_style_radius(button, 6, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(button, callback, LV_EVENT_LONG_PRESSED_REPEAT, nullptr);
    lv_obj_t *label = makeLabel(button, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    return button;
}

const char *bi4umdMusicBasename(const char *path)
{
    if (path == nullptr || path[0] == '\0') return "--";
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

void bi4umdMusicSelect(lv_event_t *event)
{
    const size_t index = static_cast<size_t>(
        reinterpret_cast<uintptr_t>(lv_event_get_user_data(event)));
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    lv_obj_t *row = static_cast<lv_obj_t *>(lv_event_get_current_target(event));
    const bool double_tap = s_music_tap_index == index &&
                            now - s_music_tap_ms <= 700u;
    if (!double_tap) {
        if (s_music_tap_row != nullptr && s_music_tap_row != row) {
            const int current = PLAYLIST_CurrentIndex();
            lv_obj_set_style_bg_color(
                s_music_tap_row,
                lv_color_hex(static_cast<int>(s_music_tap_index) == current ? 0x14505A : 0x101A24), 0);
        }
        s_music_tap_index = index;
        s_music_tap_ms = now;
        s_music_tap_row = row;
        lv_obj_set_style_bg_color(row, lv_color_hex(0x14505A), 0);
        return;
    }

    s_music_tap_index = SIZE_MAX;
    s_music_tap_ms = 0u;
    s_music_tap_row = nullptr;
    if (PLAYLIST_PlayIndex(index)) {
        rebuildBi4umdMusicList();
        refreshBi4umdMusic();
    }
}

void rebuildBi4umdMusicList()
{
    if (s_list_music == nullptr) return;
    s_music_tap_index = SIZE_MAX;
    s_music_tap_ms = 0u;
    s_music_tap_row = nullptr;
    lv_obj_clean(s_list_music);

    const size_t count = PLAYLIST_Count();
#if NRL_BOARD != NRL_BOARD_BH4TDV_RF
    const int current = PLAYLIST_CurrentIndex();
#endif
    if (count == 0u) {
        lv_obj_t *empty = makeLabel(s_list_music, &s_font_aprs_16, kColorSub);
        lv_obj_center(empty);
        lv_label_set_text(empty, "No music files");
        return;
    }

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    if (s_music_hw_index >= count) s_music_hw_index = count - 1u;
    const int selected = static_cast<int>(s_music_hw_index);
#else
    const int selected = current;
#endif

    const size_t row_count = count < kBi4umdMusicListMaxRows
                                 ? count : kBi4umdMusicListMaxRows;
    size_t start = 0u;
    if (selected >= 0 && count > row_count) {
        start = static_cast<size_t>(selected);
        if (start > row_count / 2u) start -= row_count / 2u;
        else start = 0u;
        if (start + row_count > count) start = count - row_count;
    }

    for (size_t row_index = 0; row_index < row_count; ++row_index) {
        const size_t i = start + row_index;
        const char *path = PLAYLIST_GetPath(i);
        lv_obj_t *row = lv_button_create(s_list_music);
        lv_obj_set_pos(row, 2, static_cast<int>(row_index * 32u));
        lv_obj_set_size(row, kWidth - 28, 29);
        lv_obj_set_style_radius(row, 4, 0);
        lv_obj_set_style_bg_color(row,
                                  lv_color_hex(static_cast<int>(i) == selected ? 0x14505A : 0x101A24), 0);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_add_event_cb(row, bi4umdMusicSelect, LV_EVENT_SHORT_CLICKED,
                            reinterpret_cast<void *>(static_cast<uintptr_t>(i)));

        lv_obj_t *label = makeLabel(row, &s_font_aprs_16,
                                    static_cast<int>(i) == selected ? kColorCallIdle : kColorSub);
        lv_obj_set_size(label, kWidth - 48, lv_font_get_line_height(&s_font_aprs_16));
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_align(label, LV_ALIGN_LEFT_MID, 4, 0);
        lv_label_set_text(label, bi4umdMusicBasename(path));
    }
    if (count > row_count) {
        char text[64] = {};
        snprintf(text, sizeof(text), "Showing %u-%u of %u",
                 static_cast<unsigned>(start + 1u),
                 static_cast<unsigned>(start + row_count),
                 static_cast<unsigned>(count));
        lv_obj_t *more = makeLabel(s_list_music, &lv_font_montserrat_14, kColorSub);
        lv_obj_set_pos(more, 6, static_cast<int>(row_count * 32u + 4u));
        lv_label_set_text(more, text);
    }
}

void refreshBi4umdMusic()
{
    if (s_bi4umd_page != Bi4umdPage::Music || s_lbl_music_title == nullptr) return;

    const bool playing = MUSIC_IsPlaying();
    const char *path = MUSIC_CurrentPath();
    const MediaTrackInfo *track = MUSIC_GetTrackInfo();
    const bool changed = strncmp(s_shown_music_path, path, sizeof(s_shown_music_path)) != 0;
    if (changed || playing != s_shown_music_playing) {
        snprintf(s_shown_music_path, sizeof(s_shown_music_path), "%s", path);
        s_shown_music_playing = playing;

        const char *title = (track != nullptr && track->title[0] != '\0')
                                ? track->title : bi4umdMusicBasename(path);
        lv_label_set_text(s_lbl_music_title, title);
        lv_label_set_text(s_lbl_music_artist,
                          (track != nullptr && track->artist[0] != '\0') ? track->artist : "");
        lv_label_set_text(s_lbl_music_state, playing ? "PLAYING" : "STOPPED");
        lv_obj_set_style_text_color(s_lbl_music_state,
                                    lv_color_hex(playing ? kColorGood : kColorSub), 0);
        if (s_btn_music_play_label != nullptr) {
            lv_label_set_text(s_btn_music_play_label, playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
        }

        char source[96] = {};
        if (bi4umdIsRadioPath(path)) {
            const int favorite = RADIO_FAV_IndexOfUrl(path);
            if (favorite >= 0) {
                (void)RADIO_FAV_Get(static_cast<size_t>(favorite), source, sizeof(source), nullptr, 0u);
            }
            if (source[0] == '\0') snprintf(source, sizeof(source), "Internet radio");
        } else if (path != nullptr && path[0] != '\0') {
            snprintf(source, sizeof(source), "%s", path);
        } else {
            snprintf(source, sizeof(source), "No track selected");
        }
        lv_label_set_text(s_lbl_music_source, source);
        rebuildBi4umdMusicList();
    }

    char format[40] = {};
    uint32_t rate = 0;
    uint8_t bits = 0;
    uint8_t channels = 0;
    if (playing && MUSIC_GetStreamInfo(&rate, &bits, &channels)) {
        snprintf(format, sizeof(format), "%lukHz  %ubit  %uch",
                 static_cast<unsigned long>(rate / 1000u),
                 static_cast<unsigned>(bits), static_cast<unsigned>(channels));
    }
    lv_label_set_text(s_lbl_music_format, format);
    lv_label_set_text(s_btn_music_repeat_label,
                      PLAYLIST_GetRepeatMode() == PLAYLIST_REPEAT_ONE ? "单" : "循");
}

void buildBi4umdMusicContent()
{
    lv_obj_t *content = prepareContent();

    lv_obj_t *brand = makeLabel(content, &lv_font_montserrat_14, kColorSub);
    lv_obj_align(brand, LV_ALIGN_TOP_LEFT, 12, 7);
    const ExternalRadioConfig *config = EXTERNAL_RADIO_GetConfig();
    lv_label_set_text(brand, (config != nullptr && config->callsign[0] != '\0')
                            ? config->callsign : "NOCALL");
    lv_obj_t *heading = makeLabel(content, &lv_font_montserrat_20, kColorAccent);
    lv_obj_align(heading, LV_ALIGN_TOP_LEFT, 12, 25);
    lv_label_set_text(heading, "Music Player");

    s_lbl_music_state = makeLabel(content, &lv_font_montserrat_14, kColorSub);
    lv_obj_align(s_lbl_music_state, LV_ALIGN_TOP_RIGHT, -8, 9);
    lv_label_set_text(s_lbl_music_state, "STOPPED");

    s_lbl_music_title = makeLabel(content, &s_font_music_20, kColorCallIdle);
    lv_obj_set_width(s_lbl_music_title, kWidth - 24);
    lv_label_set_long_mode(s_lbl_music_title, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_music_title, LV_ALIGN_TOP_LEFT, 12, 58);
    lv_label_set_text(s_lbl_music_title, "--");

    s_lbl_music_artist = makeLabel(content, &s_font_aprs_16, kColorSub);
    lv_obj_add_flag(s_lbl_music_artist, LV_OBJ_FLAG_HIDDEN);

    s_lbl_music_format = makeLabel(content, &lv_font_montserrat_14, kColorAccent);
    lv_obj_align(s_lbl_music_format, LV_ALIGN_TOP_LEFT, 12, 86);

    s_lbl_music_source = makeLabel(content, &s_font_aprs_16, kColorCaption);
    lv_obj_set_width(s_lbl_music_source, kWidth - 24);
    lv_obj_set_style_text_align(s_lbl_music_source, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(s_lbl_music_source, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_music_source, LV_ALIGN_TOP_LEFT, 12, 108);

    auto make_upper_button = [content](int x, const char *text, lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(content);
        lv_obj_set_pos(button, x, 136);
        lv_obj_set_size(button, 38, 44);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &lv_font_montserrat_16, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
        return button;
    };
    make_upper_button(31, LV_SYMBOL_PREV, bi4umdMusicPrev);
    lv_obj_t *play = make_upper_button(78, LV_SYMBOL_PLAY, bi4umdMusicToggle);
    s_btn_music_play_label = lv_obj_get_child(play, 0);
    make_upper_button(125, LV_SYMBOL_NEXT, bi4umdMusicNext);
    make_upper_button(172, LV_SYMBOL_REFRESH, bi4umdMusicRefresh);

    makeBi4umdMusicButton(content, 8, LV_SYMBOL_MINUS, bi4umdMusicVolumeDown);
    makeBi4umdMusicButton(content, 55, LV_SYMBOL_PLUS, bi4umdMusicVolumeUp);
    lv_obj_t *repeat = makeBi4umdMusicButton(content, 102, "循", bi4umdMusicRepeat);
    s_btn_music_repeat_label = lv_obj_get_child(repeat, 0);
    lv_obj_set_style_text_font(s_btn_music_repeat_label, &s_font_aprs_16, 0);
    makeBi4umdMusicButton(content, 149, LV_SYMBOL_LIST, bi4umdShowMusicListPage);
    makeBi4umdMusicButton(content, 196, LV_SYMBOL_HOME, bi4umdShowRadioPage);

    s_shown_music_path[0] = '\1';
    refreshBi4umdMusic();
    attachSwipeNav(content);
}

void buildBi4umdMusicListContent()
{
    lv_obj_t *content = prepareContent();

    lv_obj_t *back = lv_button_create(content);
    lv_obj_set_pos(back, 8, 6);
    lv_obj_set_size(back, 40, 40);
    lv_obj_set_style_radius(back, 6, 0);
    lv_obj_add_event_cb(back, bi4umdShowMusicPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *back_label = makeLabel(back, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);

    lv_obj_t *heading = makeLabel(content, &s_font_music_20, kColorAccent);
    lv_obj_align(heading, LV_ALIGN_TOP_LEFT, 50, 10);
    lv_label_set_text(heading, "Music List");

    char count_text[24] = {};
    snprintf(count_text, sizeof(count_text), "%u tracks",
             static_cast<unsigned>(PLAYLIST_Count()));
    lv_obj_t *count = makeLabel(content, &lv_font_montserrat_14, kColorSub);
    lv_obj_align(count, LV_ALIGN_TOP_RIGHT, -8, 13);
    lv_label_set_text(count, count_text);

    s_list_music = lv_obj_create(content);
    lv_obj_set_pos(s_list_music, 8, 44);
    lv_obj_set_size(s_list_music, kWidth - 16, kContentHeight - 52);
    lv_obj_set_style_bg_color(s_list_music, lv_color_hex(0x0B121A), 0);
    lv_obj_set_style_border_color(s_list_music, lv_color_hex(0x1C4B52), 0);
    lv_obj_set_style_border_width(s_list_music, 1, 0);
    lv_obj_set_style_radius(s_list_music, 5, 0);
    lv_obj_set_style_pad_all(s_list_music, 3, 0);
    lv_obj_set_scroll_dir(s_list_music, LV_DIR_VER);
    rebuildBi4umdMusicList();
}

void buildBi4umdSettingsContent()
{
    lv_obj_t *content = prepareContent();

    auto nav_button = [content](int x, int y, int width, const char *text,
                                lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(content);
        lv_obj_set_pos(button, x, y);
        lv_obj_set_size(button, width, 40);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &s_font_aprs_16, kColorCallIdle);
        lv_obj_set_width(label, width - 8);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    nav_button(8, kContentHeight - 48, 72,
               menuText("MAIN MENU", "主菜单"), bi4umdOpenMainMenu);
    nav_button(86, 22, 54, "GPS", bi4umdOpenGpsPage);
    nav_button(146, 22, 86,
               menuText("APRS RX", "APRS接收"), bi4umdOpenAprsListPage);

    lv_obj_t *debug = lv_button_create(content);
    lv_obj_set_pos(debug, 8, 22);
    lv_obj_set_size(debug, 72, 40);
    lv_obj_set_style_radius(debug, 6, 0);
    lv_obj_set_style_bg_color(debug, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(debug, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(debug, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(debug, 1, 0);
    lv_obj_add_event_cb(debug, bi4umdShowDebugPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *debug_label = makeLabel(debug, &s_font_aprs_16, kColorCallIdle);
    lv_label_set_text(debug_label, menuText("DEBUG", "调试"));
    lv_obj_center(debug_label);

    auto sstv_button = [content](int x, const char *text, lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(content);
        lv_obj_set_pos(button, x, 82);
        lv_obj_set_size(button, 108, 40);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_t *label = makeLabel(button, &s_font_aprs_16, kColorCallIdle);
        lv_obj_set_width(label, 100);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };
    sstv_button(8, menuText("SSTV RX", "SSTV接收"), bi4umdOpenSstvRxPage);
    sstv_button(124, menuText("SSTV TX", "SSTV发射"), bi4umdOpenSstvTxPage);
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    nav_button(8, 142, 108, menuText("SENSORS", "传感器"), bi4umdShowSensorsPage);
    nav_button(124, 142, 108, menuText("MAP", "地图"), bi4umdOpenMapPage);
    nav_button(86, kContentHeight - 48, 98, "I2C SCAN", bi4umdShowI2cScanPage);
#else
    nav_button(66, 142, 108, menuText("MAP", "地图"), bi4umdOpenMapPage);
#endif

    lv_obj_t *home = lv_button_create(content);
    lv_obj_set_pos(home, kWidth - 48, kContentHeight - 48);
    lv_obj_set_size(home, 40, 40);
    lv_obj_set_style_radius(home, 6, 0);
    lv_obj_set_style_bg_color(home, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(home, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(home, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(home, 1, 0);
    lv_obj_add_event_cb(home, bi4umdShowRadioPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *home_label = makeLabel(home, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(home_label, LV_SYMBOL_HOME);
    lv_obj_center(home_label);
}

void buildBi4umdDebugContent()
{
    lv_obj_t *content = prepareContent();

    lv_obj_t *back = lv_button_create(content);
    lv_obj_set_pos(back, 8, 22);
    lv_obj_set_size(back, 40, 40);
    lv_obj_set_style_radius(back, 6, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(back, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_add_event_cb(back, bi4umdShowSettingsPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *back_label = makeLabel(back, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);

    auto square_button = [content](int x, int y, const char *text, lv_event_cb_t callback) {
        lv_obj_t *button = lv_button_create(content);
        lv_obj_set_pos(button, x, y);
        lv_obj_set_size(button, 40, 38);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x10212A), 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x087A82), LV_STATE_PRESSED);
        lv_obj_set_style_border_color(button, lv_color_hex(0x1C6B73), 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
        lv_obj_add_event_cb(button, callback, LV_EVENT_LONG_PRESSED_REPEAT, nullptr);
        lv_obj_t *label = makeLabel(button, &lv_font_montserrat_16, kColorCallIdle);
        lv_label_set_text(label, text);
        lv_obj_center(label);
    };

    lv_obj_t *mic_name = makeLabel(content, &s_font_aprs_16, kColorSub);
    lv_obj_set_pos(mic_name, 12, 88);
    lv_label_set_text(mic_name, menuText("MIC", "麦克风"));
    square_button(88, 78, LV_SYMBOL_MINUS, bi4umdSettingsMicDown);
    s_lbl_settings_mic = makeLabel(content, &lv_font_montserrat_16, kColorCallIdle);
    lv_obj_set_width(s_lbl_settings_mic, 44);
    lv_obj_set_style_text_align(s_lbl_settings_mic, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_lbl_settings_mic, 132, 88);
    square_button(184, 78, LV_SYMBOL_PLUS, bi4umdSettingsMicUp);

    lv_obj_t *volume_name = makeLabel(content, &s_font_aprs_16, kColorSub);
    lv_obj_set_pos(volume_name, 12, 142);
    lv_label_set_text(volume_name, menuText("VOLUME", "音量"));
    square_button(88, 132, LV_SYMBOL_MINUS, bi4umdSettingsVolumeDown);
    s_lbl_settings_volume = makeLabel(content, &lv_font_montserrat_16, kColorCallIdle);
    lv_obj_set_width(s_lbl_settings_volume, 44);
    lv_obj_set_style_text_align(s_lbl_settings_volume, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_lbl_settings_volume, 132, 142);
    square_button(184, 132, LV_SYMBOL_PLUS, bi4umdSettingsVolumeUp);

    lv_obj_t *ptt = lv_button_create(content);
    lv_obj_remove_style_all(ptt);
    lv_obj_set_pos(ptt, 60, 194);
    lv_obj_set_size(ptt, 120, 44);
    lv_obj_set_style_radius(ptt, 6, 0);
    lv_obj_set_style_bg_color(ptt, lv_color_hex(0x142033), 0);
    lv_obj_set_style_bg_color(ptt, lv_color_hex(0x8B1E2D), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(ptt, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ptt, lv_color_hex(kColorTx), 0);
    lv_obj_set_style_border_color(ptt, lv_color_hex(0xFF3030), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(ptt, 0, 0);
    lv_obj_set_style_outline_width(ptt, 0, 0);
    lv_obj_set_style_shadow_width(ptt, 0, 0);
    lv_obj_add_event_cb(ptt, bi4umdPttEvent, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(ptt, bi4umdPttEvent, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(ptt, bi4umdPttEvent, LV_EVENT_PRESS_LOST, nullptr);
    lv_obj_t *ptt_label = makeLabel(ptt, &lv_font_montserrat_20, kColorCallIdle);
    lv_label_set_text(ptt_label, "PTT");
    lv_obj_center(ptt_label);

    refreshBi4umdSettingsValues();
}
#endif

#if NRL_BOARD_IS_BI4UMD_FAMILY
// ---------------------------------------------------------------------------
// Swipe navigation across the five touch pages. Linear page order:
//   SSTV TX | SSTV RX | home | APRS station list | Music player
// A left finger swipe always walks right in that row
// (TX->RX->home->APRS->Music), a right swipe walks left
// (Music->APRS->home->RX->TX).
// LVGL delivers LV_EVENT_GESTURE to the pressed widget; GESTURE_BUBBLE on
// every descendant funnels it up to the page root carrying the handler.
// Swipes starting on a scrollable list are consumed by scrolling (LVGL core).
void flagGestureBubble(lv_obj_t *obj)
{
    const uint32_t count = lv_obj_get_child_count(obj);
    for (uint32_t i = 0; i < count; ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, static_cast<int32_t>(i));
        lv_obj_add_flag(child, LV_OBJ_FLAG_GESTURE_BUBBLE);
        // Labels/buttons/images carry the SCROLLABLE flag by default, which
        // makes the indev treat a swipe as a (no-op) scroll and suppress the
        // gesture event entirely. Strip it from those widgets; only real
        // containers (e.g. the SSTV file list) keep touch scrolling.
        if (lv_obj_check_type(child, &lv_label_class) ||
            lv_obj_check_type(child, &lv_button_class) ||
            lv_obj_check_type(child, &lv_image_class)) {
            lv_obj_remove_flag(child, LV_OBJ_FLAG_SCROLLABLE);
        }
        flagGestureBubble(child);
    }
}

// Set by the gesture callback, executed by the next Display_Poll. Rebuilding
// the page tree inside the gesture event (mid indev-processing, finger still
// down) left the indev press state pointing at deleted widgets and wedged
// touch input; deferring the switch avoids that entirely.
// 0 = none, 1 = forward (finger left), -1 = back (finger right).
int s_swipe_nav_pending = 0;

void bi4umdSwipeGesture(lv_event_t *)
{
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    const lv_dir_t dir = lv_indev_get_gesture_dir(indev);
    if (dir == LV_DIR_LEFT) {
        s_swipe_nav_pending = 1;
    } else if (dir == LV_DIR_RIGHT) {
        s_swipe_nav_pending = -1;
    }
}

void processSwipeNav()
{
    if (s_swipe_nav_pending == 0) {
        return;
    }
    const bool forward = s_swipe_nav_pending > 0;
    s_swipe_nav_pending = 0;
    if (!s_menu_active) {
        if (s_bi4umd_page == Bi4umdPage::Radio) {
            if (forward) {
                bi4umdOpenAprsPage(MenuPage::AprsList);
                s_bi4umd_aprs_from_settings = false;
            } else {
                bi4umdOpenSstvPage(true);
                s_bi4umd_sstv_from_settings = false;
            }
        } else if (s_bi4umd_page == Bi4umdPage::Music && !forward) {
            // Rightmost page: a right swipe walks back to the APRS list.
            bi4umdOpenAprsPage(MenuPage::AprsList);
            s_bi4umd_aprs_from_settings = false;
        }
        return;
    }
    if (s_menu_page == MenuPage::AprsList) {
        s_menu_active = false;
        if (!forward) {
            bi4umdShowRadioPage(nullptr);
        } else {
            bi4umdShowMusicPage(nullptr);
        }
        return;
    }
    if (s_menu_page == MenuPage::Sstv) {
        // Linear page order: SSTV TX | SSTV RX | home | APRS | Music. A left
        // finger swipe always walks right in that row, a right swipe walks
        // left.
        if (s_sstv_rx_view && !forward) {
            bi4umdOpenSstvPage(false); // RX -> TX
            s_bi4umd_sstv_from_settings = false;
        } else if (!s_sstv_rx_view && forward) {
            bi4umdOpenSstvPage(true); // TX -> RX
            s_bi4umd_sstv_from_settings = false;
        } else if (s_sstv_rx_view && forward) {
            (void)SSTV_SERVICE_StopRx(); // RX -> home
            s_menu_active = false;
            bi4umdShowRadioPage(nullptr);
        }
    }
}

void attachSwipeNav(lv_obj_t *root)
{
    // LVGL 9.5 gives GESTURE_BUBBLE to every object that has a parent, so by
    // default a gesture bubbles all the way to the SCREEN and any handler on
    // the page root never sees it. Drop the flag on the page root: the swipe
    // then stops bubbling here and lands on our handler.
    lv_obj_remove_flag(root, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(root, bi4umdSwipeGesture, LV_EVENT_GESTURE, nullptr);
    flagGestureBubble(root);
}
#endif

void buildHomeContent()
{
    lv_obj_t *content = prepareContent();

    s_lbl_caption = makeLabel(content, menuFont(&lv_font_montserrat_14), kColorCaption);
    lv_obj_align(s_lbl_caption, LV_ALIGN_TOP_MID, 0, 8);
    lv_label_set_text(s_lbl_caption, menuText("STANDBY", "待机"));

#if NRL_BOARD_IS_BI4UMD_FAMILY
    // BI4UMD: 320px tall, generous spacing with 48px callsign and 28px clock.
    s_lbl_callsign = makeLabel(content, &lv_font_montserrat_48, kColorCallIdle);
    lv_obj_set_width(s_lbl_callsign, kWidth);
    lv_obj_set_style_text_align(s_lbl_callsign, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_callsign, LV_ALIGN_TOP_MID, 0, 24);
    lv_label_set_text(s_lbl_callsign, "----");

    s_lbl_ssid = makeLabel(content, &lv_font_montserrat_20, kColorSub);
    lv_obj_set_width(s_lbl_ssid, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_ssid, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_lbl_ssid, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_ssid, LV_ALIGN_TOP_MID, 0, 74);
    lv_label_set_text(s_lbl_ssid, "SSID -");

    s_lbl_time = makeLabel(content, &lv_font_montserrat_28, kColorTime);
    lv_obj_align(s_lbl_time, LV_ALIGN_TOP_MID, 0, 98);
    lv_label_set_text(s_lbl_time, "--:--:--");

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // The bottom bar now carries the RF channel line, so the IP/call-status
    // readout moves into the content area, right below the clock. The three
    // network rows share one 14 px CJK-capable font on an even 20 px pitch,
    // visually grouped apart from the message rows at the bottom.
    s_lbl_ip = makeLabel(content, &s_font_server_14, kColorIp);
    lv_obj_set_width(s_lbl_ip, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_ip, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_lbl_ip, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_ip, LV_ALIGN_TOP_MID, 0, 134);
    lv_label_set_text(s_lbl_ip, "---");

    // Current NRL / FMO server names; colour marks the link state
    // (green = linked, amber = configured but offline, gray = unconfigured).
    // LONG_DOT, not scroll: an infinitely-scrolling CJK strip re-renders and
    // re-flushes every frame, which was the bulk of core0 load on this page.
    // s_font_aprs_16 carries the GB2312 glyphs (server names are Chinese);
    // the montserrat fonts would render them as boxes.
    s_lbl_nrl_server = makeLabel(content, &s_font_server_14, kColorSub);
    lv_obj_set_width(s_lbl_nrl_server, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_nrl_server, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_lbl_nrl_server, LV_LABEL_LONG_DOT);
    lv_obj_align(s_lbl_nrl_server, LV_ALIGN_TOP_MID, 0, 154);
    lv_label_set_text(s_lbl_nrl_server, "NRL ---");

    s_lbl_fmo_server = makeLabel(content, &s_font_server_14, kColorSub);
    lv_obj_set_width(s_lbl_fmo_server, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_fmo_server, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_lbl_fmo_server, LV_LABEL_LONG_DOT);
    lv_obj_align(s_lbl_fmo_server, LV_ALIGN_TOP_MID, 0, 174);
    lv_label_set_text(s_lbl_fmo_server, "FMO ---");
#endif

    // Keep decoded MDC/DTMF/CTCSS signaling on its own row so it never
    // displaces the APRS monitor. On BH4TDV-RF both message rows use the
    // 16 px-line-height CJK font to fit above the key hint.
    s_lbl_signaling = makeLabel(content,
                                NRL_BOARD == NRL_BOARD_BH4TDV_RF
                                    ? &s_font_server_14 : &s_font_aprs_16,
                                kColorAccent);
    lv_obj_set_width(s_lbl_signaling, kWidth);
    lv_obj_set_style_text_align(s_lbl_signaling, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_signaling, LV_ALIGN_TOP_MID, 0,
                   NRL_BOARD == NRL_BOARD_BH4TDV_RF ? 196 : 136);
    lv_label_set_long_mode(s_lbl_signaling, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(s_lbl_signaling, "");

    s_lbl_ota = makeLabel(content,
                          NRL_BOARD == NRL_BOARD_BH4TDV_RF
                              ? &s_font_server_14 : &s_font_aprs_16,
                          kColorApWarn);
    lv_obj_set_width(s_lbl_ota, kWidth);
    lv_obj_set_style_text_align(s_lbl_ota, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_ota, LV_ALIGN_TOP_MID, 0,
                   NRL_BOARD == NRL_BOARD_BH4TDV_RF ? 212 : 164);
    lv_label_set_long_mode(s_lbl_ota, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(s_lbl_ota, "");
#else
    // Gezipai: 240px tall, compact layout with 40px callsign and 20px clock
    // to fit both a signaling row and an APRS row in the 170px content area.
    s_lbl_callsign = makeLabel(content, &lv_font_montserrat_40, kColorCallIdle);
    lv_obj_set_width(s_lbl_callsign, kWidth);
    lv_obj_set_style_text_align(s_lbl_callsign, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_callsign, LV_ALIGN_TOP_MID, 0, 24);
    lv_label_set_text(s_lbl_callsign, "----");

    s_lbl_ssid = makeLabel(content, &lv_font_montserrat_20, kColorSub);
    lv_obj_set_width(s_lbl_ssid, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_ssid, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_lbl_ssid, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_ssid, LV_ALIGN_TOP_MID, 0, 68);
    lv_label_set_text(s_lbl_ssid, "SSID -");

    s_lbl_time = makeLabel(content, &lv_font_montserrat_20, kColorTime);
    lv_obj_align(s_lbl_time, LV_ALIGN_TOP_MID, 0, 92);
    lv_label_set_text(s_lbl_time, "--:--:--");

    // Decoded MDC/DTMF/CTCSS signaling on its own row (like BI4UMD).
    s_lbl_signaling = makeLabel(content, &s_font_aprs_16, kColorAccent);
    lv_obj_set_width(s_lbl_signaling, kWidth);
    lv_obj_set_style_text_align(s_lbl_signaling, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_signaling, LV_ALIGN_TOP_MID, 0, 118);
    lv_label_set_long_mode(s_lbl_signaling, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(s_lbl_signaling, "");

    s_lbl_ota = makeLabel(content, &s_font_aprs_16, kColorApWarn);
    lv_obj_set_width(s_lbl_ota, kWidth);
    lv_obj_set_style_text_align(s_lbl_ota, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_lbl_ota, LV_ALIGN_TOP_MID, 0, 138);
    lv_label_set_long_mode(s_lbl_ota, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_label_set_text(s_lbl_ota, "");
#endif

    s_bar_ota = lv_bar_create(content);
    lv_obj_set_pos(s_bar_ota, 16, kContentHeight - 9);
    lv_obj_set_size(s_bar_ota, kWidth - 32, 5);
    lv_bar_set_range(s_bar_ota, 0, 100);
    lv_bar_set_value(s_bar_ota, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_bar_ota, lv_color_hex(kColorTx), LV_PART_INDICATOR);
    lv_obj_add_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);

#if NRL_BOARD_IS_BI4UMD_FAMILY
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    lv_obj_t *key_hint = makeLabel(content, &lv_font_montserrat_14, kColorCaption);
    lv_obj_set_width(key_hint, kWidth - 12);
    lv_obj_set_style_text_align(key_hint, LV_TEXT_ALIGN_CENTER, 0);
    // One line only: the default WRAP mode made the longer F2 text two lines
    // tall, and the top line collided with the APRS monitor row above.
    lv_label_set_long_mode(key_hint, LV_LABEL_LONG_CLIP);
    lv_obj_align(key_hint, LV_ALIGN_BOTTOM_MID, 0, -5);
    lv_label_set_text(key_hint, "F2 PTT UP/DN VOL OK MENU F3 SET");
#else
    lv_obj_t *music = lv_button_create(content);
    lv_obj_set_pos(music, 8, kContentHeight - 48);
    lv_obj_set_size(music, 40, 40);
    lv_obj_set_style_radius(music, 6, 0);
    lv_obj_set_style_bg_color(music, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(music, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(music, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(music, 1, 0);
    lv_obj_add_event_cb(music, bi4umdShowMusicPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *music_label = makeLabel(music, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(music_label, LV_SYMBOL_AUDIO);
    lv_obj_center(music_label);

    lv_obj_t *settings = lv_button_create(content);
    lv_obj_set_pos(settings, kWidth - 48, kContentHeight - 48);
    lv_obj_set_size(settings, 40, 40);
    lv_obj_set_style_radius(settings, 6, 0);
    lv_obj_set_style_bg_color(settings, lv_color_hex(0x10212A), 0);
    lv_obj_set_style_bg_color(settings, lv_color_hex(0x087A82), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(settings, lv_color_hex(0x1C6B73), 0);
    lv_obj_set_style_border_width(settings, 1, 0);
    lv_obj_add_event_cb(settings, bi4umdShowSettingsPage, LV_EVENT_CLICKED, nullptr);
    lv_obj_t *settings_label = makeLabel(settings, &lv_font_montserrat_16, kColorCallIdle);
    lv_label_set_text(settings_label, LV_SYMBOL_SETTINGS);
    lv_obj_center(settings_label);

    lv_obj_t *ptt = lv_button_create(content);
    lv_obj_remove_style_all(ptt);
    lv_obj_set_pos(ptt, 60, kContentHeight - 55);
    lv_obj_set_size(ptt, kWidth - 120, 44);
    lv_obj_set_style_radius(ptt, 6, 0);
    lv_obj_set_style_bg_color(ptt, lv_color_hex(0x142033), 0);
    lv_obj_set_style_bg_color(ptt, lv_color_hex(0x8B1E2D), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(ptt, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ptt, lv_color_hex(kColorTx), 0);
    lv_obj_set_style_border_color(ptt, lv_color_hex(0xFF3030), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(ptt, 0, 0);
    lv_obj_set_style_outline_width(ptt, 0, 0);
    lv_obj_set_style_shadow_width(ptt, 0, 0);
    lv_obj_add_event_cb(ptt, bi4umdPttEvent, LV_EVENT_ALL, nullptr);
    lv_obj_t *label = makeLabel(ptt, &lv_font_montserrat_20, kColorCallIdle);
    lv_label_set_text(label, "PTT");
    lv_obj_center(label);
#endif
#endif
#if NRL_BOARD_IS_BI4UMD_FAMILY
    attachSwipeNav(content);
#endif
}

void buildUi()
{
    lv_obj_t *scr = prepareScreen();
#if NRL_DISPLAY_BUS_RGB
    buildWideUi();
    return;
#endif

    // ---- Top status bar ----
    lv_obj_t *top = makeBar(scr, 0, kStatusBarHeight);

    lv_obj_t *accent = lv_obj_create(scr);
    lv_obj_remove_style_all(accent);
    lv_obj_set_size(accent, kWidth, 2);
    lv_obj_set_pos(accent, 0, 34);
    lv_obj_set_style_bg_color(accent, lv_color_hex(kColorAccent), 0);
    lv_obj_set_style_bg_opa(accent, LV_OPA_COVER, 0);

    s_lbl_wifi = makeLabel(top, &lv_font_montserrat_14, kColorSub);
#if defined(NRL_HAS_ML307_UART_4G) && NRL_HAS_ML307_UART_4G
    // Bar budget on 240 px GEZIPAI_4G (montserrat_14):
    // wifi 6..64 ("-55dB 9" / "AP 9"), 4G 70..140 ("4G -71dB" / "4G REG"),
    // vol 154..190 ("100%"), batt 196..232 ("100%").
    lv_obj_align(s_lbl_wifi, LV_ALIGN_LEFT_MID, 6, 0);
#else
    lv_obj_align(s_lbl_wifi, LV_ALIGN_LEFT_MID, 10, 0);
#endif
    lv_label_set_text(s_lbl_wifi, "--");

#if defined(NRL_HAS_ML307_UART_4G) && NRL_HAS_ML307_UART_4G
    s_lbl_4g = makeLabel(top, &lv_font_montserrat_14, kColorSub);
    lv_obj_align(s_lbl_4g, LV_ALIGN_LEFT_MID, 70, 0);
    lv_label_set_text(s_lbl_4g, "4G --");
#endif

    s_lbl_vol = makeLabel(top, &lv_font_montserrat_14, kColorSub);
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF || (defined(NRL_HAS_ML307_UART_4G) && NRL_HAS_ML307_UART_4G)
    // Keep "100%" clear of GPS / 4G readout in the top bar.
    lv_obj_align(s_lbl_vol, LV_ALIGN_RIGHT_MID, -50, 0);
#else
    lv_obj_align(s_lbl_vol, LV_ALIGN_RIGHT_MID, -56, 0);
#endif
    lv_label_set_text(s_lbl_vol, "--");

    s_lbl_batt = makeLabel(top, &lv_font_montserrat_14, kColorSub);
#if defined(NRL_HAS_ML307_UART_4G) && NRL_HAS_ML307_UART_4G
    lv_obj_align(s_lbl_batt, LV_ALIGN_RIGHT_MID, -8, 0);
#else
    lv_obj_align(s_lbl_batt, LV_ALIGN_RIGHT_MID, -10, 0);
#endif
    lv_label_set_text(s_lbl_batt, "--");

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // SR-110U RF RSSI between the WiFi and GPS readouts; bare dBm number
    // (no "dB" suffix) is all the 240 px bar has room for. Empty while the
    // module is offline or powered down. Bar budget (montserrat_14, worst
    // case): wifi 10..67, rssi 70..99, gps 108..142, vol 155..190, batt
    // 194..230.
    s_lbl_rf_rssi = makeLabel(top, &lv_font_montserrat_14, kColorWeak);
    lv_obj_align(s_lbl_rf_rssi, LV_ALIGN_LEFT_MID, 70, 0);
    lv_label_set_text(s_lbl_rf_rssi, "");
#endif

#if NRL_BOARD_IS_BI4UMD_FAMILY
    // GPS fix state + satellite count in the top status bar (same slot on
    // both family boards; bi4umd has no RSSI readout in between).
    s_lbl_gps = makeLabel(top, &lv_font_montserrat_14, kColorWeak);
    lv_obj_align(s_lbl_gps, LV_ALIGN_LEFT_MID, 108, 0);
    lv_label_set_text(s_lbl_gps, LV_SYMBOL_GPS);
#endif

    // ---- Centre content ----
    buildHomeContent();

    // ---- Bottom bar ----
    lv_obj_t *bottom = makeBar(scr, kHeight - kBottomBarHeight, kBottomBarHeight);
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // RF channel line: freq/tone pair(s), or the module-off state. Width
    // is capped left of the CPU readout; a split-channel CDCSS combo that
    // still overflows scrolls inside its own box, never over the CPU text.
    s_lbl_rf_cfg = makeLabel(bottom, &lv_font_montserrat_14, kColorSub);
    lv_obj_set_width(s_lbl_rf_cfg, kWidth - 84);
    lv_label_set_long_mode(s_lbl_rf_cfg, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_align(s_lbl_rf_cfg, LV_ALIGN_LEFT_MID, 8, 0);
    lv_label_set_text(s_lbl_rf_cfg, "RF --");

    // Per-core CPU load, bottom right (same as the other narrow boards).
    s_lbl_cpu = makeLabel(bottom, &lv_font_montserrat_16, kColorSub);
    lv_obj_align(s_lbl_cpu, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_label_set_text(s_lbl_cpu, "--/--");
#else
    // IP address on the left, per-core CPU load on the right.
    s_lbl_ip = makeLabel(bottom, &lv_font_montserrat_16, kColorIp);
    lv_obj_set_width(s_lbl_ip, 124);
    lv_label_set_long_mode(s_lbl_ip, LV_LABEL_LONG_DOT);
    lv_obj_align(s_lbl_ip, LV_ALIGN_LEFT_MID, 8, 0);
    lv_label_set_text(s_lbl_ip, "---");

#if NRL_BOARD != NRL_BOARD_BI4UMD
    // bi4umd carries GPS in the top bar like bh4tdv_rf; the other narrow
    // boards keep it here in the bottom bar.
    s_lbl_gps = makeLabel(bottom, &lv_font_montserrat_16, kColorWeak);
    lv_obj_align(s_lbl_gps, LV_ALIGN_CENTER, 38, 0);
    lv_label_set_text(s_lbl_gps, LV_SYMBOL_GPS);
#endif

    s_lbl_cpu = makeLabel(bottom, &lv_font_montserrat_16, kColorSub);
    lv_obj_align(s_lbl_cpu, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_label_set_text(s_lbl_cpu, "--/--");
#endif
}

//================================ Refresh ====================================

// Updates a label only when its text actually changed (avoids redraw churn).
bool setLabel(lv_obj_t *label, char *cache, size_t cache_size, const char *text)
{
    if (strncmp(cache, text, cache_size) == 0) {
        return false;
    }
    snprintf(cache, cache_size, "%.*s", static_cast<int>(cache_size - 1u), text);
    lv_label_set_text(label, text);
    return true;
}

void refreshCaller()
{
    char voice_call[8] = {};
    unsigned voice_ssid = 0u;
    const bool rx = NRLAudioBridge_GetRemoteCaller(voice_call, sizeof(voice_call), &voice_ssid);
    const bool nrl_tx = NRLAudioBridge_PttActive();
    const bool espnow_tx = ESPNOW_LINK_PttActive();
    const bool espnow_rx = ESPNOW_LINK_IsReceiving();
    FmoLinkStatus fmo = {};
    FMO_GetLinkStatus(&fmo);
    const bool fmo_rx = fmo.receiving && fmo.voice_callsign[0] != '\0';
    const bool fmo_tx = FMO_PttActive();
    DmrLinkStatus dmr = {};
    DMR_GetLinkStatus(&dmr);
    DmrConfig dmr_cfg = {};
    DMR_GetConfig(&dmr_cfg);
    const bool dmr_rx = dmr.active && dmr.receiving;
    const bool dmr_tx = dmr.active && (dmr.transmitting || DMR_PttActive());
    char espnow_peer[16] = {};
    if (espnow_rx) {
        ESPNOW_LINK_GetLastPeer(espnow_peer, sizeof(espnow_peer));
    }

    char media_name[160] = {};
    const char *playing_path = MUSIC_CurrentPath();
    const bool media_playing = MUSIC_IsPlaying() && playing_path != nullptr;
    const bool radio_playing = media_playing &&
                               (strncmp(playing_path, "http://", 7) == 0 ||
                                strncmp(playing_path, "https://", 8) == 0);
    // Voice/PTT and ESP-NOW remain above music in the display priority, just
    // as they are in the audio path. When idle, show the configured favorite
    // name; a URL played directly from AT/Web has no friendly metadata yet.
    const bool show_radio = radio_playing && !rx && !nrl_tx && !espnow_rx &&
                            !espnow_tx && !fmo_rx && !fmo_tx && !dmr_rx && !dmr_tx;
    const bool show_music = media_playing && !radio_playing &&
                            !rx && !nrl_tx && !espnow_rx && !espnow_tx &&
                            !fmo_rx && !fmo_tx && !dmr_rx && !dmr_tx;
    if (show_radio) {
        const uint32_t now_ms = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
        if (strcmp(s_cached_radio_path, playing_path) != 0 ||
            s_radio_name_refresh_ms == 0u ||
            (now_ms - s_radio_name_refresh_ms) >= 1000u) {
            snprintf(s_cached_radio_path, sizeof(s_cached_radio_path), "%s", playing_path);
            s_cached_radio_name[0] = '\0';
            const int favorite = RADIO_FAV_IndexOfUrl(playing_path);
            if (favorite >= 0) {
                (void)RADIO_FAV_Get(static_cast<size_t>(favorite), s_cached_radio_name,
                                    sizeof(s_cached_radio_name), nullptr, 0u);
            }
            if (s_cached_radio_name[0] == '\0') {
                snprintf(s_cached_radio_name, sizeof(s_cached_radio_name), "%s",
                         menuText("INTERNET RADIO", "网络电台"));
            }
            s_radio_name_refresh_ms = now_ms;
        }
        snprintf(media_name, sizeof(media_name), "%s", s_cached_radio_name);
    } else if (show_music) {
        const MediaTrackInfo *track = MUSIC_GetTrackInfo();
        if (track != nullptr && track->title[0] != '\0') {
            snprintf(media_name, sizeof(media_name), "%s", track->title);
        } else {
            const char *basename = strrchr(playing_path, '/');
            basename = (basename != nullptr) ? basename + 1 : playing_path;
            snprintf(media_name, sizeof(media_name), "%s", basename);
            char *extension = strrchr(media_name, '.');
            if (extension != nullptr && extension != media_name) {
                *extension = '\0';
            }
        }
    }

    // While a voice stream is actually being received, the main area shows the
    // remote caller. Otherwise it shows this device's own callsign/SSID, read
    // straight from the local config -- heartbeats never feed this.
    char call_text[16];
    char ssid_text[160];
    if (dmr_rx) {
        if (dmr.rx_callsign[0] != '\0') {
            snprintf(call_text, sizeof(call_text), "%.15s", dmr.rx_callsign);
            snprintf(ssid_text, sizeof(ssid_text), "ID %lu | %s%lu TS%u",
                     static_cast<unsigned long>(dmr.rx_src_id),
                     dmr.rx_private ? "PC" : "TG",
                     static_cast<unsigned long>(dmr.rx_dst_id),
                     static_cast<unsigned>(dmr.rx_slot));
        } else {
            snprintf(call_text, sizeof(call_text), "%lu",
                     static_cast<unsigned long>(dmr.rx_src_id));
            snprintf(ssid_text, sizeof(ssid_text), "DMR %s%lu | TS%u",
                     dmr.rx_private ? "PC " : "TG ",
                     static_cast<unsigned long>(dmr.rx_dst_id),
                     static_cast<unsigned>(dmr.rx_slot));
        }
    } else if (dmr_tx) {
        snprintf(call_text, sizeof(call_text), "%s%lu",
                 dmr_cfg.private_call ? "PC " : "TG ",
                 static_cast<unsigned long>(dmr_cfg.tg_id));
        snprintf(ssid_text, sizeof(ssid_text), "DMR TX | TS%u CC%u",
                 static_cast<unsigned>(dmr_cfg.slot),
                 static_cast<unsigned>(dmr_cfg.color_code));
    } else if (fmo_rx) {
        snprintf(call_text, sizeof(call_text), "%s", fmo.voice_callsign);
        snprintf(ssid_text, sizeof(ssid_text), "FMO %s",
                 fmo.voice_codec[0] != '\0' ? fmo.voice_codec : "VOICE");
    } else if (rx && voice_call[0] != '\0') {
        snprintf(call_text, sizeof(call_text), "%s", voice_call);
        snprintf(ssid_text, sizeof(ssid_text), "NRL %s | SSID %u",
                 NRLAudioBridge_GetRxCodec() == 1u ? "OPUS" : "G711", voice_ssid);
    } else if (espnow_rx && espnow_peer[0] != '\0') {
        // espnow_peer arrives as "CALLSIGN-N". This layout has a dedicated
        // SSID line below the callsign, so split the pair: the "-N" suffix in
        // the large callsign font both duplicates the SSID line and wraps.
        char *dash = strrchr(espnow_peer, '-');
        if (dash != nullptr) {
            *dash = '\0';
            snprintf(ssid_text, sizeof(ssid_text), "ESP-NOW %s | SSID %s",
                     ESPNOW_LINK_GetRxCodec() == 1u ? "OPUS" : "G711", dash + 1);
        } else {
            snprintf(ssid_text, sizeof(ssid_text), "ESP-NOW %s",
                     ESPNOW_LINK_GetRxCodec() == 1u ? "OPUS" : "G711");
        }
        snprintf(call_text, sizeof(call_text), "%s", espnow_peer);
    } else if (show_radio) {
        snprintf(call_text, sizeof(call_text), "RADIO");
        snprintf(ssid_text, sizeof(ssid_text), "%s", media_name);
    } else if (show_music) {
        snprintf(call_text, sizeof(call_text), "MUSIC");
        snprintf(ssid_text, sizeof(ssid_text), "%s", media_name);
    } else if (COMM_MODE_Get() == COMM_MODE_DMR) {
        snprintf(call_text, sizeof(call_text), "%s%lu",
                 dmr_cfg.private_call ? "PC " : "TG ",
                 static_cast<unsigned long>(dmr_cfg.tg_id));
        if (dmr_cfg.callsign[0] != '\0') {
            snprintf(ssid_text, sizeof(ssid_text), "%.15s | %s | TS%u CC%u",
                     dmr_cfg.callsign, dmr.state_text,
                     static_cast<unsigned>(dmr_cfg.slot),
                     static_cast<unsigned>(dmr_cfg.color_code));
        } else {
            snprintf(ssid_text, sizeof(ssid_text), "DMR %s | TS%u CC%u",
                     dmr.state_text,
                     static_cast<unsigned>(dmr_cfg.slot),
                     static_cast<unsigned>(dmr_cfg.color_code));
        }
    } else if (COMM_MODE_Get() == COMM_MODE_FMO) {
        FmoIdentityStatus fmo_id = {};
        if (FMO_CERT_GetStatus(&fmo_id) == ESP_OK && fmo_id.callsign[0] != '\0') {
            snprintf(call_text, sizeof(call_text), "%.15s", fmo_id.callsign);
        } else {
            snprintf(call_text, sizeof(call_text), "FMO");
        }
        snprintf(ssid_text, sizeof(ssid_text), "FMO %s",
                 fmo.connected ? "ONLINE" : "STANDBY");
    } else {
        const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
        if (cfg != nullptr && cfg->callsign[0] != '\0') {
            snprintf(call_text, sizeof(call_text), "%s", cfg->callsign);
            snprintf(ssid_text, sizeof(ssid_text), "SSID %u",
                     static_cast<unsigned>(cfg->callsign_ssid));
        } else {
            snprintf(call_text, sizeof(call_text), "----");
            snprintf(ssid_text, sizeof(ssid_text), "SSID -");
        }
    }

    // 说话人附加信息（对齐 nrl-pulse：网格|距离|方位 + 信标电台信息），
    // 追加到 SSID 行；各布局该标签均为 SCROLL_CIRCULAR，长文本自动滚动。
    {
        const char *spk = fmo_rx ? fmo.voice_callsign
                          : (rx && voice_call[0] != '\0') ? voice_call
                          : (espnow_rx && espnow_peer[0] != '\0') ? espnow_peer
                          : nullptr;
        if (spk != nullptr) {
            SpeakerInfo info;
            if (SPEAKER_INFO_Lookup(spk, &info)) {
                char geo[48];
                char rig[72];
                SPEAKER_INFO_FormatGeo(&info, geo, sizeof(geo));
                SPEAKER_INFO_FormatRig(&info, rig, sizeof(rig));
                size_t used = strlen(ssid_text);
                if (geo[0] != '\0' && used + 4u < sizeof(ssid_text)) {
                    snprintf(ssid_text + used, sizeof(ssid_text) - used,
                             " | %s", geo);
                    used = strlen(ssid_text);
                }
                if (rig[0] != '\0' && used + 4u < sizeof(ssid_text)) {
                    snprintf(ssid_text + used, sizeof(ssid_text) - used,
                             " | %s", rig);
                }
            }
        }
    }

    setLabel(s_lbl_callsign, s_shown_callsign, sizeof(s_shown_callsign), call_text);
    setLabel(s_lbl_ssid, s_shown_ssid, sizeof(s_shown_ssid), ssid_text);
    const bool show_media = show_radio || show_music;
    if (show_media != s_shown_media) {
        s_shown_media = show_media;
        // The 16 px UI font falls back to the bundled GB2312 glyphs, allowing
        // Chinese favorite names without adding another large Gezipai font.
        lv_obj_set_style_text_font(s_lbl_ssid,
                                   show_media ? &s_font_aprs_16 : &lv_font_montserrat_20,
                                   0);
    }

    // Source and actual receive codec share the caption row, which remains
    // readable on both the 240x240 Gezipai and the 320x320 BI4UMD.
    char caption[32] = {};
    uint32_t caption_color = kColorCaption;
    uint32_t call_color = kColorCallIdle;
    if (dmr_tx || dmr_rx) {
        snprintf(caption, sizeof(caption), "DMR %s",
                 dmr_tx ? "TX" : "RX");
        caption_color = dmr_tx ? kColorTx : kColorDmr;
        call_color = dmr_tx ? kColorTx : kColorDmr;
    } else if (fmo_tx || fmo_rx) {
        snprintf(caption, sizeof(caption), "FMO %s %s",
                 fmo_tx && fmo_rx ? "FDX" : fmo_tx ? "TX" : "RX",
                 fmo_rx && fmo.voice_codec[0] != '\0' ? fmo.voice_codec : "OPUS");
        caption_color = kColorFmo;
        call_color = fmo_rx ? kColorFmo : kColorCallIdle;
    } else if (espnow_tx || espnow_rx) {
        snprintf(caption, sizeof(caption), "ESP-NOW %s %s",
                 espnow_tx && espnow_rx ? "FDX" : espnow_tx ? "TX" : "RX",
                 (espnow_rx ? ESPNOW_LINK_GetRxCodec() : ESPNOW_LINK_GetTxCodec()) == 1u
                     ? "OPUS" : "G711");
        caption_color = kColorDuplex;
        call_color = espnow_rx ? kColorDuplex : kColorCallIdle;
    } else if (nrl_tx || rx) {
        snprintf(caption, sizeof(caption), "NRL %s %s",
                 nrl_tx && rx ? "FDX" : nrl_tx ? "TX" : "RX",
                 (rx ? NRLAudioBridge_GetRxCodec() : NRLAudioBridge_GetVoiceCodec()) == 1u
                     ? "OPUS" : "G711");
        caption_color = nrl_tx ? kColorTx : kColorAccent;
        call_color = rx ? kColorCallLive : kColorCallIdle;
    } else if (show_media) {
        snprintf(caption, sizeof(caption), "%s", menuText("NOW PLAYING", "正在播放"));
        caption_color = kColorGood;
        call_color = kColorGood;
    } else {
        const CommMode cm = COMM_MODE_Get();
        const uint8_t mode = ESPNOW_LINK_GetPttMode();
        if (cm == COMM_MODE_DMR) {
            snprintf(caption, sizeof(caption), "STANDBY DMR");
            caption_color = dmr.connected ? kColorDmr : kColorApWarn;
            call_color = dmr.connected ? kColorDmr : kColorCallIdle;
        } else {
            snprintf(caption, sizeof(caption), "STANDBY %s %s",
                     mode == 2u ? "FMO" : mode == 1u ? "ESP-NOW" : "NRL",
                     mode == 2u ? "OPUS" :
                     ((mode == 1u ? ESPNOW_LINK_GetTxCodec()
                                  : NRLAudioBridge_GetVoiceCodec()) == 1u ? "OPUS" : "G711"));
        }
    }
    setLabel(s_lbl_caption, s_shown_caption, sizeof(s_shown_caption), caption);
    if (caption_color != s_shown_caption_color) {
        s_shown_caption_color = caption_color;
        lv_obj_set_style_text_color(s_lbl_caption, lv_color_hex(caption_color), 0);
    }
    // Gate this like the caption colour above: an unconditional style set
    // invalidates the 48px callsign label and forced a full-width redraw of
    // the whole callsign/SSID block on EVERY poll (the bulk of core0 load).
    if (call_color != s_shown_call_color) {
        s_shown_call_color = call_color;
        lv_obj_set_style_text_color(s_lbl_callsign, lv_color_hex(call_color), 0);
    }
}

void refreshClock()
{
    if (!s_time_sync_started && nrlNetworkConnected()) {
        (void)TIME_SYNC_StartIfNeeded();
        s_time_sync_started = true;
    }

    char time_text[16];
    time_t now = time(nullptr);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    if (tm_now.tm_year + 1900 >= 2024) {
        snprintf(time_text, sizeof(time_text), "%02d:%02d:%02d",
                 tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec);
    } else {
        snprintf(time_text, sizeof(time_text), "--:--:--");
    }
    setLabel(s_lbl_time, s_shown_time, sizeof(s_shown_time), time_text);
}

void refresh4g()
{
    if (s_lbl_4g == nullptr || !CELLULAR_4G_IsSupported()) {
        return;
    }
    Cellular4gStatus cs = {};
    CELLULAR_4G_GetStatus(&cs);
    char text[24] = "4G OFF";
    uint32_t color = kColorSub;
    if (!cs.enabled) {
        snprintf(text, sizeof(text), "4G OFF");
        color = kColorSub;
    } else if (cs.connected) {
        if (cs.rssi_dbm < 0) {
            snprintf(text, sizeof(text), "4G %ddB", static_cast<int>(cs.rssi_dbm));
            color = (cs.rssi_dbm >= -85) ? kColorGood
                  : (cs.rssi_dbm >= -100) ? kColorApWarn : kColorWeak;
        } else {
            snprintf(text, sizeof(text), "4G OK");
            color = kColorGood;
        }
    } else {
        const char *tag = (strcmp(cs.state, "NO_SIM") == 0) ? "SIM?"
                        : (strcmp(cs.state, "REGISTERING") == 0) ? "REG"
                        : (strcmp(cs.state, "DIALING") == 0) ? "DIAL"
                        : (strcmp(cs.state, "NO_MODEM") == 0) ? "ERR"
                        : "...";
        snprintf(text, sizeof(text), "4G %s", tag);
        color = (strcmp(cs.state, "NO_SIM") == 0 || strcmp(cs.state, "NO_MODEM") == 0)
                    ? kColorWeak : kColorApWarn;
    }
    const bool text_changed = setLabel(s_lbl_4g, s_shown_4g, sizeof(s_shown_4g), text);
    if (text_changed || color != s_shown_4g_color) {
        lv_obj_set_style_text_color(s_lbl_4g, lv_color_hex(color), 0);
        s_shown_4g_color = color;
    }
}

void refreshWifi()
{
    char wifi_text[28];
    uint32_t color = kColorSub;
    if (nrlWifiStaConnected()) {
        wifi_ap_record_t ap_info = {};
        const bool have_ap = esp_wifi_sta_get_ap_info(&ap_info) == ESP_OK;
        const int rssi = have_ap ? ap_info.rssi : 0;
        // Bare channel number after the RSSI (no "CH" prefix -- the narrow
        // gezipai top bar can't fit it). Shown because ESP-NOW peers only hear
        // each other on the same WiFi channel, which STA inherits from the AP.
        snprintf(wifi_text, sizeof(wifi_text), "%ddB %u",
                 rssi, have_ap ? static_cast<unsigned>(ap_info.primary) : 0u);
        if (rssi >= -65) {
            color = kColorGood;
        } else if (rssi >= -78) {
            color = kColorApWarn;
        } else {
            color = kColorWeak;
        }
    } else {
        uint8_t channel = 0;
        wifi_second_chan_t second = WIFI_SECOND_CHAN_NONE;
        (void)esp_wifi_get_channel(&channel, &second);
        snprintf(wifi_text, sizeof(wifi_text), "AP %u",
                 static_cast<unsigned>(channel));
        color = kColorApWarn;
    }
    if (setLabel(s_lbl_wifi, s_shown_wifi, sizeof(s_shown_wifi), wifi_text)) {
        lv_obj_set_style_text_color(s_lbl_wifi, lv_color_hex(color), 0);
    }
    refresh4g();
}

// SR-110U RF receive signal strength (0..127 from AT+DMORSSI, polled and
// cached by the sensor worker). Top-bar readout exists only on BH4TDV-RF.
void refreshRadioRssi()
{
    if (s_lbl_rf_rssi == nullptr) return;
    const int rssi = SR110U_GetCachedRssi();
    char text[12] = "";
    uint32_t color = kColorWeak;
    if (rssi >= 0) {
        const int dbm = SR110U_RssiToDbm(rssi);
        snprintf(text, sizeof(text), "%d", dbm);
        color = dbm >= -70 ? kColorGood : (dbm >= -90 ? kColorApWarn : kColorWeak);
    }
    if (setLabel(s_lbl_rf_rssi, s_shown_rf_rssi, sizeof(s_shown_rf_rssi), text)) {
        lv_obj_set_style_text_color(s_lbl_rf_rssi, lv_color_hex(color), 0);
    }
}

// Bottom-bar RF channel line (BH4TDV-RF only): compact "<freq> <rxTone>"
// ("<freq> <rxTone>/<txTone>" when tones differ, "<rxFreq> <rxTone> |
// <txFreq> <txTone>" on split channels) while the module is enabled,
// "RF OFF" otherwise. Scrolls only if a pathological combo overflows.
void refreshRfConfig()
{
    if (s_lbl_rf_cfg == nullptr) return;
    const RadioModuleConfig *cfg = RADIO_CONFIG_Get();
    char text[64] = "RF OFF";
    if (cfg->enabled) {
        char rxf[16] = {};
        char txf[16] = {};
        char rxct[12] = {};
        char txct[12] = {};
        RADIO_CONFIG_FormatFreqMHz(cfg->rx_freq_hz, rxf, sizeof(rxf));
        RADIO_CONFIG_FormatFreqMHz(cfg->tx_freq_hz, txf, sizeof(txf));
        RADIO_CONFIG_FormatTone(&cfg->rx_tone, rxct, sizeof(rxct));
        RADIO_CONFIG_FormatTone(&cfg->tx_tone, txct, sizeof(txct));
        // 3 decimals (kHz) are enough for the bar; drop the rest.
        rxf[7] = 0;
        txf[7] = 0;
        if (cfg->rx_freq_hz == cfg->tx_freq_hz) {
            if (strcmp(rxct, txct) == 0) {
                snprintf(text, sizeof(text), "%s %s", rxf, rxct);
            } else {
                snprintf(text, sizeof(text), "%s %s/%s", rxf, rxct, txct);
            }
        } else {
            snprintf(text, sizeof(text), "%s %s | %s %s", rxf, rxct, txf, txct);
        }
    }
    const uint32_t color =
        cfg->enabled && !SR110U_IsReady() ? kColorApWarn : kColorSub;
    if (setLabel(s_lbl_rf_cfg, s_shown_rf_cfg, sizeof(s_shown_rf_cfg), text)) {
        lv_obj_set_style_text_color(s_lbl_rf_cfg, lv_color_hex(color), 0);
    }
}

void refreshVolume()
{
    char vol_text[16];
    uint32_t color = kColorSub;
    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    if (cfg != nullptr) {
        // line_out_volume is the ES8311 speaker volume, stored 0..255.
        const int pct = (static_cast<int>(cfg->line_out_volume) * 100 + 127) / 255;
        if (pct == 0) {
            color = kColorWeak;
        }
        snprintf(vol_text, sizeof(vol_text), "%d%%", pct);
    } else {
        snprintf(vol_text, sizeof(vol_text), "--");
    }
    if (setLabel(s_lbl_vol, s_shown_vol, sizeof(s_shown_vol), vol_text)) {
        lv_obj_set_style_text_color(s_lbl_vol, lv_color_hex(color), 0);
    }
}

void refreshBattery()
{
    char batt_text[20];
    uint32_t color = kColorSub;
    if (s_adc_ready && s_battery_mv > 0) {
        int pct = (s_battery_mv - kBatteryMinMv) * 100 / (kBatteryMaxMv - kBatteryMinMv);
        if (pct < 0) {
            pct = 0;
        } else if (pct > 100) {
            pct = 100;
        }
        snprintf(batt_text, sizeof(batt_text), "%d.%02dV",
                 s_battery_mv / 1000, (s_battery_mv % 1000) / 10);
        color = (pct <= 15) ? kColorWeak : kColorSub;
    } else {
        snprintf(batt_text, sizeof(batt_text), "--");
    }
    if (setLabel(s_lbl_batt, s_shown_batt, sizeof(s_shown_batt), batt_text)) {
        lv_obj_set_style_text_color(s_lbl_batt, lv_color_hex(color), 0);
    }
}

// Per-core CPU load ("c0/c1") from the FreeRTOS idle-task runtime counters,
// sampled on the 500 ms refresh tick. A 3% hysteresis keeps the label from
// redrawing on measurement jitter.
void refreshCpu()
{
#if defined(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS) && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    if (s_lbl_cpu == nullptr) {
        return;
    }
    static uint32_t s_last_idle[2] = {};
    static uint32_t s_last_us = 0;
    static int s_pct_shown[2] = {-100, -100};
    const uint32_t now_us = static_cast<uint32_t>(esp_timer_get_time());
    const uint32_t idle[2] = {
        static_cast<uint32_t>(ulTaskGetIdleRunTimeCounterForCore(0)),
        static_cast<uint32_t>(ulTaskGetIdleRunTimeCounterForCore(1)),
    };
    const uint32_t dt = now_us - s_last_us; // wrap-safe unsigned math
    if (s_last_us != 0u && dt > 0u) {
        int pct[2];
        for (int core = 0; core < 2; ++core) {
            const uint32_t di = idle[core] - s_last_idle[core];
            const uint64_t idle_pct = static_cast<uint64_t>(di) * 100u / dt;
            long load = 100 - static_cast<long>(idle_pct);
            if (load < 0) load = 0;
            if (load > 100) load = 100;
            pct[core] = static_cast<int>(load);
        }
        const int d0 = pct[0] - s_pct_shown[0];
        const int d1 = pct[1] - s_pct_shown[1];
        if (d0 >= 3 || d0 <= -3 || d1 >= 3 || d1 <= -3) {
            s_pct_shown[0] = pct[0];
            s_pct_shown[1] = pct[1];
            char text[16];
            snprintf(text, sizeof(text), "%d/%d", pct[0], pct[1]);
            if (setLabel(s_lbl_cpu, s_shown_cpu, sizeof(s_shown_cpu), text)) {
                lv_obj_set_style_text_color(
                    s_lbl_cpu,
                    lv_color_hex((pct[0] > 85 || pct[1] > 85) ? kColorWeak : kColorSub), 0);
            }
        }
    }
    s_last_us = now_us;
    s_last_idle[0] = idle[0];
    s_last_idle[1] = idle[1];
#endif
}

void buildProvisioningUi()
{
    lv_obj_t *scr = prepareScreen();

    lv_obj_t *title = makeLabel(scr, &s_font_aprs_16, kColorAccent);
    lv_obj_set_width(title, kWidth - 16);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(title, 8, 14);
    lv_label_set_text(title, "WiFi / BLE 配网");

    lv_obj_t *state = makeLabel(scr, &s_font_aprs_16, kColorApWarn);
    lv_obj_set_width(state, kWidth - 16);
    lv_obj_set_style_text_align(state, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(state, 8, 44);
    lv_label_set_text(state, "等待网络设置...");

    lv_obj_t *wifi = makeLabel(scr, &s_font_aprs_16, kColorCallIdle);
    lv_obj_set_width(wifi, kWidth - 24);
    lv_obj_set_pos(wifi, 12, 72);
    lv_label_set_text(wifi, "1. 连接 WiFi 热点");

    s_lbl_provision_ssid = makeLabel(scr, &lv_font_montserrat_14, kColorGood);
    lv_obj_set_width(s_lbl_provision_ssid, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_provision_ssid, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_lbl_provision_ssid, 8, 96);
    lv_label_set_text(s_lbl_provision_ssid, "NRL-ESP32-XXXXXX");

    s_lbl_provision_ip = makeLabel(scr, &lv_font_montserrat_16, kColorIp);
    lv_obj_set_width(s_lbl_provision_ip, kWidth - 24);
    lv_obj_set_pos(s_lbl_provision_ip, 12, 120);
    lv_label_set_text(s_lbl_provision_ip, "http://192.168.4.1");

    lv_obj_t *wechat = makeLabel(scr, &s_font_aprs_16, kColorCallIdle);
    lv_obj_set_width(wechat, kWidth - 24);
    lv_obj_set_pos(wechat, 12, 148);
    lv_label_set_text(wechat, "2. 微信小程序 NRL互联");

    lv_obj_t *ble = makeLabel(scr, &s_font_aprs_16, kColorSub);
    lv_obj_set_width(ble, kWidth - 24);
    lv_obj_set_pos(ble, 12, 174);
    lv_label_set_text(ble, "打开设置，使用蓝牙配网");

    s_lbl_provision_ble = makeLabel(scr, &lv_font_montserrat_14, kColorGood);
    lv_obj_set_width(s_lbl_provision_ble, kWidth - 16);
    lv_obj_set_style_text_align(s_lbl_provision_ble, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_lbl_provision_ble, 8, kHeight - 30);
    lv_label_set_text(s_lbl_provision_ble, "BLE CHECKING...");
}

void refreshProvisioningUi()
{
    if (s_lbl_provision_ip == nullptr || s_lbl_provision_ssid == nullptr ||
        s_lbl_provision_ble == nullptr) {
        return;
    }
    char ssid[32] = {};
    WifiConfigPortal_GetApSsid(ssid, sizeof(ssid));
    lv_label_set_text(s_lbl_provision_ssid, ssid);
    char ip[16] = "192.168.4.1";
    const uint32_t ap_ip = nrlWifiApIp();
    if (ap_ip != 0u) {
        nrlIpToString(ap_ip, ip, sizeof(ip));
    }
    char url[32] = {};
    snprintf(url, sizeof(url), "http://%s", ip);
    lv_label_set_text(s_lbl_provision_ip, url);
    const bool ble_ready = BLEConfig_IsReady();
    lv_label_set_text(s_lbl_provision_ble,
                      ble_ready ? "BLE READY: NRL-ESP32-CFG" : "BLE FAILED - USE WIFI");
    lv_obj_set_style_text_color(s_lbl_provision_ble,
                                lv_color_hex(ble_ready ? kColorGood : kColorWeak), 0);
}

void refreshGpsStatus()
{
    if (s_lbl_gps == nullptr) {
        return;
    }
    AprsGpsInfo gps{};
    APRS_SERVICE_GetGpsInfo(&gps);

    char text[sizeof(s_shown_gps)] = {};
    uint32_t color = kColorSub;
    if (gps.has_fix) {
        const int satellites = gps.satellites >= 0 ? gps.satellites : 0;
        snprintf(text, sizeof(text), LV_SYMBOL_GPS " %d", satellites);
        color = kColorGood;
    } else if (gps.visible_satellites > 0) {
        // Still acquiring: show how many satellites are being tracked.
        snprintf(text, sizeof(text), LV_SYMBOL_GPS " %d",
                 static_cast<int>(gps.visible_satellites));
        color = kColorWeak;
    } else {
        snprintf(text, sizeof(text), LV_SYMBOL_GPS);
        color = gps.uart_enabled ? kColorWeak : kColorSub;
    }
    if (setLabel(s_lbl_gps, s_shown_gps, sizeof(s_shown_gps), text)) {
        lv_obj_set_style_text_color(s_lbl_gps, lv_color_hex(color), 0);
    }
}

void refreshIp()
{
    // BH4TDV_RF keeps the IP line in the content area, so it only exists on
    // the Radio home page; on menu/music/settings pages there is nothing to
    // update (and the pointer is null after resetCenterWidgets).
    if (s_lbl_ip == nullptr) {
        return;
    }
    char ip_text[96];
    uint32_t color;
    // The bar shows the bare address only -- no icon, no prefix label -- so a
    // long host/IP still fits. The text colour alone marks the state:
    // red = transmitting, cyan = receiving voice, blue = STA IP, amber = AP.
    char rx_call[8];
    unsigned rx_ssid = 0u;
    const bool rx = NRLAudioBridge_GetRemoteCaller(rx_call, sizeof(rx_call), &rx_ssid);
    const bool nrl_tx = NRLAudioBridge_PttActive();
    const bool espnow_tx = ESPNOW_LINK_PttActive();
    const bool espnow_rx = ESPNOW_LINK_IsReceiving();
    FmoLinkStatus fmo = {};
    FMO_GetLinkStatus(&fmo);
    const bool fmo_tx = FMO_PttActive();
    DmrLinkStatus dmr = {};
    DMR_GetLinkStatus(&dmr);
    DmrConfig dmr_cfg = {};
    DMR_GetConfig(&dmr_cfg);
    const bool dmr_tx = dmr.active && (dmr.transmitting || DMR_PttActive());
    if (dmr_tx || (dmr.active && dmr.receiving)) {
        snprintf(ip_text, sizeof(ip_text), "DMR %s%lu",
                 (dmr_tx ? dmr_cfg.private_call : dmr.rx_private) ? "PC" : "TG",
                 static_cast<unsigned long>(dmr_tx ? dmr_cfg.tg_id : dmr.rx_dst_id));
        color = dmr_tx ? kColorTx : kColorDmr;
    } else if (fmo_tx || fmo.receiving) {
        snprintf(ip_text, sizeof(ip_text), "FMO %s",
                 fmo.receiving && fmo.voice_codec[0] != '\0' ? fmo.voice_codec : "OPUS");
        color = kColorFmo;
    } else if (espnow_tx || espnow_rx) {
        // TX shows the intercom's own TX codec; RX adapts to what the peer is
        // actually sending (per-packet auto-detect) -- the two ends may be
        // configured differently.
        const uint8_t codec = espnow_tx ? ESPNOW_LINK_GetTxCodec()
                                        : ESPNOW_LINK_GetRxCodec();
        snprintf(ip_text, sizeof(ip_text), "ESP-NOW %s",
                 (codec == 1u) ? "OPUS" : "G711");
        color = kColorDuplex;
    } else if (nrl_tx || rx) {
        // Transmitting or receiving voice -> show the configured NRL server
        // host (the host string as configured, not a resolved IP address).
        const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
        const char *host = (cfg != nullptr && cfg->server_host[0] != '\0')
                               ? cfg->server_host
                               : "---";
        snprintf(ip_text, sizeof(ip_text), "%s", host);
        color = nrl_tx ? kColorTx : kColorAccent;
    } else if (CELLULAR_4G_ShouldUseForTraffic()) {
        char cell_buf[16] = {};
        nrlIpToString(CELLULAR_4G_Ip(), cell_buf, sizeof(cell_buf));
        snprintf(ip_text, sizeof(ip_text), "4G %s", cell_buf);
        color = kColorIp;
    } else if (nrlWifiStaConnected()) {
        // No idle "PTT ESP-NOW" takeover here: the standby caption already
        // reads "STANDBY ESP-NOW" while the intercom is armed, so the address
        // bar keeps showing the IP; it switches to "ESP-NOW <codec>" only for
        // the duration of actual intercom TX/RX (branch above).
        char sta_buf[16] = {};
        nrlIpToString(nrlWifiStaIp(), sta_buf, sizeof(sta_buf));
        snprintf(ip_text, sizeof(ip_text), "%s", sta_buf);
        color = kColorIp;
    } else if (nrlExternalNetworkConnected()) {
        char ext_buf[16] = {};
        nrlIpToString(nrlExternalNetworkIp(), ext_buf, sizeof(ext_buf));
        snprintf(ip_text, sizeof(ip_text), "%s", ext_buf);
        color = kColorIp;
    } else if (CELLULAR_4G_IsConnected()) {
        char cell_buf[16] = {};
        nrlIpToString(CELLULAR_4G_Ip(), cell_buf, sizeof(cell_buf));
        snprintf(ip_text, sizeof(ip_text), "4G %s", cell_buf);
        color = kColorIp;
    } else {
        wifi_mode_t mode = WIFI_MODE_NULL;
        esp_wifi_get_mode(&mode);
        if (mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA) {
            // WiFi join failed -> config AP is up; show the hotspot address.
            char ap_buf[16] = {};
            nrlIpToString(nrlWifiApIp(), ap_buf, sizeof(ap_buf));
            snprintf(ip_text, sizeof(ip_text), "%s", ap_buf);
            color = kColorApWarn;
        } else {
            snprintf(ip_text, sizeof(ip_text), "---");
            color = kColorSub;
        }
    }
    if (setLabel(s_lbl_ip, s_shown_ip, sizeof(s_shown_ip), ip_text)) {
        lv_obj_set_style_text_color(s_lbl_ip, lv_color_hex(color), 0);
    }
}

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
// NRL / FMO server name rows under the IP line. Text colour marks the link
// state: green = linked, amber = configured but offline, gray = unconfigured
// (NRL) or disabled (FMO). The NRL friendly name comes from the cached
// platform list; the LittleFS lookup is re-done only when the endpoint
// changes or once a minute, never on every poll.
void refreshServerLines()
{
    if (s_lbl_nrl_server == nullptr || s_lbl_fmo_server == nullptr) {
        return;
    }

    const ExternalRadioConfig *cfg = EXTERNAL_RADIO_GetConfig();
    const char *host = (cfg != nullptr) ? cfg->server_host : "";
    const uint16_t port = (cfg != nullptr) ? cfg->server_port : 0u;

    static char s_friendly[96] = {};
    static char s_friendly_host[65] = {};
    static uint16_t s_friendly_port = 0u;
    static uint32_t s_friendly_refresh_ms = 0u;
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    if (strncmp(host, s_friendly_host, sizeof(s_friendly_host)) != 0 ||
        port != s_friendly_port || now - s_friendly_refresh_ms >= 60000u) {
        s_friendly_refresh_ms = now;
        snprintf(s_friendly_host, sizeof(s_friendly_host), "%s", host);
        s_friendly_port = port;
        s_friendly[0] = '\0';
        if (host[0] != '\0') {
            (void)SERVER_LIST_STORE_FindNrlServerName(host, port, s_friendly,
                                                      sizeof(s_friendly));
        }
    }

    char nrl_text[128];
    uint32_t nrl_color;
    if (host[0] == '\0') {
        snprintf(nrl_text, sizeof(nrl_text), "NRL ---");
        nrl_color = kColorSub;
    } else {
        snprintf(nrl_text, sizeof(nrl_text), "NRL %s",
                 s_friendly[0] != '\0' ? s_friendly : host);
        nrl_color = STATUS_IO_NrlServerLinked() ? kColorGood : kColorApWarn;
    }
    if (setLabel(s_lbl_nrl_server, s_shown_nrl_server, sizeof(s_shown_nrl_server),
                 nrl_text)) {
        lv_obj_set_style_text_color(s_lbl_nrl_server, lv_color_hex(nrl_color), 0);
    }

    FmoConfig fmo_cfg = {};
    FMO_GetConfig(&fmo_cfg);
    FmoLinkStatus fmo = {};
    FMO_GetLinkStatus(&fmo);
    char fmo_text[128];
    uint32_t fmo_color;
    if (COMM_MODE_Get() == COMM_MODE_DMR) {
        DmrConfig dmr_cfg = {};
        DmrLinkStatus dmr_st = {};
        DMR_GetConfig(&dmr_cfg);
        DMR_GetLinkStatus(&dmr_st);
        snprintf(fmo_text, sizeof(fmo_text), "DMR TG%lu %.24s",
                 static_cast<unsigned long>(dmr_cfg.tg_id),
                 dmr_cfg.host[0] != '\0' ? dmr_cfg.host : "---");
        fmo_color = dmr_st.connected ? kColorGood : kColorApWarn;
    } else if (!fmo_cfg.enabled) {
        snprintf(fmo_text, sizeof(fmo_text), "FMO OFF");
        fmo_color = kColorSub;
    } else {
        const char *name = fmo_cfg.server.name[0] != '\0' ? fmo_cfg.server.name
                           : fmo_cfg.server.host[0] != '\0' ? fmo_cfg.server.host
                           : "---";
        snprintf(fmo_text, sizeof(fmo_text), "FMO %s", name);
        fmo_color = fmo.connected ? kColorGood : kColorApWarn;
    }
    if (setLabel(s_lbl_fmo_server, s_shown_fmo_server, sizeof(s_shown_fmo_server),
                 fmo_text)) {
        lv_obj_set_style_text_color(s_lbl_fmo_server, lv_color_hex(fmo_color), 0);
    }
}
#endif

void refreshOtaNotice()
{
    if (s_lbl_ota == nullptr) {
        return;
    }
    const NrlOtaStatus *status = otaUiSnapshot();
    char text[sizeof(s_shown_ota)] = {};
    uint32_t color = kColorApWarn;
    int progress_percent = -1;
    DisplayNoticeSnapshot notice = {};
    DISPLAY_NOTICE_Get(&notice);
    char decoded_signaling[sizeof(s_shown_signaling)] = {};
    SIGNALING_GetLastResult(decoded_signaling, sizeof(decoded_signaling));
    char signaling[sizeof(s_shown_signaling)] = {};
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G || NRL_BOARD_IS_BI4UMD_FAMILY
    const uint32_t remote_dmr_id = NRLAudioBridge_GetRemoteDmrId();
    if (remote_dmr_id != 0u) {
        if (decoded_signaling[0] != '\0') {
            snprintf(signaling, sizeof(signaling), "DMRID %lu  %.140s",
                     static_cast<unsigned long>(remote_dmr_id), decoded_signaling);
        } else {
            snprintf(signaling, sizeof(signaling), "DMRID %lu",
                     static_cast<unsigned long>(remote_dmr_id));
        }
    } else
#endif
    {
        snprintf(signaling, sizeof(signaling), "%s", decoded_signaling);
    }
    if (s_lbl_signaling != nullptr &&
        setLabel(s_lbl_signaling, s_shown_signaling,
                 sizeof(s_shown_signaling), signaling)) {
        lv_obj_set_style_text_color(s_lbl_signaling, lv_color_hex(kColorAccent), 0);
    }
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    bool notice_active = notice.text[0] != '\0' &&
        (notice.duration_ms == 0u || now - notice.posted_ms < notice.duration_ms);
    // Signaling_service also posts each decode as a generic notice. It is
    // already visible on the dedicated row, so do not duplicate it below.
    if (notice_active && decoded_signaling[0] != '\0' &&
        strcmp(notice.text, decoded_signaling) == 0) {
        notice_active = false;
    }
    if (notice_active) {
        localizeDisplayNotice(text, sizeof(text), notice.text);
        progress_percent = notice.progress_percent;
        if (notice.level == DISPLAY_NOTICE_SUCCESS) color = kColorGood;
        else if (notice.level == DISPLAY_NOTICE_ERROR) color = kColorWeak;
        else if (notice.level == DISPLAY_NOTICE_WARNING) color = kColorApWarn;
        else color = kColorAccent;
    } else if (status != nullptr && status->updating) {
        if (status->update_size > 0u) {
            snprintf(text, sizeof(text),
                     menuText("OTA UPDATING %u%%", "OTA升级中 %u%%"),
                     static_cast<unsigned>(status->update_percent));
            progress_percent = status->update_percent;
        } else {
            snprintf(text, sizeof(text), "%s",
                     menuText("OTA UPDATING...", "OTA升级中..."));
        }
        color = kColorTx;
    } else if (status != nullptr && status->checking) {
        snprintf(text, sizeof(text), "%s",
                 menuText("OTA CHECKING...", "OTA检查中..."));
    } else if (status != nullptr && status->latest_version[0] != '\0' &&
               strcmp(status->latest_version, NRL_FIRMWARE_VERSION) != 0) {
        snprintf(text, sizeof(text),
                 menuText("NEW FW %.20s VOL+/-", "新固件 %.20s 音量+/-"),
                 status->latest_version);
        color = kColorGood;
    } else {
        bool show_aprs_summary = APRS_SERVICE_IsEnabled();
#if NRL_BOARD != NRL_BOARD_BH4TDV_RF
        // Keep the selected FMO relay visible whenever FMO is enabled. This
        // full-width scrolling row fits both its friendly name and host:port
        // on the Gezipai and BI4UMD screens. Transient notices and OTA
        // progress above deliberately take priority, then the relay returns.
        // BH4TDV-RF shows the same info on its dedicated (non-scrolling) FMO
        // server line; the endlessly scrolling row here was the dominant
        // core0 consumer on the home page, so it is skipped on that board.
        FmoConfig fmo_config = {};
        FmoLinkStatus fmo_link = {};
        FMO_GetConfig(&fmo_config);
        FMO_GetLinkStatus(&fmo_link);
        if (fmo_config.enabled) {
            const char *name = fmo_config.server.name[0] != '\0'
                                   ? fmo_config.server.name
                                   : fmo_config.server.callsign[0] != '\0'
                                         ? fmo_config.server.callsign
                                         : "SERVER";
            const char *host = fmo_config.server.host[0] != '\0'
                                   ? fmo_config.server.host : "---";
            snprintf(text, sizeof(text), "FMO %.64s | %.64s:%u", name, host,
                     static_cast<unsigned>(fmo_config.server.port));
            color = fmo_link.connected ? kColorFmo : kColorSub;
            show_aprs_summary = false;
        }
#endif
        if (show_aprs_summary) {
            // Every parsed APRS packet gets a compact summary. Unlike the
            // station list, this also covers text/status packets that have no
            // position.
            char summary[sizeof(text)] = {};
            if (APRS_SERVICE_GetLastSummary(summary, sizeof(summary)) != 0u &&
                summary[0] != '\0') {
                snprintf(text, sizeof(text), "APRS %.*s",
                         static_cast<int>(sizeof(text) - 6u), summary);
                color = kColorAccent;
            }
        }
    }
    if (setLabel(s_lbl_ota, s_shown_ota, sizeof(s_shown_ota), text)) {
        lv_obj_set_style_text_color(s_lbl_ota, lv_color_hex(color), 0);
    }
    if (s_bar_ota != nullptr) {
        if (progress_percent >= 0) {
            lv_bar_set_value(s_bar_ota, progress_percent, LV_ANIM_OFF);
            lv_obj_set_style_bg_color(s_bar_ota, lv_color_hex(color), LV_PART_INDICATOR);
            lv_obj_remove_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_bar_ota, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

size_t menuItemCount()
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_menu_page == MenuPage::Main) return kMainMenuActionCount;
    if (s_menu_page == MenuPage::Map) return 1u;
    if (s_menu_page == MenuPage::Sstv) return 1u;
#elif NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    if (s_menu_page == MenuPage::Main) return kMainMenuActionCount;
    if (s_menu_page == MenuPage::Sstv) return 1u;
#else
    if (s_menu_page == MenuPage::Main) return 10u;
#endif
    if (s_menu_page == MenuPage::Cw) return 1u;
    if (s_menu_page == MenuPage::Language) return 3u;
    if (s_menu_page == MenuPage::About) return 1u;
    if (s_menu_page == MenuPage::Aprs) return 5u;
    if (s_menu_page == MenuPage::AprsSettings) return 18u;
    if (s_menu_page == MenuPage::AprsList) return 1u;
    if (s_menu_page == MenuPage::AprsGps) return 1u;
    if (s_menu_page == MenuPage::FmoServers) return FMO_FAV_Count() + 1u;
    if (s_menu_page == MenuPage::DmrTgs) return DMR_GetTgPresets(nullptr, 0u) + 1u;
    if (s_menu_page == MenuPage::DmrServers) return DMR_GetServerPresets(nullptr, 0u) + 1u;
    if (s_menu_page == MenuPage::Signaling) return 4u;
    if (s_menu_page == MenuPage::Ctcss) return 3u;
    if (s_menu_page == MenuPage::Mdc || s_menu_page == MenuPage::Dtmf) return 5u;
    const NrlOtaStatus *ota = otaUiSnapshot();
    return (ota != nullptr ? ota->release_count : 0u) + 1u; // Back row + releases
}

void activateMainMenu()
{
    s_menu_page = MenuPage::Main;
    s_menu_index = 0u;
    s_menu_ota_requested = false;
    s_menu_ota_state[0] = '\0';
    buildMenuUi();
}

void confirmFmoServersMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
        return;
    }
    FmoFavorite fav = {};
    if (!FMO_FAV_Get(s_menu_index - 1u, &fav)) {
        setMenuMessage(menuText("NO FAVORITES (ADD IN WEB)", "无收藏（在网页添加）"));
        buildMenuUi();
        return;
    }
    FmoConfig fmo = {};
    FMO_GetConfig(&fmo);
    memset(&fmo.server, 0, sizeof(fmo.server));
    snprintf(fmo.server.name, sizeof(fmo.server.name), "%s", fav.name);
    snprintf(fmo.server.host, sizeof(fmo.server.host), "%s", fav.host);
    snprintf(fmo.server.callsign, sizeof(fmo.server.callsign), "%s", fav.callsign);
    fmo.server.port = fav.port;
    fmo.server.uid = fav.uid;
    memcpy(fmo.server.fingerprint, fav.fingerprint, sizeof(fmo.server.fingerprint));
    fmo.server.has_fingerprint = true;
    // Switch + connect, mirroring the FMO toggle's enable behaviour.
    fmo.enabled = true;
    fmo.transmit = true;
    setMenuMessage(FMO_SetConfig(&fmo, true)
                       ? menuText("FMO SERVER SET", "已切换FMO服务器")
                       : menuText("FMO SETTING FAILED", "FMO设置失败"));
    buildMenuUi();
}

void confirmDmrTgsMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
        return;
    }
    DmrTgPreset presets[DMR_TG_PRESET_MAX] = {};
    const size_t count = DMR_GetTgPresets(presets, DMR_TG_PRESET_MAX);
    const size_t idx = s_menu_index - 1u;
    if (idx >= count) {
        activateMainMenu();
        return;
    }
    DmrConfig cfg = {};
    DMR_GetConfig(&cfg);
    cfg.tg_id = presets[idx].tg_id;
    cfg.private_call = presets[idx].private_call;
    (void)DMR_SetConfig(&cfg, true);
    char msg[32];
    snprintf(msg, sizeof(msg), "DMR %s %lu",
             cfg.private_call ? "PC" : "TG",
             static_cast<unsigned long>(cfg.tg_id));
    setMenuMessage(msg);
    buildMenuUi();
}

void confirmDmrServersMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
        return;
    }
    DmrServerPreset presets[DMR_SERVER_PRESET_MAX] = {};
    const size_t count = DMR_GetServerPresets(presets, DMR_SERVER_PRESET_MAX);
    const size_t idx = s_menu_index - 1u;
    if (idx >= count) {
        activateMainMenu();
        return;
    }
    (void)DMR_SelectServerPreset(idx);
    char msg[36];
    snprintf(msg, sizeof(msg), "SRV %.18s",
             presets[idx].name[0] != '\0' ? presets[idx].name : presets[idx].host);
    setMenuMessage(msg);
    buildMenuUi();
}

void confirmMainMenu()
{
    if (s_menu_index >= kMainMenuActionCount) return;
    switch (kMainMenuActions[s_menu_index]) {
        case MainMenuAction::Back:
            s_menu_active = false;
            s_menu_message[0] = '\0';
            buildHomeContent();
            break;
        case MainMenuAction::CommMode: {
            const CommMode cur = COMM_MODE_Get();
            const CommMode next = (cur == COMM_MODE_NRL) ? COMM_MODE_DMR
                                : (cur == COMM_MODE_DMR) ? COMM_MODE_FMO
                                : COMM_MODE_NRL;
            (void)COMM_MODE_Set(next, true);
            setMenuMessage(next == COMM_MODE_DMR ? menuText("MODE -> DMR", "模式 -> DMR") :
                           next == COMM_MODE_FMO ? menuText("MODE -> FMO", "模式 -> FMO") :
                                                   menuText("MODE -> NRL", "模式 -> NRL"));
            buildMenuUi();
            break;
        }
        case MainMenuAction::DmrTg:
            s_menu_page = MenuPage::DmrTgs;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::DmrServers:
            s_menu_page = MenuPage::DmrServers;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::PttMode: {
            uint8_t mode = static_cast<uint8_t>((ESPNOW_LINK_GetPttMode() + 1u) % 4u);
            bool ok = true;
            if (mode == 0u) {
                (void)COMM_MODE_Set(COMM_MODE_NRL, true);
            } else if (mode == 1u) {
                if (!ESPNOW_LINK_IsEnabled()) {
                    ok = ESPNOW_LINK_SetEnabled(true);
                }
            } else if (mode == 2u) {
                (void)COMM_MODE_Set(COMM_MODE_FMO, true);
            } else if (mode == 3u) {
                (void)COMM_MODE_Set(COMM_MODE_DMR, true);
            }
            if (ok) {
                ESPNOW_LINK_SetPttMode(mode);
                setMenuMessage(mode == 3u ? "PTT -> DMR" :
                               mode == 2u ? "PTT -> FMO" :
                               mode == 1u ? "PTT -> ESP-NOW" : "PTT -> NRL");
            } else {
                setMenuMessage("PTT MODE CHANGE FAILED");
            }
            buildMenuUi();
            break;
        }
        case MainMenuAction::F2Ptt: {
            const uint8_t target = ESPNOW_LINK_GetF2PttTarget() == 1u ? 0u : 1u;
            // Drop any live key before retargeting, then persist the choice.
            FMO_SetPtt(false);
            ESPNOW_LINK_SetPtt(false);
            ESPNOW_LINK_SetF2PttTarget(target);
            setMenuMessage(target == 1u ? "F2 -> ESP-NOW" : "F2 -> FMO");
            buildMenuUi();
            break;
        }
        case MainMenuAction::Fmo: {
            FmoConfig fmo = {};
            FMO_GetConfig(&fmo);
            const bool enabling = !fmo.enabled;
            bool ready = true;
            if (enabling) {
                FmoIdentityStatus identity = {};
                ready = FMO_CERT_GetStatus(&identity) == ESP_OK && identity.ready &&
                        fmo.server.host[0] != '\0' && fmo.server.port != 0u &&
                        fmo.server.uid != 0u && fmo.server.callsign[0] != '\0' &&
                        fmo.server.has_fingerprint;
            }
            if (!ready) {
                setMenuMessage("FMO: CONFIGURE IN WEB");
            } else {
                fmo.enabled = enabling;
                if (enabling) fmo.transmit = true;
                if (FMO_SetConfig(&fmo, true)) {
                    setMenuMessage(enabling ? "FMO -> ON" : "FMO -> OFF");
                } else {
                    setMenuMessage("FMO SETTING FAILED");
                }
            }
            buildMenuUi();
            break;
        }
        case MainMenuAction::FmoServers:
            s_menu_page = MenuPage::FmoServers;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::FmoBcast: {
            FmoStationBroadcastConfig bcast = {};
            FMO_STATION_BCAST_GetConfig(&bcast);
            bcast.enabled = !bcast.enabled;
            if (bcast.enabled && !FMO_STATION_BCAST_GatesOk()) {
                // Needs an MQTT link where the accepted login role is
                // "super" on our own server (callsign == certificate).
                setMenuMessage("BCAST: NEED SUPER LINK");
            } else if (FMO_STATION_BCAST_SetConfig(&bcast, true)) {
                setMenuMessage(bcast.enabled ? "FMO BCAST -> ON" : "FMO BCAST -> OFF");
            } else {
                setMenuMessage("BCAST: CONFIG IN WEB");
            }
            buildMenuUi();
            break;
        }
        case MainMenuAction::NrlCodec: {
            const uint8_t codec = NRLAudioBridge_GetVoiceCodec() == 1u ? 0u : 1u;
            if (NRLAudioBridge_SetVoiceCodec(codec)) {
                setMenuMessage(codec == 1u ? "NRL CODEC -> OPUS" : "NRL CODEC -> G711");
            } else {
                setMenuMessage("NRL OPUS: NO MEMORY");
            }
            buildMenuUi();
            break;
        }
        case MainMenuAction::NowCodec: {
            const uint8_t codec = ESPNOW_LINK_GetTxCodec() == 1u ? 0u : 1u;
            if (ESPNOW_LINK_SetTxCodec(codec)) {
                setMenuMessage(codec == 1u ? "NOW CODEC -> OPUS" : "NOW CODEC -> G711");
            } else {
                setMenuMessage("NOW OPUS: NO MEMORY");
            }
            buildMenuUi();
            break;
        }
        case MainMenuAction::Cw:
            s_menu_page = MenuPage::Cw;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::Signaling:
            s_menu_page = MenuPage::Signaling;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::Ota: {
            const NrlOtaStatus *ota = otaUiSnapshot();
            s_menu_page = MenuPage::Ota;
            s_menu_index = 0u;
            s_menu_ota_check_baseline_ms = ota != nullptr ? ota->last_check_ms : 0u;
            s_menu_ota_requested = OtaService_CheckNow();
            setMenuMessage(s_menu_ota_requested
                               ? menuText("CHECK REQUESTED", "已请求检查")
                               : menuText("OTA SERVER NOT SET", "未设置 OTA 服务器"));
            s_menu_ota_state[0] = '\0';
            buildMenuUi();
            break;
        }
        case MainMenuAction::Aprs:
            s_menu_page = MenuPage::Aprs;
            s_menu_index = 0u;
            s_menu_aprs_refresh_ms = 0u;
            s_menu_aprs_revision = APRS_SERVICE_GetStationRevision();
            buildMenuUi();
            break;
        case MainMenuAction::Language:
            s_menu_page = MenuPage::Language;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::About:
            s_menu_page = MenuPage::About;
            s_menu_index = 0u;
            buildMenuUi();
            break;
        case MainMenuAction::Map:
#if NRL_BOARD_IS_BI4UMD_FAMILY
            s_bi4umd_map_from_settings = false;
            s_menu_page = MenuPage::Map;
            s_menu_index = 0u;
            buildMenuUi();
#endif
            break;
        case MainMenuAction::Sstv:
            s_menu_page = MenuPage::Sstv;
            s_menu_index = 0u;
#if NRL_BOARD_IS_BI4UMD_FAMILY
            s_bi4umd_sstv_from_settings = false;
            s_sstv_rx_view = false;
            sstvScanFiles();
#else
            (void)SSTV_SERVICE_StartRx(s_gezipai_sstv_source);
#endif
            buildMenuUi();
            break;
    }
}

void confirmLanguageMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
        return;
    }
    s_menu_chinese = s_menu_index == 1u;
    saveMenuLanguage();
    s_menu_index = 0u;
    activateMainMenu();
}

void confirmSignalingMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
    } else {
        s_menu_page = s_menu_index == 1u ? MenuPage::Mdc
                    : s_menu_index == 2u ? MenuPage::Dtmf : MenuPage::Ctcss;
        s_menu_index = 0u;
        buildMenuUi();
    }
}

void confirmAprsMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
    } else if (s_menu_index == 1u) {
        s_menu_page = MenuPage::AprsSettings;
        s_menu_index = 0u;
        buildMenuUi();
    } else if (s_menu_index == 2u) {
#if NRL_BOARD_IS_BI4UMD_FAMILY
        s_bi4umd_aprs_from_settings = false;
#endif
        s_menu_page = MenuPage::AprsList;
        s_menu_index = 0u;
        s_menu_aprs_refresh_ms = 0u;
        s_menu_aprs_revision = APRS_SERVICE_GetStationRevision();
        buildMenuUi();
    } else if (s_menu_index == 3u) {
#if NRL_BOARD_IS_BI4UMD_FAMILY
        s_bi4umd_aprs_from_settings = false;
#endif
        s_menu_page = MenuPage::AprsGps;
        s_menu_index = 0u;
        s_menu_aprs_refresh_ms = 0u;
        buildMenuUi();
    } else {
        const bool ok = APRS_SERVICE_SendBeaconNow();
        setMenuMessage(ok ? "BEACON QUEUED" : "ENABLE APRS FIRST");
        buildMenuUi();
    }
}

void leaveAprsDetailMenu()
{
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_bi4umd_aprs_from_settings) {
        s_bi4umd_aprs_from_settings = false;
        s_menu_active = false;
        s_menu_message[0] = '\0';
        s_bi4umd_page = Bi4umdPage::Settings;
        buildBi4umdSettingsContent();
        return;
    }
#endif
    s_menu_page = MenuPage::Aprs;
    s_menu_index = 0u;
    buildMenuUi();
}

void confirmAprsSettingsMenu()
{
    if (s_menu_index == 0u) {
        s_menu_page = MenuPage::Aprs;
        s_menu_index = 0u;
        buildMenuUi();
        return;
    }

    AprsConfig cfg{};
    APRS_SERVICE_GetConfig(&cfg);
    bool ok = false;
    const char *message = "SAVE FAILED";
    switch (s_menu_index) {
        case 1:
            ok = APRS_SERVICE_SetEnabled(!cfg.enabled);
            message = !cfg.enabled ? "APRS ON" : "APRS OFF";
            break;
        case 2:
            ok = APRS_SERVICE_SetNetEnabled(!cfg.net_enabled);
            message = !cfg.net_enabled ? "APRS-IS ON" : "APRS-IS OFF";
            break;
        case 3:
            ok = APRS_SERVICE_SetRfTxEnabled(!cfg.rf_tx_enabled);
            message = !cfg.rf_tx_enabled ? "RF TX ON" : "RF TX OFF";
            break;
        case 4:
            ok = APRS_SERVICE_SetRfRxEnabled(!cfg.rf_rx_enabled);
            message = !cfg.rf_rx_enabled ? "RF RX ON" : "RF RX OFF";
            break;
        case 5:
            ok = APRS_SERVICE_SetAutoInterval(!cfg.auto_interval);
            message = !cfg.auto_interval ? "AUTO PERIOD ON" : "AUTO PERIOD OFF";
            break;
        case 6: {
            ok = APRS_SERVICE_SetFixedBeaconWithoutGps(!cfg.fixed_beacon_without_gps);
            message = !cfg.fixed_beacon_without_gps ? "FIXED POS ON" : "FIXED POS OFF";
            break;
        }
        case 7: {
            static constexpr uint16_t periods[] = {30u, 60u, 120u, 300u, 600u, 1200u, 3600u};
            uint16_t next = periods[0];
            for (const uint16_t period : periods) {
                if (period > cfg.beacon_interval_s) {
                    next = period;
                    break;
                }
            }
            ok = APRS_SERVICE_SetBeaconInterval(next);
            message = "PERIOD UPDATED";
            break;
        }
        case 8:
            ok = APRS_SERVICE_SetSsid(static_cast<uint8_t>((cfg.ssid + 1u) & 0x0Fu));
            message = "SSID UPDATED";
            break;
        case 9:
            ok = APRS_SERVICE_SetNrlTxEnabled(!cfg.nrl_tx_enabled);
            message = !cfg.nrl_tx_enabled ? "NRL TX ON" : "NRL TX OFF";
            break;
        case 10:
            ok = APRS_SERVICE_SetNrlRxEnabled(!cfg.nrl_rx_enabled);
            message = !cfg.nrl_rx_enabled ? "NRL RX ON" : "NRL RX OFF";
            break;
        case 11: {
            const bool en = !cfg.fwd[APRS_FWD_RF_TO_IS];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_RF_TO_IS, en);
            message = en ? "GW RF>IS ON" : "GW RF>IS OFF";
            break;
        }
        case 12: {
            const bool en = !cfg.fwd[APRS_FWD_IS_TO_RF];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_IS_TO_RF, en);
            message = en ? "GW IS>RF ON" : "GW IS>RF OFF";
            break;
        }
        case 13: {
            const bool en = !cfg.fwd[APRS_FWD_NRL_TO_IS];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_NRL_TO_IS, en);
            message = en ? "GW NRL>IS ON" : "GW NRL>IS OFF";
            break;
        }
        case 14: {
            const bool en = !cfg.fwd[APRS_FWD_IS_TO_NRL];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_IS_TO_NRL, en);
            message = en ? "GW IS>NRL ON" : "GW IS>NRL OFF";
            break;
        }
        case 15: {
            const bool en = !cfg.fwd[APRS_FWD_RF_TO_NRL];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_RF_TO_NRL, en);
            message = en ? "GW RF>NRL ON" : "GW RF>NRL OFF";
            break;
        }
        case 16: {
            const bool en = !cfg.fwd[APRS_FWD_NRL_TO_RF];
            ok = APRS_SERVICE_SetFwdEnabled(APRS_FWD_NRL_TO_RF, en);
            message = en ? "GW NRL>RF ON" : "GW NRL>RF OFF";
            break;
        }
        case 17: {
            ok = APRS_SERVICE_SetGpsPower(!cfg.gps_power_enabled);
            message = !cfg.gps_power_enabled ? "GPS POWER ON" : "GPS POWER OFF";
            break;
        }
        default:
            break;
    }
    setMenuMessage(ok ? message : "SAVE FAILED");
    buildMenuUi();
}

void confirmCtcssMenu()
{
    if (s_menu_index == 0u) {
        s_menu_page = MenuPage::Signaling;
        s_menu_index = 0u;
        buildMenuUi();
        return;
    }
    SignalingConfig cfg{};
    SIGNALING_GetConfig(&cfg);
    const SignalingRoute route = s_menu_index == 1u
                                     ? SIGNAL_ROUTE_RX_MIC : SIGNAL_ROUTE_RX_NRL;
    const bool enabled = s_menu_index == 1u ? !cfg.ctcss_rx_mic : !cfg.ctcss_rx_nrl;
    const bool ok = SIGNALING_SetCtcssRoute(route, enabled);
    setMenuMessage(ok ? (enabled ? "CTCSS RX ON" : "CTCSS RX OFF") : "SAVE FAILED");
    buildMenuUi();
}

void confirmProtocolMenu(bool mdc)
{
    if (s_menu_index == 0u) {
        s_menu_page = MenuPage::Signaling;
        s_menu_index = 0u;
        buildMenuUi();
        return;
    }
    const size_t index = s_menu_index - 1u;
    SignalingConfig cfg{};
    SIGNALING_GetConfig(&cfg);
    const bool enabled = !signalingRouteEnabled(cfg, mdc, index);
    const SignalingRoute route = static_cast<SignalingRoute>(index);
    const bool ok = mdc ? SIGNALING_SetMdcRoute(route, enabled)
                        : SIGNALING_SetDtmfRoute(route, enabled);
    setMenuMessage(ok ? (enabled ? "SIGNAL ROUTE ON" : "SIGNAL ROUTE OFF") : "SAVE FAILED");
    buildMenuUi();
}

void confirmOtaMenu()
{
    if (s_menu_index == 0u) {
        activateMainMenu();
        return;
    }
    const NrlOtaStatus *ota = otaUiSnapshot();
    if (ota == nullptr) {
        setMenuMessage(menuText("OTA STATUS UNAVAILABLE", "OTA状态不可用"));
    } else if (ota->checking || ota->updating || s_menu_ota_requested) {
        setMenuMessage(menuText("OTA BUSY", "OTA正忙"));
    } else if (s_menu_index > ota->release_count) {
        setMenuMessage(menuText("SELECT A VERSION", "请选择版本"));
    } else {
        const char *version = ota->releases[s_menu_index - 1u].version;
        if (strcmp(version, NRL_FIRMWARE_VERSION) == 0) {
            setMenuMessage(menuText("ALREADY INSTALLED", "此版本已安装"));
        } else if (OtaService_UpdateVersion(version)) {
            setMenuMessage(menuText("INSTALL REQUESTED", "已请求安装"), 10000u);
        } else {
            setMenuMessage(menuText("INSTALL REQUEST FAILED", "安装请求失败"));
        }
    }
    buildMenuUi();
}

void processBh4tdvRfHardwareKeys()
{
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    const uint32_t pending = __atomic_exchange_n(&s_hw_key_pending, 0u, __ATOMIC_ACQ_REL);
    if (pending == 0u) return;

    const auto pressed = [pending](const DisplayHardwareKey key) {
        return (pending & (1u << static_cast<unsigned>(key))) != 0u;
    };

    if (s_menu_active) {
        if (pressed(DISPLAY_HW_KEY_UP)) Display_MenuNavigate(+1);
        if (pressed(DISPLAY_HW_KEY_DOWN)) Display_MenuNavigate(-1);
        if (pressed(DISPLAY_HW_KEY_CONFIRM)) Display_MenuConfirm();
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) {
            if (s_menu_page == MenuPage::Sstv) (void)SSTV_SERVICE_StopRx();
            STATUS_IO_SetSoftPtt(false);
            s_menu_active = false;
            s_menu_message[0] = '\0';
            s_bi4umd_page = Bi4umdPage::Radio;
            buildHomeContent();
        } else if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) {
            if (s_menu_page == MenuPage::Main) {
                s_menu_active = false;
                s_menu_message[0] = '\0';
                s_bi4umd_page = Bi4umdPage::Radio;
                buildHomeContent();
            } else if (s_menu_page == MenuPage::Cw) {
                s_cw_exit_requested = true;
            } else if (s_menu_page == MenuPage::Map) {
                s_map_exit_requested = true;
            } else if (s_menu_page == MenuPage::Sstv) {
                s_sstv_exit_requested = true;
            } else if (s_menu_page == MenuPage::AprsList ||
                       s_menu_page == MenuPage::AprsGps) {
                leaveAprsDetailMenu();
            } else {
                activateMainMenu();
            }
        }
        return;
    }

    if (s_bi4umd_page == Bi4umdPage::Radio) {
        if (pressed(DISPLAY_HW_KEY_UP)) bi4umdSettingsVolumeUp(nullptr);
        if (pressed(DISPLAY_HW_KEY_DOWN)) bi4umdSettingsVolumeDown(nullptr);
        if (pressed(DISPLAY_HW_KEY_CONFIRM)) bi4umdOpenMainMenu(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdShowMusicPage(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdShowSettingsPage(nullptr);
    } else if (s_bi4umd_page == Bi4umdPage::Music) {
        if (pressed(DISPLAY_HW_KEY_UP)) bi4umdMusicVolumeUp(nullptr);
        if (pressed(DISPLAY_HW_KEY_DOWN)) bi4umdMusicVolumeDown(nullptr);
        if (pressed(DISPLAY_HW_KEY_CONFIRM)) bi4umdMusicToggle(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdMusicPrev(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdMusicNext(nullptr);
    } else if (s_bi4umd_page == Bi4umdPage::MusicList) {
        const size_t count = PLAYLIST_Count();
        if (count > 0u && pressed(DISPLAY_HW_KEY_UP)) {
            s_music_hw_index = s_music_hw_index == 0u ? count - 1u : s_music_hw_index - 1u;
            rebuildBi4umdMusicList();
        }
        if (count > 0u && pressed(DISPLAY_HW_KEY_DOWN)) {
            s_music_hw_index = (s_music_hw_index + 1u) % count;
            rebuildBi4umdMusicList();
        }
        if (count > 0u && pressed(DISPLAY_HW_KEY_CONFIRM) &&
            PLAYLIST_PlayIndex(s_music_hw_index)) {
            bi4umdShowMusicPage(nullptr);
        }
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdShowMusicPage(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) {
            (void)bi4umdScanSdMusic();
            rebuildBi4umdMusicList();
        }
    } else if (s_bi4umd_page == Bi4umdPage::Sensors) {
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdShowSettingsPage(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdShowRadioPage(nullptr);
    } else if (s_bi4umd_page == Bi4umdPage::I2cScan) {
        if (pressed(DISPLAY_HW_KEY_CONFIRM)) bi4umdRunI2cScan(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdShowSettingsPage(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdShowRadioPage(nullptr);
    } else if (s_bi4umd_page == Bi4umdPage::Settings) {
        if (pressed(DISPLAY_HW_KEY_UP)) bi4umdSettingsVolumeUp(nullptr);
        if (pressed(DISPLAY_HW_KEY_DOWN)) bi4umdSettingsVolumeDown(nullptr);
        if (pressed(DISPLAY_HW_KEY_CONFIRM) || pressed(DISPLAY_HW_KEY_SOFT_LEFT)) {
            bi4umdShowSensorsPage(nullptr);
        }
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdShowRadioPage(nullptr);
    } else if (s_bi4umd_page == Bi4umdPage::Debug) {
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT)) bi4umdShowSettingsPage(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) bi4umdShowRadioPage(nullptr);
    } else {
        if (pressed(DISPLAY_HW_KEY_UP)) bi4umdSettingsVolumeUp(nullptr);
        if (pressed(DISPLAY_HW_KEY_DOWN)) bi4umdSettingsVolumeDown(nullptr);
        if (pressed(DISPLAY_HW_KEY_CONFIRM)) bi4umdOpenMainMenu(nullptr);
        if (pressed(DISPLAY_HW_KEY_SOFT_LEFT) || pressed(DISPLAY_HW_KEY_SOFT_RIGHT)) {
            bi4umdShowRadioPage(nullptr);
        }
    }
#endif
}

void processMenuInput(uint32_t now)
{
    if (s_cw_exit_requested) {
        s_cw_exit_requested = false;
        s_menu_active = false;
        s_menu_message[0] = '\0';
#if NRL_BOARD_IS_BI4UMD_FAMILY
        s_cw_show_score = false;
        s_bi4umd_page = Bi4umdPage::Radio;
#endif
        buildHomeContent();
        return;
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_map_exit_requested) {
        s_map_exit_requested = false;
        s_menu_message[0] = '\0';
        if (s_bi4umd_map_from_settings) {
            s_bi4umd_map_from_settings = false;
            s_menu_active = false;
            s_bi4umd_page = Bi4umdPage::Settings;
            buildBi4umdSettingsContent();
        } else {
            s_bi4umd_page = Bi4umdPage::Radio;
            activateMainMenu();
        }
        return;
    }
    if (s_sstv_exit_requested) {
        s_sstv_exit_requested = false;
        (void)SSTV_SERVICE_StopRx();
        s_sstv_rx_view = false;
        s_menu_active = false;
        s_menu_message[0] = '\0';
        if (s_bi4umd_sstv_from_settings) {
            s_bi4umd_sstv_from_settings = false;
            s_bi4umd_page = Bi4umdPage::Settings;
            buildBi4umdSettingsContent();
        } else {
            s_menu_active = true;
            s_bi4umd_page = Bi4umdPage::Radio;
            activateMainMenu();
        }
        return;
    }
#endif
    if (s_menu_open_requested) {
        s_menu_open_requested = false;
#if NRL_BOARD_IS_BI4UMD_FAMILY
        if (s_menu_page == MenuPage::Sstv) {
            (void)SSTV_SERVICE_StopRx();
            s_sstv_rx_view = false;
        }
        STATUS_IO_SetSoftPtt(false);
        s_bi4umd_page = Bi4umdPage::Radio;
        s_bi4umd_aprs_from_settings = false;
        s_bi4umd_map_from_settings = false;
#elif NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
        if (s_menu_page == MenuPage::Sstv) {
            (void)SSTV_SERVICE_StopRx();
        }
#endif
        s_menu_nav_pending = 0;
        s_menu_confirm_pending = 0u;
        s_menu_message[0] = '\0';
        activateMainMenu();
    }
    if (!s_menu_active) return;

    const int nav = s_menu_nav_pending;
    s_menu_nav_pending = 0;
    if (nav != 0) {
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
        if (s_menu_page == MenuPage::Sstv) {
            if (nav > 0) {
                // VOL+ toggles between the local microphone and decoded NRL
                // downlink PCM, resetting only the header detector. The last
                // frame remains visible until VOL- or a new VIS header.
                s_gezipai_sstv_source =
                    s_gezipai_sstv_source == SSTV_SOURCE_MIC
                        ? SSTV_SOURCE_NRL : SSTV_SOURCE_MIC;
                (void)SSTV_SERVICE_StartRx(s_gezipai_sstv_source);
            } else {
                // VOL- clears the picture but leaves the selected input route
                // and decoder running, ready for the next frame.
                (void)SSTV_SERVICE_ClearRxImage();
            }
            refreshGezipaiSstvRx();
        } else
#endif
        {
            const size_t count = menuItemCount();
            const int steps = nav > 0 ? nav : -nav;
            for (int i = 0; i < steps; ++i) {
                if (nav > 0) { // VOL+ = up
                    s_menu_index = s_menu_index == 0u ? count - 1u : s_menu_index - 1u;
                } else {       // VOL- = down
                    s_menu_index = (s_menu_index + 1u) % count;
                }
            }
            buildMenuUi();
        }
    }

    if (s_menu_confirm_pending != 0u) {
        s_menu_confirm_pending = 0u;
        if (s_menu_page == MenuPage::Main) confirmMainMenu();
        else if (s_menu_page == MenuPage::Language) confirmLanguageMenu();
        else if (s_menu_page == MenuPage::About) activateMainMenu();
        else if (s_menu_page == MenuPage::Aprs) confirmAprsMenu();
        else if (s_menu_page == MenuPage::AprsSettings) confirmAprsSettingsMenu();
        else if (s_menu_page == MenuPage::AprsList) {
            leaveAprsDetailMenu();
        }
        else if (s_menu_page == MenuPage::AprsGps) {
            leaveAprsDetailMenu();
        }
        else if (s_menu_page == MenuPage::FmoServers) confirmFmoServersMenu();
        else if (s_menu_page == MenuPage::DmrTgs) confirmDmrTgsMenu();
        else if (s_menu_page == MenuPage::DmrServers) confirmDmrServersMenu();
        else if (s_menu_page == MenuPage::Signaling) confirmSignalingMenu();
        else if (s_menu_page == MenuPage::Ctcss) confirmCtcssMenu();
        else if (s_menu_page == MenuPage::Mdc) confirmProtocolMenu(true);
        else if (s_menu_page == MenuPage::Dtmf) confirmProtocolMenu(false);
        else if (s_menu_page == MenuPage::Sstv) {
#if NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
            (void)SSTV_SERVICE_StopRx();
            activateMainMenu();
#endif
        }
        else if (s_menu_page == MenuPage::Map) {
            // Touch-driven page: confirm would fall through to the OTA branch.
        }
        else confirmOtaMenu();
    }
    if (!s_menu_active) return;

    if (s_menu_message[0] != '\0' && static_cast<int32_t>(now - s_menu_message_until_ms) >= 0) {
        s_menu_message[0] = '\0';
        buildMenuUi();
    }

    if (s_menu_page == MenuPage::Ota &&
        (s_menu_ota_refresh_ms == 0u || now - s_menu_ota_refresh_ms >= 250u)) {
        s_menu_ota_refresh_ms = now;
        const NrlOtaStatus *ota = otaUiSnapshot();
        if (ota == nullptr) {
            setMenuMessage(menuText("OTA STATUS UNAVAILABLE", "OTA状态不可用"));
            buildMenuUi();
            return;
        }
        if (ota->checking || ota->last_check_ms != s_menu_ota_check_baseline_ms) {
            s_menu_ota_requested = false;
        }
        char state[sizeof(s_menu_ota_state)] = {};
        int used = snprintf(state, sizeof(state), "%u|%u|%u|%u|%lu|%u|%s|%s",
                            ota->checking ? 1u : 0u, ota->updating ? 1u : 0u,
                            static_cast<unsigned>(ota->release_count),
                              s_menu_ota_requested ? 1u : 0u,
                              static_cast<unsigned long>(ota->update_size),
                              static_cast<unsigned>(ota->update_percent),
                              ota->latest_version, ota->last_error);
        for (size_t i = 0; i < ota->release_count && used > 0 &&
                           static_cast<size_t>(used) < sizeof(state) - 2u; ++i) {
            used += snprintf(state + used, sizeof(state) - static_cast<size_t>(used),
                             "|%s", ota->releases[i].version);
        }
        if (strncmp(state, s_menu_ota_state, sizeof(s_menu_ota_state)) != 0) {
            snprintf(s_menu_ota_state, sizeof(s_menu_ota_state), "%s", state);
            if (s_menu_index > ota->release_count) s_menu_index = 0u;
            buildMenuUi();
        }
    }

    // Keep the APRS station page live: redraw when a packet lands and every
    // few seconds anyway so the age column ticks.
    if (s_menu_page == MenuPage::AprsList) {
        const uint32_t revision = APRS_SERVICE_GetStationRevision();
        if (revision != s_menu_aprs_revision ||
            s_menu_aprs_refresh_ms == 0u || now - s_menu_aprs_refresh_ms >= 3000u) {
            s_menu_aprs_revision = revision;
            s_menu_aprs_refresh_ms = now;
            buildMenuUi();
        }
    }
    if (s_menu_page == MenuPage::AprsGps &&
        (s_menu_aprs_refresh_ms == 0u || now - s_menu_aprs_refresh_ms >= 1000u)) {
        s_menu_aprs_refresh_ms = now;
        buildMenuUi();
    }
    if (s_menu_page == MenuPage::Cw) {
        static uint32_t shown_cw_revision = UINT32_MAX;
        CwSnapshot cw{};
        CW_SERVICE_GetSnapshot(&cw);
        // Never rebuild under a held straight key: the pressed widget would be
        // destroyed mid-press and the release event lost.
        if (!s_cw_key_down && cw.revision != shown_cw_revision) {
            shown_cw_revision = cw.revision;
            buildMenuUi();
        }
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_menu_page == MenuPage::Map) {
        refreshMapMenu();
    }
    if (s_menu_page == MenuPage::Sstv) {
        if (s_sstv_rx_view) {
            refreshBi4umdSstvRx();
            return;
        }
        SstvSnapshot snap{};
        SSTV_SERVICE_GetSnapshot(&snap);
        if (snap.revision != s_sstv_rev) {
            // Progress/state changed mid-transmission: repaint the page so the
            // status line and SEND/STOP button track the service.
            buildMenuUi();
        }
    }
#elif NRL_BOARD == NRL_BOARD_GEZIPAI || NRL_BOARD == NRL_BOARD_GEZIPAI_4G
    if (s_menu_page == MenuPage::Sstv) {
        refreshGezipaiSstvRx();
    }
#endif
}

// ---------------------------------------------------------------------------
// FMO QSO 来电弹屏：顶层 overlay 盖在主屏/菜单之上，PTT 短按接听、长按拒绝
//（按键劫持在 status_io.cpp 的 updatePtt 里）。

lv_obj_t *s_qso_overlay = nullptr;
lv_obj_t *s_qso_overlay_peer = nullptr;
lv_obj_t *s_qso_overlay_hint = nullptr;
bool s_qso_overlay_visible = false;
char s_qso_overlay_shown[64] = {};

void ensureQsoOverlay()
{
    if (s_qso_overlay != nullptr) return;
    s_qso_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_qso_overlay);
    lv_obj_set_size(s_qso_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_qso_overlay, lv_color_hex(kColorBg), 0);
    lv_obj_set_style_bg_opa(s_qso_overlay, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_qso_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(s_qso_overlay);
    lv_label_set_text(title, menuText("INCOMING FMO CALL", "FMO 来电"));
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(kColorFmo), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    s_qso_overlay_peer = lv_label_create(s_qso_overlay);
    lv_obj_set_style_text_font(s_qso_overlay_peer, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_qso_overlay_peer, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(s_qso_overlay_peer, LV_ALIGN_CENTER, 0, -10);

    s_qso_overlay_hint = lv_label_create(s_qso_overlay);
    lv_obj_set_style_text_color(s_qso_overlay_hint, lv_color_hex(kColorSub), 0);
    lv_obj_align(s_qso_overlay_hint, LV_ALIGN_BOTTOM_MID, 0, -40);
}

void updateFmoQsoOverlay()
{
    FmoQsoSnapshot qso = {};
    FMO_QSO_GetSnapshot(&qso);
    if (qso.phase == FMO_QSO_PHASE_IN_RING) {
        ensureQsoOverlay();
        char text[sizeof(s_qso_overlay_shown)];
        snprintf(text, sizeof(text), "%s|%s", qso.peer,
                 menuText("PRESS=ANSWER HOLD=REJECT", "短按接听 长按拒绝"));
        if (strncmp(text, s_qso_overlay_shown, sizeof(s_qso_overlay_shown)) != 0) {
            snprintf(s_qso_overlay_shown, sizeof(s_qso_overlay_shown), "%s", text);
            lv_label_set_text(s_qso_overlay_peer, qso.peer);
            lv_label_set_text(s_qso_overlay_hint, text + strlen(qso.peer) + 1u);
        }
        if (!s_qso_overlay_visible) {
            s_qso_overlay_visible = true;
            lv_obj_remove_flag(s_qso_overlay, LV_OBJ_FLAG_HIDDEN);
        }
    } else if (s_qso_overlay_visible) {
        s_qso_overlay_visible = false;
        s_qso_overlay_shown[0] = '\0';
        lv_obj_add_flag(s_qso_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

} // namespace

//================================ Public API =================================

extern "C" void Display_MenuOpen(void)
{
    s_menu_active = true;
    s_menu_open_requested = true;
}

extern "C" bool Display_MenuIsActive(void)
{
    return s_menu_active;
}

extern "C" void Display_MenuNavigate(const int direction)
{
    if (!s_menu_active || direction == 0) return;
    if (s_menu_page == MenuPage::Cw) {
        CW_SERVICE_InputElement(direction > 0 ? CW_ELEMENT_DAH : CW_ELEMENT_DIT);
        return;
    }
    // Map page pans/zooms by touch only; VOL swipe would rebuild it.
    if (s_menu_page == MenuPage::Map) return;
    // BI4UMD SSTV is touch-driven. Gezipai queues VOL+/- here so the display
    // task can safely switch the MIC/NRL audio-router source.
#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_menu_page == MenuPage::Sstv) return;
#endif
    int pending = s_menu_nav_pending + (direction > 0 ? 1 : -1);
    if (pending > 8) pending = 8;
    if (pending < -8) pending = -8;
    s_menu_nav_pending = pending;
}

extern "C" void Display_MenuConfirm(void)
{
    const unsigned pending = s_menu_confirm_pending;
    if (s_menu_active && pending < 4u) {
        s_menu_confirm_pending = pending + 1u;
    }
}

extern "C" void Display_HardwareKeyPress(const enum DisplayHardwareKey key)
{
    if (key < DISPLAY_HW_KEY_UP || key > DISPLAY_HW_KEY_SOFT_RIGHT) return;
    __atomic_fetch_or(&s_hw_key_pending, 1u << static_cast<unsigned>(key), __ATOMIC_RELEASE);
}

extern "C" bool Display_CwIsActive(void)
{
    return s_menu_active && s_menu_page == MenuPage::Cw;
}

extern "C" void Display_CwExit(void)
{
    if (!Display_CwIsActive()) return;
    s_cw_exit_requested = true;
}

extern "C" void Display_Init(void)
{
    if (s_ready) {
        return;
    }
    if (!initPanel()) {
        return;
    }
    if (!initLvgl()) {
        return;
    }
    s_font_aprs_16 = lv_font_montserrat_16;
    s_font_aprs_16.fallback = &lv_font_cjk_16;
    s_font_server_14 = lv_font_montserrat_14;
    s_font_server_14.fallback = &lv_font_cjk_16;
    loadMenuLanguage();
#if NRL_BOARD_IS_BI4UMD_FAMILY
    s_font_music_20 = lv_font_montserrat_20;
    s_font_music_20.fallback = &lv_font_cjk_16;
#endif
#if NRL_DISPLAY_BUS_RGB
    initTouch();
#elif NRL_BOARD_IS_BI4UMD_FAMILY
    initBi4umdTouch();
#endif

    initBatteryAdc();
    s_battery_mv = readBatteryMv();

    if (s_provisioning_mode) {
        buildProvisioningUi();
        refreshProvisioningUi();
    } else {
        buildUi();
    }
    lv_refr_now(nullptr);  // paint the first frame before the backlight is lit

#if NRL_BOARD_IS_BI4UMD_FAMILY
    BI4UMD_Display_SetBacklight(true);
#elif NRL_PIN_DISPLAY_BL >= 0
    gpio_set_level(static_cast<gpio_num_t>(NRL_PIN_DISPLAY_BL), 1);
#endif
    s_ready = true;
    ESP_LOGI(TAG,"[LCD] display ready");
}

extern "C" bool Display_IsReady(void) { return s_ready; }

extern "C" void Display_Poll(void)
{
    if (!s_ready) {
        return;
    }

    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    if (s_provisioning_mode) {
        if (s_last_refresh_ms == 0u || (now - s_last_refresh_ms) >= kRefreshIntervalMs) {
            s_last_refresh_ms = now;
            refreshProvisioningUi();
        }
        lv_timer_handler();
        return;
    }
#if NRL_BOARD_IS_BI4UMD_FAMILY
    processSwipeNav();
#endif
    processBh4tdvRfHardwareKeys();
    processMenuInput(now);
    updateFmoQsoOverlay();
    if (s_last_battery_ms == 0u || (now - s_last_battery_ms) >= kBatteryIntervalMs) {
        s_last_battery_ms = now;
        s_battery_mv = readBatteryMv();
    }
    if (s_menu_active) {
        // The menu replaces only the centre content; keep both persistent bars
        // live so network, volume, battery and IP state remain current.
        refreshIp();
        refreshVolume();
        if (s_last_refresh_ms == 0u || (now - s_last_refresh_ms) >= kRefreshIntervalMs) {
            s_last_refresh_ms = now;
            refreshWifi();
            refreshRadioRssi();
            refreshRfConfig();
            refreshBattery();
            refreshCpu();
            refreshGpsStatus();
        }
        lv_timer_handler();
        return;
    }

#if NRL_BOARD_IS_BI4UMD_FAMILY
    if (s_bi4umd_page != Bi4umdPage::Radio) {
        if (s_bi4umd_page == Bi4umdPage::Music) {
            refreshBi4umdMusic();
        } else if (s_bi4umd_page == Bi4umdPage::Sensors &&
                   (s_last_refresh_ms == 0u ||
                    (now - s_last_refresh_ms) >= kRefreshIntervalMs)) {
            refreshBi4umdSensors();
        } else if (s_bi4umd_page == Bi4umdPage::I2cScan) {
            refreshBi4umdI2cScan();
        }
        refreshIp();
        refreshVolume();
        if (s_last_refresh_ms == 0u || (now - s_last_refresh_ms) >= kRefreshIntervalMs) {
            s_last_refresh_ms = now;
            refreshWifi();
            refreshRadioRssi();
            refreshRfConfig();
            refreshBattery();
            refreshCpu();
            refreshGpsStatus();
        }
        lv_timer_handler();
        return;
    }
#endif

    // The caller caption, IP bar and volume readout react to PTT / button
    // presses, so refresh them every poll for snappy feedback. setLabel()
    // still only redraws when the text actually changed. The server-name
    // rows and the notice/APRS row are slow-moving status text; 1 Hz is
    // plenty and keeps the per-poll cost down.
    refreshCaller();
    refreshIp();
    refreshVolume();

    if (s_last_refresh_ms == 0u || (now - s_last_refresh_ms) >= kRefreshIntervalMs) {
        s_last_refresh_ms = now;
#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
        refreshServerLines();
#endif
        refreshOtaNotice();
        refreshClock();
        refreshWifi();
        refreshRadioRssi();
        refreshRfConfig();
        refreshBattery();
        refreshCpu();
        refreshGpsStatus();
    }

    lv_timer_handler();
}

extern "C" int Display_GetBatteryRawMv(void)
{
    return readBatteryRawMv();
}

extern "C" void Display_SetProvisioningMode(bool enabled)
{
    if (s_provisioning_mode == enabled) {
        return;
    }
    s_provisioning_mode = enabled;
    s_last_refresh_ms = 0u;
    if (!s_ready) {
        return;
    }
    if (enabled) {
        buildProvisioningUi();
        refreshProvisioningUi();
    } else {
        buildUi();
    }
    lv_refr_now(nullptr);
}

extern "C" int Display_GetBatteryCalibratedMv(void)
{
    return applyBatteryCalibration(readBatteryRawMv());
}

// CJK font engine switching exists only on the S31 800x480 panel.
extern "C" bool Display_SetCjkFontEngine(int) { return false; }
extern "C" int Display_GetCjkFontEngine(void) { return DISPLAY_CJK_FONT_BITMAP; }

// Framebuffer benchmark exists only on the S31 RGB panel.
extern "C" long Display_FramebufferBenchMBps(void) { return -1; }

#elif NRL_BOARD != NRL_BOARD_S31_KORVO && NRL_BOARD != NRL_BOARD_ESP_MOSAICO

namespace {

// Headless boards poll the battery over APRS/AT on demand; cache the reading
// briefly so every caller does not pay the 16-sample ADC burst.
int readBatteryMvCached()
{
    static unsigned long s_last_read_ms = 0UL;
    static int s_cached_mv = 0;
    const unsigned long now = (unsigned long)(esp_timer_get_time() / 1000ULL);
    if (s_last_read_ms == 0UL || (now - s_last_read_ms) >= 1000UL) {
        s_last_read_ms = now;
        s_cached_mv = readBatteryMv();
    }
    return s_cached_mv;
}

} // namespace

extern "C" void Display_Init(void) { initBatteryAdc(); }
extern "C" bool Display_IsReady(void) { return false; }
extern "C" void Display_Poll(void) {}
extern "C" void Display_SetProvisioningMode(bool) {}
extern "C" void Display_MenuOpen(void) {}
extern "C" bool Display_MenuIsActive(void) { return false; }
extern "C" void Display_MenuNavigate(int) {}
extern "C" void Display_MenuConfirm(void) {}
extern "C" void Display_HardwareKeyPress(enum DisplayHardwareKey) {}
extern "C" bool Display_CwIsActive(void) { return false; }
extern "C" void Display_CwExit(void) {}
extern "C" int Display_GetBatteryRawMv(void) { return readBatteryRawMv(); }
extern "C" int Display_GetBatteryCalibratedMv(void) { return readBatteryMvCached(); }
extern "C" bool Display_SetCjkFontEngine(int) { return false; }
extern "C" int Display_GetCjkFontEngine(void) { return DISPLAY_CJK_FONT_BITMAP; }
extern "C" long Display_FramebufferBenchMBps(void) { return -1; }

#endif
