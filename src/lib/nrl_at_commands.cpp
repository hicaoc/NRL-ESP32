#include "nrl_at_commands.h"

#include "audio/audio_router.h"
#include "heap_report.h"
#include "nrl_audio_bridge.h"
#include "nrl_net_compat.h"
#include "nrl_psram.h"
#include "nrl_version.h"

#include "driver/audio_passthrough.h"
#include "driver/board_pins.h"
#include "driver/display.h"
#include "driver/es8311.h"
#include "driver/es8389.h"
#include "driver/external_radio.h"
#include "driver/gps_serial.h"
#include "driver/serial_port_config.h"
#include "driver/vox.h"
#include "services/ai_assistant.h"
#include "services/aprs_service.h"
#include "services/cellular_ml307_service.h"
#include "services/display_notice.h"
#include "services/espnow_link.h"
#include "services/comm_mode.h"
#include "services/dmr_directory.h"
#include "services/dmr_service.h"
#include "services/fmo_service.h"
#include "services/fmo_qso.h"
#include "services/fmo_station_broadcast.h"
#include "services/fmo_station_broadcast_core.h"
#include "services/video_call.h"
#include "services/music_player.h"
#include "services/music_playlist.h"
#include "services/radio_favorites.h"
#include "services/nanny.h"
#include "services/ota_service.h"
#include "services/radio_config.h"
#include "services/storage_service.h"
#include "services/signaling_service.h"
#include "services/cw_service.h"
#include "services/sstv_service.h"
#include "driver/sci_serial.h"
#include "driver/sr110u.h"
#include "app/main_loop_profile.h"

#include <esp_log.h>
#include <esp_partition.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <lwip/sockets.h>

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char *TAG = "NRL";

namespace {

template <typename T>
class PsramScratch {
public:
    explicit PsramScratch(const size_t count = 1u)
    {
        ptr_ = static_cast<T *>(heap_caps_calloc(count, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (ptr_ == nullptr) {
            ptr_ = static_cast<T *>(heap_caps_calloc(count, sizeof(T), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
    }
    ~PsramScratch()
    {
        if (ptr_ != nullptr) {
            heap_caps_free(ptr_);
        }
    }
    PsramScratch(const PsramScratch &) = delete;
    PsramScratch &operator=(const PsramScratch &) = delete;
    T *get() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
private:
    T *ptr_ = nullptr;
};

StaticSemaphore_t s_top_mutex_buf;
SemaphoreHandle_t s_top_mutex = nullptr;
SemaphoreHandle_t ensureTopMutex()
{
    if (s_top_mutex == nullptr) {
        s_top_mutex = xSemaphoreCreateMutexStatic(&s_top_mutex_buf);
    }
    return s_top_mutex;
}

// value is sized for AT+RADIOADD=<name>,<url> (48-byte name + 200-byte URL).
struct AtCommand {
    char command[32];
    char value[256];
};

bool replyContainsError(const NrlAtCommandResult *result)
{
    if (result == nullptr) return true;
    static constexpr char kErrorMarker[] = "AT+ERR=";
    constexpr size_t marker_size = sizeof(kErrorMarker) - 1u;
    for (size_t i = 0; i + marker_size <= result->payload_size; ++i) {
        if (memcmp(result->payload + i, kErrorMarker, marker_size) == 0) return true;
    }
    return false;
}

class SerialAtDisplayNotice {
public:
    SerialAtDisplayNotice(NrlAtCommandSource source, bool query, NrlAtCommandResult *result)
        : enabled_(source == NRL_AT_SOURCE_SERIAL && !query), result_(result) {}

    ~SerialAtDisplayNotice()
    {
        if (!enabled_) return;
        const bool ok = result_ != nullptr && result_->should_reply && !replyContainsError(result_);
        DISPLAY_NOTICE_Post(ok ? "AT COMMAND APPLIED" : "AT COMMAND FAILED",
                            ok ? DISPLAY_NOTICE_SUCCESS : DISPLAY_NOTICE_ERROR,
                            4000u);
    }

private:
    bool enabled_;
    NrlAtCommandResult *result_;
};

static bool stringEqualsIgnoreCase(const char *lhs, const char *rhs)
{
    if (lhs == nullptr || rhs == nullptr) {
        return false;
    }

    while (*lhs != '\0' && *rhs != '\0') {
        if (toupper(static_cast<unsigned char>(*lhs)) != toupper(static_cast<unsigned char>(*rhs))) {
            return false;
        }
        ++lhs;
        ++rhs;
    }

    return *lhs == '\0' && *rhs == '\0';
}

static void trimText(char *text)
{
    if (text == nullptr) {
        return;
    }

    size_t start = 0u;
    while (text[start] == ' ' || text[start] == '\t' || text[start] == '\r' || text[start] == '\n') {
        ++start;
    }
    if (start > 0u) {
        memmove(text, text + start, strlen(text + start) + 1u);
    }

    size_t len = strlen(text);
    while (len > 0u) {
        const char ch = text[len - 1u];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') {
            break;
        }
        text[--len] = '\0';
    }
}

static bool appendReplyBytes(uint8_t *payload,
                             const size_t capacity,
                             size_t *used,
                             const void *src,
                             const size_t src_size)
{
    if (payload == nullptr || used == nullptr || src == nullptr || *used + src_size > capacity) {
        return false;
    }

    memcpy(payload + *used, src, src_size);
    *used += src_size;
    return true;
}

static bool appendReplyLine(uint8_t *payload,
                            const size_t capacity,
                            size_t *used,
                            const char *line)
{
    static const char kCrLf[] = "\r\n";
    return appendReplyBytes(payload, capacity, used, line, strlen(line)) &&
           appendReplyBytes(payload, capacity, used, kCrLf, 2u);
}

static bool appendKeyValueLine(uint8_t *payload,
                               const size_t capacity,
                               size_t *used,
                               const char *key,
                               const char *value)
{
    static const char kPrefix[] = "AT+";
    static const char kEquals[] = "=";
    static const char kCrLf[] = "\r\n";
    if (key == nullptr || value == nullptr) return false;
    return appendReplyBytes(payload, capacity, used, kPrefix, sizeof(kPrefix) - 1u) &&
           appendReplyBytes(payload, capacity, used, key, strlen(key)) &&
           appendReplyBytes(payload, capacity, used, kEquals, sizeof(kEquals) - 1u) &&
           appendReplyBytes(payload, capacity, used, value, strlen(value)) &&
           appendReplyBytes(payload, capacity, used, kCrLf, sizeof(kCrLf) - 1u);
}

static bool appendKeyValueLineIfFits(uint8_t *payload,
                                     const size_t capacity,
                                     size_t *used,
                                     const char *key,
                                     const char *value)
{
    if (key == nullptr || value == nullptr || used == nullptr) return false;
    const size_t need = 3u + strlen(key) + 1u + strlen(value) + 2u; // AT+ key = value CRLF
    if (*used + need > capacity) return false;
    return appendKeyValueLine(payload, capacity, used, key, value);
}

static bool appendUnsignedLine(uint8_t *payload,
                               const size_t capacity,
                               size_t *used,
                               const char *key,
                               const unsigned value)
{
    char line[96];
    snprintf(line, sizeof(line), "AT+%s=%u", key, value);
    return appendReplyLine(payload, capacity, used, line);
}

static void formatMicPcmGain(const uint16_t gain_milli, char *out, const size_t out_size)
{
    if (out == nullptr || out_size == 0u) return;
    snprintf(out, out_size, "%u.%03u",
             static_cast<unsigned>(gain_milli / 1000u),
             static_cast<unsigned>(gain_milli % 1000u));
    size_t len = strlen(out);
    while (len > 2u && out[len - 1u] == '0' && out[len - 2u] != '.') {
        out[--len] = '\0';
    }
}

static bool parseMicPcmGain(const char *text, uint16_t *out_milli)
{
    if (text == nullptr || out_milli == nullptr || text[0] == '\0') return false;
    char *end = nullptr;
    const float gain = strtof(text, &end);
    if (end == text || end == nullptr || *end != '\0' || !isfinite(gain) ||
        gain < 0.1f || gain > 5.0f) {
        return false;
    }
    const long milli = lroundf(gain * 1000.0f);
    if (milli < 100l || milli > 5000l) return false;
    *out_milli = static_cast<uint16_t>(milli);
    return true;
}

static const char *ipText(const uint32_t value, char *buffer, const size_t buffer_size)
{
    if (buffer == nullptr || buffer_size == 0u) {
        return "";
    }
    nrlIpToString(value, buffer, buffer_size);
    return buffer;
}

static uint32_t currentWifiIpValue(const uint32_t configured_value,
                                   const uint32_t dhcp_value,
                                   const bool use_dhcp_value)
{
    if (use_dhcp_value) {
        return dhcp_value;
    }
    return configured_value;
}

static void formatSciConfig(const SciSerialConfig &sci, char *buffer, const size_t buffer_size)
{
    if (buffer == nullptr || buffer_size == 0u) {
        return;
    }
    snprintf(buffer,
             buffer_size,
             "%lu,%u,%c,%u",
             static_cast<unsigned long>(sci.baud),
             static_cast<unsigned>(sci.data_bits),
             sci.parity,
             static_cast<unsigned>(sci.stop_bits));
}

// Format a secret (e.g. WiFi password) for AT replies: never echo plaintext,
// only report its length.
static void formatMaskedSecret(const char *text, char *buffer, const size_t buffer_size)
{
    if (buffer == nullptr || buffer_size == 0u) {
        return;
    }
    const size_t len = (text != nullptr) ? strlen(text) : 0u;
    if (len == 0u) {
        snprintf(buffer, buffer_size, "(empty)");
    } else {
        snprintf(buffer, buffer_size, "****** (%u chars)", static_cast<unsigned>(len));
    }
}

static bool appendSupportedAtList(uint8_t *payload,
                                  const size_t capacity,
                                  size_t *used)
{
    const ExternalRadioConfig *config = EXTERNAL_RADIO_GetConfig();
    char sci_config[32] = "9600,8,N,1";
    char uart1_io[24] = "0,0";
    char uart2_io[24] = "0,0";
    char uart2_config[32] = "9600,8,N,1";
    char hp_drive[4] = "OFF";
    char ptt_mode[8] = "NRL";
    char wifi_ip[16] = "0.0.0.0";
    char mic_pcm_gain[16] = "1.0";
    char aprs_status[8] = "OFF";
    char aprs_net[8] = "OFF";
    char aprs_tx[8] = "OFF";
    char aprs_rx[8] = "OFF";
    char aprs_auto[8] = "OFF";
    char aprs_fixed[8] = "OFF";
    char aprs_server[88] = "";
    char aprs_ssid[8] = "0";
    char aprs_symbol[4] = "/I";
    char aprs_interval[8] = "60";
    char aprs_pos[40] = "";
#if NRL_HAS_SIGNALING
    char mdc_packet[16] = "";
#endif
    if (config != nullptr) {
        formatSciConfig(config->sci, sci_config, sizeof(sci_config));
        snprintf(hp_drive, sizeof(hp_drive), "%s", config->hp_drive_enabled ? "ON" : "OFF");
        const uint8_t mode = ESPNOW_LINK_GetPttMode();
        snprintf(ptt_mode, sizeof(ptt_mode), "%s",
                 mode == 2u ? "FMO" : mode == 1u ? "ESPNOW" : "NRL");
        const bool show_dhcp_values = config->wifi_dhcp_enabled && nrlWifiStaConnected();
        ipText(currentWifiIpValue(config->wifi_ip, nrlWifiStaIp(), show_dhcp_values), wifi_ip, sizeof(wifi_ip));
        formatMicPcmGain(config->mic_pcm_gain_milli, mic_pcm_gain, sizeof(mic_pcm_gain));
    }
    SerialPortConfig serial{};
    SERIAL_PORT_CONFIG_Get(&serial);
    snprintf(uart1_io, sizeof(uart1_io), "%d,%d", serial.uart1_rx_pin, serial.uart1_tx_pin);
    snprintf(uart2_io, sizeof(uart2_io), "%d,%d", serial.uart2_rx_pin, serial.uart2_tx_pin);
    snprintf(uart2_config, sizeof(uart2_config), "%lu,%u,%c,%u",
             static_cast<unsigned long>(serial.uart2_baud),
             static_cast<unsigned>(serial.uart2_data_bits), serial.uart2_parity,
             static_cast<unsigned>(serial.uart2_stop_bits));
    AprsConfig aprs{};
    APRS_SERVICE_GetConfig(&aprs);
    snprintf(aprs_status, sizeof(aprs_status), "%s", aprs.enabled ? "ON" : "OFF");
    snprintf(aprs_net, sizeof(aprs_net), "%s", aprs.net_enabled ? "ON" : "OFF");
    snprintf(aprs_tx, sizeof(aprs_tx), "%s", aprs.rf_tx_enabled ? "ON" : "OFF");
    snprintf(aprs_rx, sizeof(aprs_rx), "%s", aprs.rf_rx_enabled ? "ON" : "OFF");
    snprintf(aprs_auto, sizeof(aprs_auto), "%s", aprs.auto_interval ? "ON" : "OFF");
    snprintf(aprs_fixed, sizeof(aprs_fixed), "%s",
             aprs.fixed_beacon_without_gps ? "ON" : "OFF");
    snprintf(aprs_server, sizeof(aprs_server), "%s:%u",
             aprs.server_host, static_cast<unsigned>(aprs.server_port));
    snprintf(aprs_ssid, sizeof(aprs_ssid), "%u", static_cast<unsigned>(aprs.ssid));
    snprintf(aprs_symbol, sizeof(aprs_symbol), "%c%c", aprs.symbol_table, aprs.symbol_code);
    snprintf(aprs_interval, sizeof(aprs_interval), "%u",
             static_cast<unsigned>(aprs.beacon_interval_s));
    {
        char lat[16] = {};
        char lon[16] = {};
        APRS_SERVICE_FormatAprsCoord(static_cast<double>(aprs.default_lat_e6) / 1e6,
                                     true, lat, sizeof(lat));
        APRS_SERVICE_FormatAprsCoord(static_cast<double>(aprs.default_lon_e6) / 1e6,
                                     false, lon, sizeof(lon));
        snprintf(aprs_pos, sizeof(aprs_pos), "%s,%s", lat, lon);
    }
#if NRL_HAS_SIGNALING
    SignalingConfig sig{};
    SIGNALING_GetConfig(&sig);
    snprintf(mdc_packet, sizeof(mdc_packet), "%02X,%02X,%04X",
             static_cast<unsigned>(sig.mdc_opcode),
             static_cast<unsigned>(sig.mdc_argument),
             static_cast<unsigned>(sig.mdc_unit_id));
#endif

    // Keep the on-wire structure unchanged: every entry remains AT+NAME=value.
    // The NRL AT packet is capped at 1024 bytes and the server does not support
    // fragmented replies yet, so long text fields such as APRS_COMMENT are not
    // included here. They remain queryable with their own AT+NAME=? command.
    const bool ok =
        appendKeyValueLineIfFits(payload, capacity, used, "WIFI_SSID", (config != nullptr) ? config->wifi_ssid : "") &&
        appendKeyValueLineIfFits(payload, capacity, used, "WIFI_DHCP", (config != nullptr && config->wifi_dhcp_enabled) ? "1" : "0") &&
        appendKeyValueLineIfFits(payload, capacity, used, "WIFI_IP", wifi_ip) &&
        appendKeyValueLineIfFits(payload, capacity, used, "SCI", sci_config) &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART0", "RESERVED(LOG/AT)") &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART1", sci_config) &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART1_ENABLE", serial.uart1_enabled ? "ON" : "OFF") &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART1_IO", uart1_io) &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART2", uart2_config) &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART2_ENABLE", serial.uart2_enabled ? "ON" : "OFF") &&
        appendKeyValueLineIfFits(payload, capacity, used, "UART2_IO", uart2_io);
    if (!ok) return false;

    char number[16];
#if NRL_BOARD == NRL_BOARD_BH4TDV
    // Channel-select GPIOs exist only on the BH4TDV 3188 board.
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->channel : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "CH", number);
#endif
    appendKeyValueLineIfFits(payload, capacity, used, "D_IP", (config != nullptr) ? config->server_host : "");
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->server_port : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "D_PORT", number);
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->local_port : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "L_PORT", number);
    appendKeyValueLineIfFits(payload, capacity, used, "CALL", (config != nullptr) ? config->callsign : "");
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->callsign_ssid : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "SSID", number);
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->mic_volume : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "MIC_GAIN", number);
    appendKeyValueLineIfFits(payload, capacity, used, "MIC_PCM_GAIN", mic_pcm_gain);
    snprintf(number, sizeof(number), "%u", (config != nullptr) ? config->line_out_volume : 0u);
    appendKeyValueLineIfFits(payload, capacity, used, "VOLUME", number);
    appendKeyValueLineIfFits(payload, capacity, used, "HP_DRIVE", hp_drive);
    appendKeyValueLineIfFits(payload, capacity, used, "CODEC",
                             (NRLAudioBridge_GetVoiceCodec() == 1u) ? "OPUS" : "G711");
    appendKeyValueLineIfFits(payload, capacity, used, "PTT_MODE", ptt_mode);
    appendKeyValueLineIfFits(payload, capacity, used, "SQL1_POL",
                             (config != nullptr && config->sql1_active_level) ? "HI" : "LOW");
    appendKeyValueLineIfFits(payload, capacity, used, "SQL2_POL",
                             (config != nullptr && config->sql2_active_level) ? "HI" : "LOW");
#if NRL_HAS_SIGNALING
    appendKeyValueLineIfFits(payload, capacity, used, "CTCSS_RX_MIC", sig.ctcss_rx_mic ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "CTCSS_RX_NRL", sig.ctcss_rx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "MDC", mdc_packet);
    appendKeyValueLineIfFits(payload, capacity, used, "MDC_RX_MIC", sig.mdc_rx_mic ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "MDC_RX_NRL", sig.mdc_rx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "MDC_TX_NRL", sig.mdc_tx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "MDC_TX_SPK", sig.mdc_tx_speaker ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "CW_RX_MIC", sig.cw_rx_mic ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "CW_RX_NRL", sig.cw_rx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "DTMF", sig.dtmf_digits);
    appendKeyValueLineIfFits(payload, capacity, used, "DTMF_RX_MIC", sig.dtmf_rx_mic ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "DTMF_RX_NRL", sig.dtmf_rx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "DTMF_TX_NRL", sig.dtmf_tx_nrl ? "ON" : "OFF");
    appendKeyValueLineIfFits(payload, capacity, used, "DTMF_TX_SPK", sig.dtmf_tx_speaker ? "ON" : "OFF");
#endif
    appendKeyValueLineIfFits(payload, capacity, used, "APRS", aprs_status);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_NET", aprs_net);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_TX", aprs_tx);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_RX", aprs_rx);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_AUTO", aprs_auto);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_FIXED", aprs_fixed);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_SERVER", aprs_server);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_SSID", aprs_ssid);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_SYMBOL", aprs_symbol);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_INTERVAL", aprs_interval);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_POS", aprs_pos);
    appendKeyValueLineIfFits(payload, capacity, used, "APRS_PATH", aprs.path);
    appendKeyValueLineIfFits(payload, capacity, used, "READ", "123");
    appendKeyValueLineIfFits(payload, capacity, used, "REBOOT", "1");
    appendKeyValueLineIfFits(payload, capacity, used, "FACTORY_RESET", "1");
    return true;
}

static bool decodeAtCommand(const uint8_t *payload, const size_t payload_size, AtCommand *out_cmd)
{
    if (payload == nullptr || out_cmd == nullptr || payload_size < 3u || payload[0] != 0x01u) {
        return false;
    }

    const uint8_t *text = payload + 1u;
    const size_t text_size = payload_size - 1u;
    const auto *separator = static_cast<const uint8_t *>(memchr(text, '=', text_size));
    if (separator == nullptr) return false;

    const size_t command_size = static_cast<size_t>(separator - text);
    const size_t value_size = text_size - command_size - 1u;
    const size_t command_copy = command_size < sizeof(out_cmd->command) - 1u
        ? command_size : sizeof(out_cmd->command) - 1u;
    const size_t value_copy = value_size < sizeof(out_cmd->value) - 1u
        ? value_size : sizeof(out_cmd->value) - 1u;
    memcpy(out_cmd->command, text, command_copy);
    out_cmd->command[command_copy] = '\0';
    memcpy(out_cmd->value, separator + 1u, value_copy);
    out_cmd->value[value_copy] = '\0';

    trimText(out_cmd->command);
    trimText(out_cmd->value);
    // Some serial terminals can leave a previously typed "AT" in front of a
    // pasted command ("ATAT+TOP=1"). Collapse repeated leading AT prefixes
    // before stripping the normal AT+ prefix.
    while (strncasecmp(out_cmd->command, "ATAT+", 5u) == 0) {
        memmove(out_cmd->command, out_cmd->command + 2u,
                strlen(out_cmd->command + 2u) + 1u);
    }
    if (strncasecmp(out_cmd->command, "AT+", 3u) == 0) {
        memmove(out_cmd->command, out_cmd->command + 3u, strlen(out_cmd->command + 3u) + 1u);
    }
    return out_cmd->command[0] != '\0';
}

static bool parseUnsignedValue(const char *text, unsigned long *out_value)
{
    if (text == nullptr || out_value == nullptr || text[0] == '\0') {
        return false;
    }

    char *end = nullptr;
    const unsigned long value = strtoul(text, &end, 10);
    if (end == text || (end != nullptr && *end != '\0')) {
        return false;
    }

    *out_value = value;
    return true;
}

// Signed counterpart of parseUnsignedValue for values that may be negative
// (e.g. VOX thresholds in dBFS).
static bool parseIntValue(const char *text, long *out_value)
{
    if (text == nullptr || out_value == nullptr || text[0] == '\0') {
        return false;
    }

    char *end = nullptr;
    const long value = strtol(text, &end, 10);
    if (end == text || (end != nullptr && *end != '\0')) {
        return false;
    }

    *out_value = value;
    return true;
}

static bool parseHexValue(const char *text, unsigned long *out_value)
{
    if (text == nullptr || out_value == nullptr || text[0] == '\0') return false;
    char *end = nullptr;
    const unsigned long value = strtoul(text, &end, 16);
    if (end == text || (end != nullptr && *end != '\0')) return false;
    *out_value = value;
    return true;
}

static bool parseBoolValue(const char *text, bool *out_value)
{
    if (text == nullptr || out_value == nullptr) {
        return false;
    }
    if (stringEqualsIgnoreCase(text, "1") ||
        stringEqualsIgnoreCase(text, "ON") ||
        stringEqualsIgnoreCase(text, "TRUE") ||
        stringEqualsIgnoreCase(text, "ENABLE")) {
        *out_value = true;
        return true;
    }
    if (stringEqualsIgnoreCase(text, "0") ||
        stringEqualsIgnoreCase(text, "OFF") ||
        stringEqualsIgnoreCase(text, "FALSE") ||
        stringEqualsIgnoreCase(text, "DISABLE")) {
        *out_value = false;
        return true;
    }
    return false;
}

static bool parseIpValue(const char *text, uint32_t *out_value)
{
    if (text == nullptr || out_value == nullptr) {
        return false;
    }
    struct in_addr addr = {};
    if (inet_aton(text, &addr) == 0) {
        return false;
    }
    *out_value = addr.s_addr;
    return true;
}

static bool parseSciConfigValue(const char *text,
                                uint32_t *out_baud,
                                uint8_t *out_data_bits,
                                char *out_parity,
                                uint8_t *out_stop_bits)
{
    if (text == nullptr || out_baud == nullptr || out_data_bits == nullptr ||
        out_parity == nullptr || out_stop_bits == nullptr) {
        return false;
    }

    char buffer[80];
    snprintf(buffer, sizeof(buffer), "%.*s", static_cast<int>(sizeof(buffer) - 1u), text);

    char *parts[4] = {};
    char *cursor = buffer;
    for (size_t i = 0; i < 4u; ++i) {
        parts[i] = cursor;
        char *comma = strchr(cursor, ',');
        if (comma == nullptr) {
            if (i != 3u) {
                return false;
            }
            break;
        }
        *comma = '\0';
        cursor = comma + 1;
    }
    if (strchr(parts[3], ',') != nullptr) {
        return false;
    }

    for (size_t i = 0; i < 4u; ++i) {
        trimText(parts[i]);
        if (parts[i][0] == '\0') {
            return false;
        }
    }

    unsigned long baud = 0u;
    unsigned long data_bits = 0u;
    unsigned long stop_bits = 0u;
    if (!parseUnsignedValue(parts[0], &baud) ||
        !parseUnsignedValue(parts[1], &data_bits) ||
        !parseUnsignedValue(parts[3], &stop_bits)) {
        return false;
    }

    const char parity = static_cast<char>(toupper(static_cast<unsigned char>(parts[2][0])));
    if (parts[2][1] != '\0' ||
        baud < 300u || baud > 921600u ||
        data_bits < 5u || data_bits > 8u ||
        (parity != 'N' && parity != 'E' && parity != 'O') ||
        (stop_bits != 1u && stop_bits != 2u)) {
        return false;
    }

    *out_baud = static_cast<uint32_t>(baud);
    *out_data_bits = static_cast<uint8_t>(data_bits);
    *out_parity = parity;
    *out_stop_bits = static_cast<uint8_t>(stop_bits);
    return true;
}

static bool parseIoConfigValue(const char *text, int *out_rx, int *out_tx)
{
    if (text == nullptr || out_rx == nullptr || out_tx == nullptr) return false;
    char buffer[48];
    const size_t text_len = strlen(text);
    if (text_len == 0u || text_len >= sizeof(buffer)) return false;
    memcpy(buffer, text, text_len + 1u);
    char *comma = strchr(buffer, ',');
    if (comma == nullptr || strchr(comma + 1, ',') != nullptr) return false;
    *comma = '\0';
    char *rx_text = buffer;
    char *tx_text = comma + 1;
    trimText(rx_text);
    trimText(tx_text);
    char *rx_end = nullptr;
    char *tx_end = nullptr;
    const long rx = strtol(rx_text, &rx_end, 10);
    const long tx = strtol(tx_text, &tx_end, 10);
    if (rx_end == rx_text || tx_end == tx_text ||
        rx_end == nullptr || tx_end == nullptr ||
        *rx_end != '\0' || *tx_end != '\0' ||
        rx < -1L || rx > 127L || tx < -1L || tx > 127L) {
        return false;
    }
    *out_rx = static_cast<int>(rx);
    *out_tx = static_cast<int>(tx);
    return true;
}

static bool startAtReply(NrlAtCommandResult *result)
{
    static const uint8_t kPrefix = 0x02u;
    static const char kBanner[] = NRL_FIRMWARE_BANNER "\r\n";

    result->payload_size = 0u;
    return appendReplyBytes(result->payload, sizeof(result->payload), &result->payload_size, &kPrefix, 1u) &&
           appendReplyBytes(result->payload, sizeof(result->payload), &result->payload_size, kBanner, sizeof(kBanner) - 1u);
}

[[maybe_unused]] static bool applyCurrentAudioConfig(void)
{
    const ExternalRadioConfig *config = EXTERNAL_RADIO_GetConfig();
    if (config == nullptr) {
        return false;
    }
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
    return ES8311_ApplyAudioConfig(config->mic_volume,
                                   config->line_out_volume,
                                   config->hp_drive_enabled,
                                   config->drc_enabled,
                                   config->drc_winsize,
                                   config->drc_maxlevel,
                                   config->drc_minlevel,
                                   config->dac_ramprate,
                                   config->dac_eq_bypass,
                                   config->daceq_b0,
                                   config->daceq_b1,
                                   config->daceq_a1,
                                   config->adc_dmic_enabled,
                                   config->adc_linsel,
                                   config->adc_pga_gain,
                                   config->adc_ramprate,
                                   config->adc_dmic_sense,
                                   config->adc_sync,
                                   config->adc_inv,
                                   config->adc_ramclr,
                                   config->adc_scale,
                                   config->alc_enabled,
                                   config->adc_automute_enabled,
                                   config->alc_winsize,
                                   config->alc_maxlevel,
                                   config->alc_minlevel,
                                   config->adc_automute_winsize,
                                   config->adc_automute_noise_gate,
                                   config->adc_automute_volume,
                                   config->adc_hpfs1,
                                   config->adc_eq_bypass,
                                   config->adc_hpf,
                                   config->adc_hpfs2,
                                   config->adceq_b0,
                                   config->adceq_a1,
                                   config->adceq_a2,
                                   config->adceq_b1,
                                   config->adceq_b2);
#elif defined(NRL_AUDIO_CODEC_ES8389) && NRL_AUDIO_CODEC_ES8389
    return ES8389_SetOutputVolume(config->line_out_volume) &&
           ES8389_SetInputGain(config->mic_volume);
#else
    return true;
#endif
}

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
// SR-110U RF module: "AT+RADIO=?" dumps everything; each RADIO_* writer
// validates through RADIO_CONFIG_Set (which persists) and then pushes the
// whole set to the module over its UART. When the module cannot be reached
// the value is still stored and applies on the next boot; the reply says so.
bool handleRadioAtCommand(const AtCommand &command, const bool is_query,
                          NrlAtCommandResult *result)
{
    const char *name = command.command;
    // "RADIO" or "RADIO_..." only -- the network-radio favourites commands
    // (RADIOLIST/RADIOADD/...) share the prefix and keep their own handlers.
    if (strncasecmp(name, "RADIO", 5u) != 0 ||
        (name[5] != '\0' && name[5] != '_')) {
        return false;
    }

    RadioModuleConfig config = *RADIO_CONFIG_Get();
    char text[24] = {};

    auto err = [&]() {
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "ERR", name);
    };
    auto store = [&]() {
        if (!RADIO_CONFIG_Set(&config, true)) {
            err();
            return false;
        }
        if (!RADIO_CONFIG_ApplyToModule()) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "RADIO_APPLY", "DEFERRED");
        }
        return true;
    };

    if (stringEqualsIgnoreCase(name, "RADIO")) {
        auto line = [&](const char *key, const char *value) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, key, value);
        };
        line("RADIO_EN", config.enabled ? "ON" : "OFF");
        RADIO_CONFIG_FormatFreqMHz(config.rx_freq_hz, text, sizeof(text));
        line("RADIO_RXF", text);
        RADIO_CONFIG_FormatFreqMHz(config.tx_freq_hz, text, sizeof(text));
        line("RADIO_TXF", text);
        RADIO_CONFIG_FormatTone(&config.rx_tone, text, sizeof(text));
        line("RADIO_RXCT", text);
        RADIO_CONFIG_FormatTone(&config.tx_tone, text, sizeof(text));
        line("RADIO_TXCT", text);
        snprintf(text, sizeof(text), "%u", config.squelch); line("RADIO_SQL", text);
        snprintf(text, sizeof(text), "%u", config.mic_level); line("RADIO_MIC", text);
        snprintf(text, sizeof(text), "%u", config.tot); line("RADIO_TOT", text);
        snprintf(text, sizeof(text), "%u", config.scramble); line("RADIO_SCRAM", text);
        line("RADIO_COMP", config.compander ? "ON" : "OFF");
        snprintf(text, sizeof(text), "%u", config.volume); line("RADIO_VOL", text);
        line("RADIO_SAV", config.power_save ? "ON" : "OFF");
        snprintf(text, sizeof(text), "%u", config.vox); line("RADIO_VOX", text);
        line("RADIO_BCLO", config.busy_lockout ? "ON" : "OFF");
        line("RADIO_NB", config.narrowband ? "ON" : "OFF");
        line("RADIO_LP", config.low_power ? "ON" : "OFF");
        snprintf(text, sizeof(text), "%u", config.radio_type); line("RADIO_TYPE", text);
        return true;
    }

    auto boolField = [&](const char *key, bool RadioModuleConfig::*member) {
        if (!is_query) {
            bool value = false;
            if (!parseBoolValue(command.value, &value)) {
                err();
                return true;
            }
            config.*member = value;
            if (!store()) return true;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, key,
                           config.*member ? "ON" : "OFF");
        return true;
    };
    if (stringEqualsIgnoreCase(name, "RADIO_EN")) return boolField("RADIO_EN", &RadioModuleConfig::enabled);
    if (stringEqualsIgnoreCase(name, "RADIO_COMP")) return boolField("RADIO_COMP", &RadioModuleConfig::compander);
    if (stringEqualsIgnoreCase(name, "RADIO_SAV")) return boolField("RADIO_SAV", &RadioModuleConfig::power_save);
    if (stringEqualsIgnoreCase(name, "RADIO_BCLO")) return boolField("RADIO_BCLO", &RadioModuleConfig::busy_lockout);
    if (stringEqualsIgnoreCase(name, "RADIO_NB")) return boolField("RADIO_NB", &RadioModuleConfig::narrowband);
    if (stringEqualsIgnoreCase(name, "RADIO_LP")) return boolField("RADIO_LP", &RadioModuleConfig::low_power);

    auto uintField = [&](const char *key, uint8_t RadioModuleConfig::*member,
                         const unsigned long lo, const unsigned long hi) {
        if (!is_query) {
            unsigned long value = 0u;
            if (!parseUnsignedValue(command.value, &value) ||
                value < lo || value > hi) {
                err();
                return true;
            }
            config.*member = static_cast<uint8_t>(value);
            if (!store()) return true;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload),
                           &result->payload_size, key, config.*member);
        return true;
    };
    if (stringEqualsIgnoreCase(name, "RADIO_SQL")) return uintField("RADIO_SQL", &RadioModuleConfig::squelch, 0u, 8u);
    if (stringEqualsIgnoreCase(name, "RADIO_MIC")) return uintField("RADIO_MIC", &RadioModuleConfig::mic_level, 0u, 8u);
    if (stringEqualsIgnoreCase(name, "RADIO_TOT")) return uintField("RADIO_TOT", &RadioModuleConfig::tot, 0u, 9u);
    if (stringEqualsIgnoreCase(name, "RADIO_SCRAM")) return uintField("RADIO_SCRAM", &RadioModuleConfig::scramble, 0u, 7u);
    if (stringEqualsIgnoreCase(name, "RADIO_VOL")) return uintField("RADIO_VOL", &RadioModuleConfig::volume, 1u, 9u);
    if (stringEqualsIgnoreCase(name, "RADIO_VOX")) return uintField("RADIO_VOX", &RadioModuleConfig::vox, 0u, 8u);
    // 0 = other radios (PCA9555 P1.4 low), 1 = YAESU/MOTO (P1.4 high)
    if (stringEqualsIgnoreCase(name, "RADIO_TYPE")) return uintField("RADIO_TYPE", &RadioModuleConfig::radio_type, 0u, 1u);

    auto freqField = [&](const char *key, uint32_t RadioModuleConfig::*member) {
        if (!is_query) {
            uint32_t hz = 0u;
            if (!RADIO_CONFIG_ParseFreqMHz(command.value, &hz)) {
                err();
                return true;
            }
            config.*member = hz;
            if (!store()) return true;
        }
        RADIO_CONFIG_FormatFreqMHz(config.*member, text, sizeof(text));
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, key, text);
        return true;
    };
    if (stringEqualsIgnoreCase(name, "RADIO_RXF")) return freqField("RADIO_RXF", &RadioModuleConfig::rx_freq_hz);
    if (stringEqualsIgnoreCase(name, "RADIO_TXF")) return freqField("RADIO_TXF", &RadioModuleConfig::tx_freq_hz);

    auto toneField = [&](const char *key, RadioTone RadioModuleConfig::*member) {
        if (!is_query) {
            RadioTone tone = {};
            if (!RADIO_CONFIG_ParseTone(command.value, &tone)) {
                err();
                return true;
            }
            config.*member = tone;
            if (!store()) return true;
        }
        RADIO_CONFIG_FormatTone(&(config.*member), text, sizeof(text));
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, key, text);
        return true;
    };
    if (stringEqualsIgnoreCase(name, "RADIO_RXCT")) return toneField("RADIO_RXCT", &RadioModuleConfig::rx_tone);
    if (stringEqualsIgnoreCase(name, "RADIO_TXCT")) return toneField("RADIO_TXCT", &RadioModuleConfig::tx_tone);

    // "RADIO"-prefixed but unknown.
    err();
    return true;
}
#endif // NRL_BOARD == NRL_BOARD_BH4TDV_RF

} // namespace

void NRL_AT_HandlePayload(const uint8_t *payload,
                          const size_t payload_size,
                          const NrlAtCommandSource source,
                          NrlAtCommandResult *result)
{
    if (result == nullptr) {
        return;
    }
    *result = NrlAtCommandResult{};

    AtCommand command = {};
    if (!startAtReply(result)) {
        return;
    }

    result->should_reply = true;
    if (!decodeAtCommand(payload, payload_size, &command)) {
        if (!appendSupportedAtList(result->payload, sizeof(result->payload), &result->payload_size)) {
            result->should_reply = false;
        }
        return;
    }

    const ExternalRadioConfig *config = EXTERNAL_RADIO_GetConfig();
    const bool is_query = stringEqualsIgnoreCase(command.value, "?");
    const bool allow_wifi_config_write = source == NRL_AT_SOURCE_SERIAL;
    const bool allow_ota_write = source == NRL_AT_SOURCE_SERIAL;

    if (stringEqualsIgnoreCase(command.command, "READ") &&
        stringEqualsIgnoreCase(command.value, "123")) {
        if (!appendSupportedAtList(result->payload, sizeof(result->payload), &result->payload_size)) {
            result->should_reply = false;
        }
        return;
    }

    SerialAtDisplayNotice display_notice(source, is_query, result);

    // Remote OTA commands are serial-only: an NRL network AT packet must not
    // be able to replace the server/token or reboot a radio by installing a
    // new image. The board's local Wi-Fi portal provides the browser path.
    if (stringEqualsIgnoreCase(command.command, "OTAURL")) {
        if (is_query) {
            PsramScratch<NrlOtaStatus> status;
            if (!status) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTAURL");
                return;
            }
            OtaService_GetStatus(status.get());
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "OTAURL", status.get()->configured ? status.get()->server_url : "OFF");
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "OTALATEST", status.get()->latest_version[0] != '\0' ? status.get()->latest_version : "-");
            return;
        }
        if (!allow_ota_write) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTAURL");
            return;
        }
        char value[sizeof(command.value)] = {};
        snprintf(value, sizeof(value), "%s", command.value);
        char *token = strchr(value, ',');
        if (token != nullptr) {
            *token++ = '\0';
        }
        const bool clear = stringEqualsIgnoreCase(value, "OFF");
        if ((!clear && value[0] == '\0') ||
            !OtaService_SetConfig(clear ? "" : value, clear ? "" : (token != nullptr ? token : ""))) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTAURL");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "OTAURL", clear ? "OFF" : value);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "OTACHECK")) {
        if (is_query) {
            PsramScratch<NrlOtaStatus> status;
            if (!status) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTACHECK");
                return;
            }
            OtaService_GetStatus(status.get());
            const char *state = status.get()->updating ? "UPDATING" : status.get()->checking ? "CHECKING" :
                                status.get()->last_error[0] != '\0' ? status.get()->last_error : "IDLE";
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OTACHECK", state);
            return;
        }
        if (!allow_ota_write || !OtaService_CheckNow()) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTACHECK");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OTACHECK", "QUEUED");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "OTALIST")) {
        if (!is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTALIST");
            return;
        }
        PsramScratch<NrlOtaStatus> status;
        if (!status) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTALIST");
            return;
        }
        OtaService_GetStatus(status.get());
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "OTACNT", static_cast<unsigned>(status.get()->release_count));
        for (size_t i = 0; i < status.get()->release_count; ++i) {
            char key[16] = {};
            snprintf(key, sizeof(key), "OTA%u", static_cast<unsigned>(i));
            if (!appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                    key, status.get()->releases[i].version)) {
                break;
            }
        }
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "OTA")) {
        if (is_query) {
            PsramScratch<NrlOtaStatus> status;
            if (!status) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTA");
                return;
            }
            OtaService_GetStatus(status.get());
            const char *state = status.get()->updating ? "UPDATING" : status.get()->checking ? "CHECKING" :
                                status.get()->latest_version[0] != '\0' ? status.get()->latest_version : "NO_RELEASE";
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OTA", state);
            return;
        }
        const bool ok = allow_ota_write &&
            (stringEqualsIgnoreCase(command.value, "LATEST")
                ? OtaService_CheckAndUpdateLatest()
                : OtaService_UpdateVersion(command.value));
        if (!ok) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OTA");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "OTA", stringEqualsIgnoreCase(command.value, "LATEST") ? "CHECKING" : "QUEUED");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "WIFI_SSID")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_SSID", config->wifi_ssid);
            return;
        }
        if (!allow_wifi_config_write ||
            !EXTERNAL_RADIO_SetWifiSsid(command.value, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "WIFI_SSID");
            return;
        }
        result->restart_wifi = true;
        result->restart_udp = true;
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_SSID", EXTERNAL_RADIO_GetConfig()->wifi_ssid);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "WIFI_PASS") ||
        stringEqualsIgnoreCase(command.command, "WIFI_PASSWORD")) {
        char masked[32];
        if (is_query) {
            formatMaskedSecret(config->wifi_password, masked, sizeof(masked));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_PASS", masked);
            return;
        }
        if (!allow_wifi_config_write ||
            !EXTERNAL_RADIO_SetWifiPassword(command.value, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "WIFI_PASS");
            return;
        }
        result->restart_wifi = true;
        result->restart_udp = true;
        formatMaskedSecret(EXTERNAL_RADIO_GetConfig()->wifi_password, masked, sizeof(masked));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_PASS", masked);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "WIFI_DHCP")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_DHCP", config->wifi_dhcp_enabled ? 1u : 0u);
            return;
        }
        bool enabled = false;
        if (!allow_wifi_config_write ||
            !parseBoolValue(command.value, &enabled) ||
            !EXTERNAL_RADIO_SetWifiDhcpEnabled(enabled, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "WIFI_DHCP");
            return;
        }
        result->restart_wifi = true;
        result->restart_udp = true;
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "WIFI_DHCP", EXTERNAL_RADIO_GetConfig()->wifi_dhcp_enabled ? 1u : 0u);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "WIFI_IP") ||
        stringEqualsIgnoreCase(command.command, "WIFI_MASK") ||
        stringEqualsIgnoreCase(command.command, "WIFI_GW") ||
        stringEqualsIgnoreCase(command.command, "WIFI_DNS")) {
        char current[16];
        uint32_t configured = config->wifi_ip;
        uint32_t dhcp = nrlWifiStaIp();
        const char *key = "WIFI_IP";
        if (stringEqualsIgnoreCase(command.command, "WIFI_MASK")) {
            configured = config->wifi_netmask;
            dhcp = nrlWifiStaNetmask();
            key = "WIFI_MASK";
        } else if (stringEqualsIgnoreCase(command.command, "WIFI_GW")) {
            configured = config->wifi_gateway;
            dhcp = nrlWifiStaGateway();
            key = "WIFI_GW";
        } else if (stringEqualsIgnoreCase(command.command, "WIFI_DNS")) {
            configured = config->wifi_dns;
            dhcp = nrlWifiStaDns();
            key = "WIFI_DNS";
        }
        if (is_query) {
            const bool show_dhcp_value = config->wifi_dhcp_enabled && nrlWifiStaConnected();
            appendKeyValueLine(result->payload,
                               sizeof(result->payload),
                               &result->payload_size,
                               key,
                               ipText(currentWifiIpValue(configured, dhcp, show_dhcp_value), current, sizeof(current)));
            return;
        }
        uint32_t value = 0U;
        bool ok = allow_wifi_config_write && parseIpValue(command.value, &value);
        if (ok && strcmp(key, "WIFI_IP") == 0) {
            ok = EXTERNAL_RADIO_SetWifiIp(value, true);
        } else if (ok && strcmp(key, "WIFI_MASK") == 0) {
            ok = EXTERNAL_RADIO_SetWifiNetmask(value, true);
        } else if (ok && strcmp(key, "WIFI_GW") == 0) {
            ok = EXTERNAL_RADIO_SetWifiGateway(value, true);
        } else if (ok && strcmp(key, "WIFI_DNS") == 0) {
            ok = EXTERNAL_RADIO_SetWifiDns(value, true);
        }
        if (!ok) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", key);
            return;
        }
        result->restart_wifi = true;
        result->restart_udp = true;
        appendKeyValueLine(result->payload,
                           sizeof(result->payload),
                           &result->payload_size,
                           key,
                           ipText(value, current, sizeof(current)));
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "REBOOT")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "REBOOT", "1");
            return;
        }
        if (command.value[0] != '\0' && !stringEqualsIgnoreCase(command.value, "1") &&
            !stringEqualsIgnoreCase(command.value, "ON")) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "REBOOT");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "REBOOT", "OK");
        result->reboot = true;
        return;
    }

    // Factory reset is serial/local-only: remote NRL UDP AT packets must never
    // be able to wipe a device's Wi-Fi and configuration.
    if (stringEqualsIgnoreCase(command.command, "FACTORY_RESET")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "FACTORY_RESET");
            return;
        }
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "FACTORY_RESET", "1");
            return;
        }
        if (!stringEqualsIgnoreCase(command.value, "1") &&
            !stringEqualsIgnoreCase(command.value, "ON") &&
            !stringEqualsIgnoreCase(command.value, "YES")) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "FACTORY_RESET");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "FACTORY_RESET", "OK");
        result->factory_reset = true;
        result->reboot = true;
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "CH")) {
#if NRL_BOARD == NRL_BOARD_BH4TDV
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "CH", config->channel);
            return;
        }

        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value > 7u ||
            !EXTERNAL_RADIO_SetChannel(static_cast<uint8_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "CH");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "CH", EXTERNAL_RADIO_GetChannel());
        return;
#else
        // Channel-select GPIOs exist only on the BH4TDV 3188 board.
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "CH");
        return;
#endif
    }

    if (stringEqualsIgnoreCase(command.command, "D_IP")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "D_IP", config->server_host);
            return;
        }
        if (!EXTERNAL_RADIO_SetServerHost(command.value, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "D_IP");
            return;
        }
        result->restart_udp = true;
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "D_IP", EXTERNAL_RADIO_GetConfig()->server_host);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "D_PORT")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "D_PORT", config->server_port);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value == 0u || value > 65535u ||
            !EXTERNAL_RADIO_SetServerPort(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "D_PORT");
            return;
        }
        result->restart_udp = true;
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "D_PORT", EXTERNAL_RADIO_GetConfig()->server_port);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "L_PORT") ||
        stringEqualsIgnoreCase(command.command, "LOCAL_PORT")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "L_PORT", config->local_port);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value == 0u || value > 65535u ||
            !EXTERNAL_RADIO_SetLocalPort(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "L_PORT");
            return;
        }
        result->restart_udp = true;
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "L_PORT", EXTERNAL_RADIO_GetConfig()->local_port);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "CALL")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "CALL", config->callsign);
            return;
        }
        if (!EXTERNAL_RADIO_SetCallsign(command.value, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "CALL");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "CALL", EXTERNAL_RADIO_GetConfig()->callsign);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "SSID")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "SSID", config->callsign_ssid);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value < 1u || value > 99u ||
            !EXTERNAL_RADIO_SetCallsignSsid(static_cast<uint8_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "SSID");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "SSID", EXTERNAL_RADIO_GetConfig()->callsign_ssid);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "PTT_TIMEOUT")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "PTT_TIMEOUT", config->ptt_timeout_s);
            return;
        }
        unsigned long value = 0u;
        // 5..3600 s; the explicit bound also stops a >65535 value from
        // wrapping when narrowed to uint16_t inside the setter.
        if (!parseUnsignedValue(command.value, &value) || value < 5u || value > 3600u ||
            !EXTERNAL_RADIO_SetPttTimeout(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PTT_TIMEOUT");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "PTT_TIMEOUT", EXTERNAL_RADIO_GetConfig()->ptt_timeout_s);
        return;
    }

    // Debug logging master switch: AT+DEBUGLOG=0 drops the global log level
    // to WARN (stops the INFO chatter flooding the UART), AT+DEBUGLOG=1
    // restores INFO. Persisted in NVS; takes effect immediately.
    if (stringEqualsIgnoreCase(command.command, "DEBUGLOG")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "DEBUGLOG", EXTERNAL_RADIO_GetDebugLogEnabled() ? "ON" : "OFF");
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) ||
            !EXTERNAL_RADIO_SetDebugLogEnabled(enabled, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "DEBUGLOG");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DEBUGLOG", EXTERNAL_RADIO_GetDebugLogEnabled() ? "ON" : "OFF");
        return;
    }

    // ESP32-side software VOX (voice-operated transmit) on the mic uplink.
    // Distinct from AT+RADIO_VOX, which is the SR-110U RF module's hardware
    // VOX level. On the BH4TDV radio-interface boards VOX is a soft squelch:
    // it opens the network uplink without keying the radio-facing PTT. Each
    // setter below passes the untouched fields through from the current
    // config, so one field can change at a time.
    if (stringEqualsIgnoreCase(command.command, "VOX")) {
        if (is_query) {
            char status[96];
            snprintf(status, sizeof(status), "%s,LEVEL=%.1f,AES17=%.1f,PEAK=%.1f,ACTIVE=%u",
                     config->vox_enabled ? "ON" : "OFF",
                     static_cast<double>(VOX_CurrentLevelDb()),
                     static_cast<double>(VOX_CurrentAes17Db()),
                     static_cast<double>(VOX_CurrentPeakDb()),
                     VOX_IsActive() ? 1u : 0u);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX", status);
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) ||
            !EXTERNAL_RADIO_SetVoxConfig(enabled, config->vox_open_db, config->vox_close_db,
                                         config->vox_attack_ms, config->vox_hang_ms, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOX");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX",
                           EXTERNAL_RADIO_GetConfig()->vox_enabled ? "ON" : "OFF");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOX_OPEN")) {
        if (is_query) {
            char db[8];
            snprintf(db, sizeof(db), "%d", static_cast<int>(config->vox_open_db));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_OPEN", db);
            return;
        }
        long value = 0;
        if (!parseIntValue(command.value, &value) || value < -80 || value > -10 ||
            !EXTERNAL_RADIO_SetVoxConfig(config->vox_enabled, static_cast<int>(value), config->vox_close_db,
                                         config->vox_attack_ms, config->vox_hang_ms, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOX_OPEN");
            return;
        }
        char db[8];
        snprintf(db, sizeof(db), "%d", static_cast<int>(EXTERNAL_RADIO_GetConfig()->vox_open_db));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_OPEN", db);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOX_CLOSE")) {
        if (is_query) {
            char db[8];
            snprintf(db, sizeof(db), "%d", static_cast<int>(config->vox_close_db));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_CLOSE", db);
            return;
        }
        long value = 0;
        // -90..-15 dBFS and at least 2 dB below the open threshold so the
        // gate has hysteresis and cannot chatter.
        if (!parseIntValue(command.value, &value) || value < -90 || value > -15 ||
            value > static_cast<long>(config->vox_open_db) - 2 ||
            !EXTERNAL_RADIO_SetVoxConfig(config->vox_enabled, config->vox_open_db, static_cast<int>(value),
                                         config->vox_attack_ms, config->vox_hang_ms, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOX_CLOSE");
            return;
        }
        char db[8];
        snprintf(db, sizeof(db), "%d", static_cast<int>(EXTERNAL_RADIO_GetConfig()->vox_close_db));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_CLOSE", db);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOX_ATTACK")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_ATTACK", config->vox_attack_ms);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value > 500u ||
            !EXTERNAL_RADIO_SetVoxConfig(config->vox_enabled, config->vox_open_db, config->vox_close_db,
                                         static_cast<uint16_t>(value), config->vox_hang_ms, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOX_ATTACK");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_ATTACK", EXTERNAL_RADIO_GetConfig()->vox_attack_ms);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOX_HANG")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_HANG", config->vox_hang_ms);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value < 100u || value > 3000u ||
            !EXTERNAL_RADIO_SetVoxConfig(config->vox_enabled, config->vox_open_db, config->vox_close_db,
                                         config->vox_attack_ms, static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOX_HANG");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOX_HANG", EXTERNAL_RADIO_GetConfig()->vox_hang_ms);
        return;
    }

    // Squelch trigger polarity: SQL1_POL / SQL2_POL accept HI (trigger on a
    // high level) or LOW (trigger on low, e.g. open-drain radio outputs).
    // 1/0 and ON/OFF work too. Persisted in the device config.
    auto handleSqlPolarity = [&](const char *name, const bool sql2) {
        const uint8_t current_level = sql2 ? config->sql2_active_level
                                           : config->sql1_active_level;
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               name, current_level ? "HI" : "LOW");
            return;
        }
        uint8_t level = 0u;
        if (stringEqualsIgnoreCase(command.value, "HI") ||
            stringEqualsIgnoreCase(command.value, "HIGH")) {
            level = 1u;
        } else if (stringEqualsIgnoreCase(command.value, "LOW")) {
            level = 0u;
        } else {
            bool as_bool = false;
            if (!parseBoolValue(command.value, &as_bool)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", name);
                return;
            }
            level = as_bool ? 1u : 0u;
        }
        const uint8_t sql1_level = sql2 ? config->sql1_active_level : level;
        const uint8_t sql2_level = sql2 ? level : config->sql2_active_level;
        if (!EXTERNAL_RADIO_SetSqlActiveLevels(sql1_level, sql2_level, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", name);
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           name, level ? "HI" : "LOW");
    };
    if (stringEqualsIgnoreCase(command.command, "SQL1_POL")) {
        handleSqlPolarity("SQL1_POL", false);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "SQL2_POL")) {
        handleSqlPolarity("SQL2_POL", true);
        return;
    }

    // Debug: raw ES8311 register dump (power/ADC/volume chain) to diagnose
    // codec bring-up issues. Not available on boards without an ES8311.
    if (stringEqualsIgnoreCase(command.command, "ES8311DUMP")) {
        char dump[512];
        size_t used = 0u;
        bool ok = ES8311_IsReady();
        for (unsigned reg = 0u; reg <= 0x45u && ok; ++reg) {
            uint8_t value = 0u;
            if (!ES8311_ReadReg(static_cast<uint8_t>(reg), &value)) {
                ok = false;
                break;
            }
            const int written = snprintf(dump + used, sizeof(dump) - used, "%s%02X:%02X",
                                         reg == 0u ? "" : " ",
                                         reg,
                                         static_cast<unsigned>(value));
            if (written < 0 || static_cast<size_t>(written) >= sizeof(dump) - used) {
                ok = false;
                break;
            }
            used += static_cast<size_t>(written);
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           ok ? "ES8311DUMP" : "ERR", ok ? dump : "ES8311DUMP");
        return;
    }

    // Debug: speaker-path health. OUTQ reports playback-queue fill, underruns
    // (pops that ran dry mid-playback) and dropped producer samples. SPKSRC
    // lists the sources that actually fed the speaker sink since the previous
    // AUDIOSTAT call -- exactly one network source should ever appear; two at
    // once means duplicated audio is mixing into the speaker (comb filtering).
    if (stringEqualsIgnoreCase(command.command, "AUDIOSTAT")) {
        size_t queued = 0u;
        uint32_t underruns = 0u;
        uint32_t short_writes = 0u;
        uint32_t rx_timeouts = 0u;
        uint32_t tx_timeouts = 0u;
        AUDIO_GetOutputQueueDebug(&queued, &underruns, &short_writes, &rx_timeouts, &tx_timeouts);
        char line[128];
        snprintf(line, sizeof(line), "queued=%u underrun=%lu dropped=%lu rx_to=%lu tx_to=%lu",
                 static_cast<unsigned>(queued),
                 static_cast<unsigned long>(underruns),
                 static_cast<unsigned long>(short_writes),
                 static_cast<unsigned long>(rx_timeouts),
                 static_cast<unsigned long>(tx_timeouts));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OUTQ", line);

        static const char *const kSrcNames[AUDIO_SRC_COUNT] = {
            "MIC", "NRL", "FMO", "BTMIC", "ESPNOW", "AI", "APRS",
            "MDC_N", "MDC_S", "DTMF_N", "DTMF_S", "CW_N", "CW_S",
            "SSTV_N", "SSTV_S",
        };
        uint32_t counts[AUDIO_SRC_COUNT] = {};
        AudioRouter_TakeSinkSampleCounts(AUDIO_SINK_SPEAKER, counts, AUDIO_SRC_COUNT);
        char srcs[160];
        size_t used = 0u;
        srcs[0] = '\0';
        for (size_t i = 0; i < AUDIO_SRC_COUNT; ++i) {
            if (counts[i] == 0u) {
                continue;
            }
            const int w = snprintf(srcs + used, sizeof(srcs) - used, "%s%s:%lu",
                                   used > 0u ? " " : "", kSrcNames[i],
                                   static_cast<unsigned long>(counts[i]));
            if (w < 0 || static_cast<size_t>(w) >= sizeof(srcs) - used) {
                break;
            }
            used += static_cast<size_t>(w);
        }
        if (used == 0u) {
            snprintf(srcs, sizeof(srcs), "(none)");
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SPKSRC", srcs);
        return;
    }

    // Debug: rebuild the I2S TX channel (no codec writes). If this clears a
    // hoarse/hollow speaker output that codec register writes could not fix,
    // the corruption lives in the ESP32-side I2S/DMA state, and a self-heal
    // hook can reset the path automatically after deep underruns.
    if (stringEqualsIgnoreCase(command.command, "I2SRESET")) {
        const bool ok = AUDIO_ResetOutputPath();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           ok ? "I2SRESET" : "ERR", ok ? "OK" : "I2SRESET");
        return;
    }

    // Debug: DAC digital loopback check. Switches ES8311 ASDOUT to carry the
    // DAC's looped-back input (REG44 0x68), samples ~1.2 s of the captured
    // stream, then restores the mic route (0x08). bigdiff% is the fraction of
    // samples with a >20000 sample-to-sample jump: real audio is ~0%, a
    // byte-desynced PCM stream sits at 25-50%. Clean loopback + bad speaker
    // sound = the fault is downstream of the digital link (codec DAC/PA).
    if (stringEqualsIgnoreCase(command.command, "LOOPCHECK")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "LOOPCHECK");
            return;
        }
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
        if (!ES8311_IsReady()) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "LOOPCHECK");
            return;
        }
        AUDIO_LoopStatsBegin();
        (void)ES8311_WriteReg(0x44u, 0x68u);
        vTaskDelay(pdMS_TO_TICKS(1200));
        (void)ES8311_WriteReg(0x44u, 0x08u);
        uint32_t frames = 0u, bigdiff = 0u, maxdiff = 0u, rms = 0u;
        AUDIO_LoopStatsEnd(&frames, &bigdiff, &maxdiff, &rms);
        char line[128];
        const uint64_t samples = static_cast<uint64_t>(frames) * 159u;
        const unsigned pct = samples > 0u
            ? static_cast<unsigned>((static_cast<uint64_t>(bigdiff) * 1000u) / samples)
            : 0u;
        snprintf(line, sizeof(line), "frames=%lu bigdiff=%lu (%u.%u%%) maxdiff=%lu rms=%lu",
                 static_cast<unsigned long>(frames),
                 static_cast<unsigned long>(bigdiff),
                 pct / 10u, pct % 10u,
                 static_cast<unsigned long>(maxdiff),
                 static_cast<unsigned long>(rms));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "LOOPCHECK", line);
        return;
#else
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "LOOPCHECK");
        return;
#endif
    }

    // Debug: power-cycle the speaker PA only (AT+PACYCLE=<off_ms>, default
    // 500 ms). The last untested thing a full reboot does: if hoarse audio
    // clears after this while codec re-init and I2S reset did nothing, the
    // latched fault is in the FM8002E / its supply, not in firmware.
    if (stringEqualsIgnoreCase(command.command, "PACYCLE")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PACYCLE");
            return;
        }
#if defined(NRL_AUDIO_CODEC_ES8311) && NRL_AUDIO_CODEC_ES8311
        unsigned long off_ms = 500UL;
        if (!is_query) {
            (void)parseUnsignedValue(command.value, &off_ms);
        }
        if (off_ms > 5000UL || !ES8311_PaPowerCycle(static_cast<uint32_t>(off_ms))) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PACYCLE");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "PACYCLE", "OK");
        return;
#else
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PACYCLE");
        return;
#endif
    }

    // Debug: raw ES8311 register write, hex "RR,VV" (e.g. AT+ES8311WRITE=16,24).
    // Volatile (not persisted); used to bisect codec bring-up issues live.
    if (stringEqualsIgnoreCase(command.command, "ES8311WRITE")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "ES8311WRITE");
            return;
        }
        unsigned reg = 0u;
        unsigned value = 0u;
        char extra[4] = {};
        const bool parsed = sscanf(command.value, "%x,%x%3s", &reg, &value, extra) == 2;
        if (is_query || !parsed || reg > 0xFFu || value > 0xFFu || !ES8311_IsReady() ||
            !ES8311_WriteReg(static_cast<uint8_t>(reg), static_cast<uint8_t>(value))) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "ES8311WRITE");
            return;
        }
        char echo[16];
        snprintf(echo, sizeof(echo), "%02X:%02X", reg, value);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ES8311WRITE", echo);
        return;
    }

    // Debug: run the mic software HPF over synthetic DC and 8 kHz square-wave
    // frames and report output RMS (DC should die, square should pass).
    if (stringEqualsIgnoreCase(command.command, "HPFTEST")) {
        float dc_rms = -1.0f;
        float square_rms = -1.0f;
        AUDIO_MicHpfSelfTest(&dc_rms, &square_rms);
        char report[48];
        snprintf(report, sizeof(report), "DC=%.1f SQ8000=%.1f",
                 static_cast<double>(dc_rms), static_cast<double>(square_rms));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "HPFTEST", report);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOICE_BYTES")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOICE_BYTES", config->voice_payload_bytes);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value < 160u || value > 500u ||
            !EXTERNAL_RADIO_SetVoicePayloadBytes(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOICE_BYTES");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOICE_BYTES", EXTERNAL_RADIO_GetConfig()->voice_payload_bytes);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "TAIL_SUPPRESS")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "TAIL_SUPPRESS", config->tail_suppress_ms);
            return;
        }
        unsigned long value = 0u;
        // 0..5000 ms; 0 disables. The explicit bound also stops a >65535 value
        // from wrapping when narrowed to uint16_t inside the setter.
        if (!parseUnsignedValue(command.value, &value) || value > 5000u ||
            !EXTERNAL_RADIO_SetTailSuppressMs(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "TAIL_SUPPRESS");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "TAIL_SUPPRESS", EXTERNAL_RADIO_GetConfig()->tail_suppress_ms);
        return;
    }

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // SR-110U RF module configuration (frequency, CTCSS/CDCSS, squelch,
    // scramble, compander, TOT, MIC level, volume, power save, VOX).
    if (handleRadioAtCommand(command, is_query, result)) {
        return;
    }
#endif

#if defined(NRL_HAS_DISPLAY) && NRL_HAS_DISPLAY
    // Read-only: the current calibrated battery voltage in millivolts. Always
    // 0 if the ADC is not initialised (e.g. before Display_Init).
    if (stringEqualsIgnoreCase(command.command, "BATT")) {
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "BATT",
                           static_cast<unsigned>(Display_GetBatteryCalibratedMv()));
        return;
    }

    // Read-only: the raw (pre-calibration) battery voltage in millivolts.
    // Useful for working out a fresh calibration factor by comparing against a
    // multimeter reading.
    if (stringEqualsIgnoreCase(command.command, "BATT_RAW")) {
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "BATT_RAW",
                           static_cast<unsigned>(Display_GetBatteryRawMv()));
        return;
    }

    // Battery calibration scale factor in units of 1/1000 (1000 = no
    // correction). Accepts 500..2000.
    if (stringEqualsIgnoreCase(command.command, "BATT_CAL")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "BATT_CAL", config->battery_cal_milli);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value < 500u || value > 2000u ||
            !EXTERNAL_RADIO_SetBatteryCalibration(static_cast<uint16_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BATT_CAL");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "BATT_CAL", EXTERNAL_RADIO_GetConfig()->battery_cal_milli);
        return;
    }

    // Auto-calibrate from a multimeter reading: AT+BATT_CAL_AUTO=<actual_mv>.
    // Samples the raw voltage now, computes scale = actual_mv * 1000 / raw_mv,
    // clamps to the valid range, and persists it.
    if (stringEqualsIgnoreCase(command.command, "BATT_CAL_AUTO")) {
        unsigned long actual_mv = 0u;
        if (is_query || !parseUnsignedValue(command.value, &actual_mv) ||
            actual_mv < 1000u || actual_mv > 9000u) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BATT_CAL_AUTO");
            return;
        }
        const int raw_mv = Display_GetBatteryRawMv();
        if (raw_mv <= 0) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BATT_CAL_AUTO");
            return;
        }
        const unsigned long scale = (actual_mv * 1000ul + static_cast<unsigned long>(raw_mv) / 2ul) /
                                    static_cast<unsigned long>(raw_mv);
        if (scale < 500ul || scale > 2000ul ||
            !EXTERNAL_RADIO_SetBatteryCalibration(static_cast<uint16_t>(scale), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BATT_CAL_AUTO");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "BATT_CAL", EXTERNAL_RADIO_GetConfig()->battery_cal_milli);
        return;
    }
#endif

    if (stringEqualsIgnoreCase(command.command, "MIC_GAIN")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "MIC_GAIN", config->mic_volume);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value > 255u ||
            !EXTERNAL_RADIO_SetMicVolume(static_cast<uint8_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "MIC_GAIN");
            return;
        }
        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "MIC_GAIN", updated->mic_volume);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "MIC_PCM_GAIN")) {
        if (is_query) {
            char gain[16];
            formatMicPcmGain(config->mic_pcm_gain_milli, gain, sizeof(gain));
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "MIC_PCM_GAIN", gain);
            return;
        }
        uint16_t gain_milli = 0u;
        if (!parseMicPcmGain(command.value, &gain_milli) ||
            !EXTERNAL_RADIO_SetMicPcmGain(gain_milli, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "MIC_PCM_GAIN");
            return;
        }
        char gain[16];
        formatMicPcmGain(EXTERNAL_RADIO_GetConfig()->mic_pcm_gain_milli,
                         gain, sizeof(gain));
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "MIC_PCM_GAIN", gain);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "VOLUME")) {
        if (is_query) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOLUME", config->line_out_volume);
            return;
        }
        unsigned long value = 0u;
        if (!parseUnsignedValue(command.value, &value) || value > 255u ||
            !EXTERNAL_RADIO_SetLineOutVolume(static_cast<uint8_t>(value), true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOLUME");
            return;
        }
        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "VOLUME", updated->line_out_volume);
        return;
    }

    // Music player bring-up commands: AT+PLAY=/sdcard/music/a.wav, AT+PLAY=?
    // (current track), AT+STOP. UI/playlist control arrives with the player
    // screen; these stay as the serial/remote test path.
    if (stringEqualsIgnoreCase(command.command, "PLAY")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "PLAY",
                               MUSIC_IsPlaying() ? MUSIC_CurrentPath() : "(idle)");
            const MediaTrackInfo *track = MUSIC_GetTrackInfo();
            if (MUSIC_IsPlaying() && track != nullptr && track->title[0] != '\0') {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TITLE", track->title);
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ARTIST", track->artist);
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ALBUM", track->album);
            }
            return;
        }
        if (!MUSIC_PlayFile(command.value)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PLAY");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "PLAY", command.value);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "STOP")) {
        MUSIC_Stop();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "STOP", "OK");
        return;
    }

    // Heap census: AT+MEM logs the internal-DRAM snapshot (and per-task top
    // consumers when CONFIG_HEAP_TASK_TRACKING is enabled) to the serial log.
    if (stringEqualsIgnoreCase(command.command, "MEM")) {
        NRL_HEAP_Report();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", "see log");
        return;
    }

    // TF card maintenance. AT+SDMOUNT=1 retries the mount after a hot insert
    // (AT+SDMOUNT=? reports state). AT+SDFORMAT=YES ERASES the card and
    // formats it FAT in-device -- the rescue path for factory exFAT/NTFS
    // cards this FatFs build cannot read (also sidesteps Windows' 32 GB
    // FAT32 limit). Formatting a large card can block for tens of seconds.
    if (stringEqualsIgnoreCase(command.command, "SDMOUNT")) {
        const bool mounted = is_query ? STORAGE_SdMounted() : STORAGE_SdMountRetry();
        if (!is_query && mounted) {
            (void)PLAYLIST_Scan();
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SDMOUNT",
                           mounted ? STORAGE_SdMountPoint() : "(not mounted)");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "SDFORMAT")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "SDFORMAT");
            return;
        }
        if (!stringEqualsIgnoreCase(command.value, "YES")) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SDFORMAT",
                               "card will be ERASED; confirm with AT+SDFORMAT=YES");
            return;
        }
        if (!STORAGE_SdFormat()) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "SDFORMAT");
            return;
        }
        (void)PLAYLIST_Scan();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SDFORMAT", "OK");
        return;
    }

    // Net-radio favorite stations (services/radio_favorites.h):
    //   AT+RADIOLIST=?      -> AT+RADIOCNT/RADIOCUR + AT+RADIO<i>=<name> lines
    //   AT+RADIOLIST=<i>    -> one entry with its URL
    //   AT+RADIOADD=<name>,<url>  (URL detected at the ",http" boundary so
    //                              names may contain commas)
    //   AT+RADIODEL=<i>
    //   AT+RADIOPLAY=<i>    -> tune favorite i (AT+RADIOPLAY=? for status)
    //   AT+RADIONEXT=1 / AT+RADIOPREV=1 -> switch station; AT+STOP stops.
    if (stringEqualsIgnoreCase(command.command, "RADIOLIST")) {
        char name[RADIO_FAV_NAME_SIZE];
        char url[RADIO_FAV_URL_SIZE];
        char line[300];
        if (!is_query) {
            unsigned long index = 0UL;
            if (!parseUnsignedValue(command.value, &index) ||
                !RADIO_FAV_Get(index, name, sizeof(name), url, sizeof(url))) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "RADIOLIST");
                return;
            }
            snprintf(line, sizeof(line), "AT+RADIO%lu=%s,%s", index, name, url);
            appendReplyLine(result->payload, sizeof(result->payload), &result->payload_size, line);
            return;
        }
        const size_t count = RADIO_FAV_Count();
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "RADIOCNT",
                           static_cast<unsigned>(count));
        const int current = RADIO_FAV_CurrentIndex();
        if (current >= 0) {
            appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "RADIOCUR",
                               static_cast<unsigned>(current));
        }
        for (size_t i = 0; i < count; ++i) {
            if (!RADIO_FAV_Get(i, name, sizeof(name), nullptr, 0)) {
                break;
            }
            snprintf(line, sizeof(line), "AT+RADIO%u=%s", static_cast<unsigned>(i), name);
            appendReplyLine(result->payload, sizeof(result->payload), &result->payload_size, line);
        }
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "RADIOADD")) {
        char parse[sizeof(command.value)];
        snprintf(parse, sizeof(parse), "%s", command.value);
        char *url = nullptr;
        if (strncmp(parse, "http://", 7) == 0 || strncmp(parse, "https://", 8) == 0) {
            url = parse; // URL only, name defaults to the URL
        } else {
            char *split = strstr(parse, ",http");
            if (split != nullptr) {
                *split = '\0';
                url = split + 1;
            }
        }
        int index = -1;
        if (url == nullptr ||
            !RADIO_FAV_Set(-1, (url == parse) ? nullptr : parse, url, &index)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "RADIOADD");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "RADIOADD",
                           static_cast<unsigned>(index));
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "RADIODEL")) {
        unsigned long index = 0UL;
        if (is_query || !parseUnsignedValue(command.value, &index) ||
            !RADIO_FAV_Remove(index)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "RADIODEL");
            return;
        }
        appendUnsignedLine(result->payload, sizeof(result->payload), &result->payload_size, "RADIODEL",
                           static_cast<unsigned>(index));
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "RADIOPLAY") ||
        stringEqualsIgnoreCase(command.command, "RADIONEXT") ||
        stringEqualsIgnoreCase(command.command, "RADIOPREV")) {
        if (is_query) {
            const int current = RADIO_FAV_CurrentIndex();
            char name[RADIO_FAV_NAME_SIZE] = {};
            char status[300];
            if (current >= 0 && RADIO_FAV_Get(current, name, sizeof(name), nullptr, 0)) {
                snprintf(status, sizeof(status), "%d,%s%s", current, name,
                         MUSIC_IsPlaying() ? "" : " (stopped)");
            } else {
                snprintf(status, sizeof(status), "(none)");
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "RADIOPLAY", status);
            return;
        }
        bool ok;
        if (stringEqualsIgnoreCase(command.command, "RADIONEXT")) {
            ok = RADIO_FAV_Next();
        } else if (stringEqualsIgnoreCase(command.command, "RADIOPREV")) {
            ok = RADIO_FAV_Prev();
        } else {
            unsigned long index = 0UL;
            ok = parseUnsignedValue(command.value, &index) && RADIO_FAV_PlayIndex(index);
        }
        if (!ok) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", command.command);
            return;
        }
        char name[RADIO_FAV_NAME_SIZE] = {};
        (void)RADIO_FAV_Get(RADIO_FAV_CurrentIndex(), name, sizeof(name), nullptr, 0);
        char line[300];
        snprintf(line, sizeof(line), "AT+RADIOPLAY=%d,%s", RADIO_FAV_CurrentIndex(), name);
        appendReplyLine(result->payload, sizeof(result->payload), &result->payload_size, line);
        return;
    }

    // Video call camera TX: AT+VIDEO=ON|OFF|? (RX is always passive; open
    // the LCD Video page to watch the remote side).
    if (stringEqualsIgnoreCase(command.command, "VIDEO")) {
        if (is_query) {
            char status[48];
            snprintf(status, sizeof(status), "TX %s, RX %s",
                     VIDEO_TxEnabled() ? "ON" : "OFF",
                     VIDEO_Receiving() ? "ACTIVE" : "IDLE");
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VIDEO", status);
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) || !VIDEO_SetTxEnabled(enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VIDEO");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "VIDEO",
                           enabled ? "ON" : "OFF");
        return;
    }

    // xiaozhi AI assistant: AT+AI=wss://server/xiaozhi/v1/,token (configure),
    // AT+AI=ON|OFF, AT+AI=?; AT+AITALK=START|STOP for a push-to-talk turn.
    if (stringEqualsIgnoreCase(command.command, "AI")) {
        char status[224];
        if (is_query) {
            AI_Describe(status, sizeof(status));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AI", status);
            return;
        }
        bool enabled = false;
        if (parseBoolValue(command.value, &enabled)) {
            if (!AI_SetEnabled(enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "AI");
                return;
            }
        } else {
            char parse[224];
            snprintf(parse, sizeof(parse), "%.*s",
                     static_cast<int>(sizeof(parse) - 1u), command.value);
            char *token = strchr(parse, ',');
            if (token != nullptr) {
                *token++ = '\0';
            }
            if (!AI_Configure(parse, token)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "AI");
                return;
            }
        }
        AI_Describe(status, sizeof(status));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AI", status);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "AITALK")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AITALK",
                               AI_IsListening() ? "LISTENING" : "IDLE");
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "START")) {
            if (!AI_StartListen()) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "AITALK");
                return;
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AITALK", "LISTENING");
            return;
        }
        AI_StopListen();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AITALK", "IDLE");
        return;
    }

    // Music local output device: AT+OUTPUT=SPK (onboard hi-fi speaker) or
    // AT+OUTPUT=BT (Bluetooth headset via A2DP; falls back to the speaker
    // when the headset is unreachable). Applies from the next track.
    if (stringEqualsIgnoreCase(command.command, "OUTPUT")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OUTPUT",
                               (MUSIC_GetOutput() == MUSIC_OUTPUT_BT) ? "BT" : "SPK");
            return;
        }
        int output = -1;
        if (stringEqualsIgnoreCase(command.value, "SPK") ||
            stringEqualsIgnoreCase(command.value, "SPEAKER")) {
            output = MUSIC_OUTPUT_SPEAKER;
        } else if (stringEqualsIgnoreCase(command.value, "BT")) {
            output = MUSIC_OUTPUT_BT;
        }
        if (output < 0) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "OUTPUT");
            return;
        }
        MUSIC_SetOutput(output);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "OUTPUT",
                           (output == MUSIC_OUTPUT_BT) ? "BT" : "SPK");
        return;
    }

    // NRL TX voice codec: AT+CODEC=G711 (8k narrowband, packet type 1) or
    // AT+CODEC=OPUS (16k wideband, packet type 8). RX always accepts both.
    if (stringEqualsIgnoreCase(command.command, "CODEC")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "CODEC",
                               (NRLAudioBridge_GetVoiceCodec() == 1u) ? "OPUS" : "G711");
            return;
        }
        uint8_t codec = 0xFFu;
        if (stringEqualsIgnoreCase(command.value, "G711")) {
            codec = 0u;
        } else if (stringEqualsIgnoreCase(command.value, "OPUS")) {
            codec = 1u;
        }
        if (codec > 1u) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "CODEC");
            return;
        }
        if (!NRLAudioBridge_SetVoiceCodec(codec)) {
            // Opus pre-allocation failed; the codec stayed on G.711.
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "CODEC_NOMEM");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "CODEC",
                           (codec == 1u) ? "OPUS" : "G711");
        return;
    }

    // ESP-NOW off-grid voice link: AT+ESPNOW=ON|OFF|? (broadcast intercom
    // between NRL-ESP32 devices on the same WiFi channel, no server).
    if (stringEqualsIgnoreCase(command.command, "ESPNOW")) {
        if (is_query) {
            char peer[16] = {};
            ESPNOW_LINK_GetLastPeer(peer, sizeof(peer));
            char status[48];
            snprintf(status, sizeof(status), "%s%s%s",
                     ESPNOW_LINK_IsEnabled() ? "ON" : "OFF",
                     peer[0] != '\0' ? " last=" : "",
                     peer);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ESPNOW", status);
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) || !ESPNOW_LINK_SetEnabled(enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "ESPNOW");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ESPNOW",
                           enabled ? "ON" : "OFF");
        return;
    }

    // Independent ESP-NOW receive switch (persisted, defaults ON): incoming
    // intercom voice is heard whenever this is on, regardless of AT+ESPNOW.
    if (stringEqualsIgnoreCase(command.command, "ESPNOW_RX")) {
        if (!is_query) {
            bool enabled = false;
            if (!parseBoolValue(command.value, &enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "ESPNOW_RX");
                return;
            }
            ESPNOW_LINK_SetRxEnabled(enabled);
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ESPNOW_RX",
                           ESPNOW_LINK_IsRxEnabled() ? "ON" : "OFF");
        return;
    }

    // ESP-NOW TX voice codec, independent of the NRL AT+CODEC:
    // AT+ESPNOW_CODEC=G711|OPUS|?. RX always auto-detects both.
    if (stringEqualsIgnoreCase(command.command, "ESPNOW_CODEC")) {
        if (!is_query) {
            uint8_t codec = 0xFFu;
            if (stringEqualsIgnoreCase(command.value, "G711")) {
                codec = 0u;
            } else if (stringEqualsIgnoreCase(command.value, "OPUS")) {
                codec = 1u;
            }
            if (codec > 1u) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "ESPNOW_CODEC");
                return;
            }
            if (!ESPNOW_LINK_SetTxCodec(codec)) {
                // Opus pre-allocation failed; the codec stayed on G.711.
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "CODEC_NOMEM");
                return;
            }
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ESPNOW_CODEC",
                           (ESPNOW_LINK_GetTxCodec() == 1u) ? "OPUS" : "G711");
        return;
    }

#if NRL_HAS_SIGNALING
    // No-screen boards (BH4TDV 3188, S31 Function CoreBoard) compile the
    // signaling/CW/MDC1200/DTMF services out; hide their AT commands too so
    // they report unsupported instead of a misleading all-OFF state.

    // CTCSS/PL receive detection. The master command controls both sources;
    // the route commands below keep MIC and NRL independently selectable.
    if (stringEqualsIgnoreCase(command.command, "CTCSS")) {
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        if (!is_query) {
            bool enabled = false;
            if (!parseBoolValue(command.value, &enabled) ||
                !SIGNALING_SetCtcssRoute(SIGNAL_ROUTE_RX_MIC, enabled) ||
                !SIGNALING_SetCtcssRoute(SIGNAL_ROUTE_RX_NRL, enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", "CTCSS");
                return;
            }
            cfg.ctcss_rx_mic = enabled;
            cfg.ctcss_rx_nrl = enabled;
        }
        char status[48];
        snprintf(status, sizeof(status), "RXMIC=%s,RXNRL=%s",
                 cfg.ctcss_rx_mic ? "ON" : "OFF",
                 cfg.ctcss_rx_nrl ? "ON" : "OFF");
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "CTCSS", status);
        return;
    }

    struct CtcssAtRoute {
        const char *command;
        SignalingRoute route;
    };
    static const CtcssAtRoute ctcss_routes[] = {
        {"CTCSS_RX_MIC", SIGNAL_ROUTE_RX_MIC},
        {"CTCSS_RX_NRL", SIGNAL_ROUTE_RX_NRL},
    };
    for (const CtcssAtRoute &entry : ctcss_routes) {
        if (!stringEqualsIgnoreCase(command.command, entry.command)) continue;
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        bool enabled = entry.route == SIGNAL_ROUTE_RX_MIC
                           ? cfg.ctcss_rx_mic : cfg.ctcss_rx_nrl;
        if (!is_query && (!parseBoolValue(command.value, &enabled) ||
                          !SIGNALING_SetCtcssRoute(entry.route, enabled))) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", entry.command);
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, entry.command,
                           enabled ? "ON" : "OFF");
        return;
    }

    // CW receive decoding mirrors MDC: MIC and NRL downlink are independently
    // selectable. AT+CW is a convenient master for both receive sources.
    if (stringEqualsIgnoreCase(command.command, "CW")) {
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        if (!is_query) {
            bool enabled = false;
            if (!parseBoolValue(command.value, &enabled) ||
                !SIGNALING_SetCwRoute(SIGNAL_ROUTE_RX_MIC, enabled) ||
                !SIGNALING_SetCwRoute(SIGNAL_ROUTE_RX_NRL, enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", "CW");
                return;
            }
            cfg.cw_rx_mic = enabled;
            cfg.cw_rx_nrl = enabled;
        }
        char status[48];
        snprintf(status, sizeof(status), "RXMIC=%s,RXNRL=%s",
                 cfg.cw_rx_mic ? "ON" : "OFF", cfg.cw_rx_nrl ? "ON" : "OFF");
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "CW", status);
        return;
    }
    struct CwAtRoute { const char *command; SignalingRoute route; };
    static const CwAtRoute cw_routes[] = {
        {"CW_RX_MIC", SIGNAL_ROUTE_RX_MIC}, {"CW_RX_NRL", SIGNAL_ROUTE_RX_NRL},
    };
    for (const CwAtRoute &entry : cw_routes) {
        if (!stringEqualsIgnoreCase(command.command, entry.command)) continue;
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        bool enabled = entry.route == SIGNAL_ROUTE_RX_MIC ? cfg.cw_rx_mic : cfg.cw_rx_nrl;
        if (!is_query && (!parseBoolValue(command.value, &enabled) ||
                          !SIGNALING_SetCwRoute(entry.route, enabled))) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", entry.command);
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, entry.command, enabled ? "ON" : "OFF");
        return;
    }

    // CW practice configuration: character set (KOCH / LETTERS / DIGITS /
    // CUSTOM:...) and adaptive speed. Values persist in NVS.
    if (stringEqualsIgnoreCase(command.command, "CWSET")) {
        if (!is_query) {
            CwCharset charset = CW_CHARSET_KOCH;
            const char *custom = nullptr;
            bool valid = true;
            if (stringEqualsIgnoreCase(command.value, "KOCH")) {
                charset = CW_CHARSET_KOCH;
            } else if (stringEqualsIgnoreCase(command.value, "LETTERS")) {
                charset = CW_CHARSET_LETTERS;
            } else if (stringEqualsIgnoreCase(command.value, "DIGITS")) {
                charset = CW_CHARSET_DIGITS;
            } else if (strncasecmp(command.value, "CUSTOM", 6u) == 0) {
                charset = CW_CHARSET_CUSTOM;
                custom = command.value[6] == ':' ? command.value + 7 : nullptr;
            } else {
                valid = false;
            }
            if (!valid) {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", "CWSET");
                return;
            }
            CW_SERVICE_SetCharset(charset, custom);
        }
        static const char *const kCharsetNames[] = {"KOCH", "LETTERS", "DIGITS", "CUSTOM"};
        CwSnapshot cw{};
        CW_SERVICE_GetSnapshot(&cw);
        char custom[40];
        CW_SERVICE_GetCustomCharset(custom, sizeof(custom));
        char status[128];
        snprintf(status, sizeof(status), "%s,LV=%u,WPM=%u,ADAPT=%s,CUSTOM=%s",
                 kCharsetNames[cw.charset <= CW_CHARSET_CUSTOM ? cw.charset : 0u],
                 static_cast<unsigned>(cw.koch_unlocked),
                 static_cast<unsigned>(cw.wpm),
                 cw.adaptive_wpm ? "ON" : "OFF", custom[0] != '\0' ? custom : "-");
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "CWSET", status);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "CWADAPT")) {
        CwSnapshot cw{};
        CW_SERVICE_GetSnapshot(&cw);
        bool enabled = cw.adaptive_wpm;
        if (!is_query && !parseBoolValue(command.value, &enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "CWADAPT");
            return;
        }
        if (!is_query) CW_SERVICE_SetAdaptiveWpm(enabled);
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "CWADAPT", enabled ? "ON" : "OFF");
        return;
    }

    // MDC1200/DTMF signaling. Route switches are independent; MDC/DTMF
    // payloads are pre-generated into PSRAM when their IDs change.
    if (stringEqualsIgnoreCase(command.command, "MDC") ||
        stringEqualsIgnoreCase(command.command, "DTMF")) {
        const bool mdc = stringEqualsIgnoreCase(command.command, "MDC");
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        if (is_query) {
            char status[128];
            if (mdc) {
                snprintf(status, sizeof(status), "ID=%04X,OP=%02X,ARG=%02X,RXMIC=%s,RXNRL=%s,TXNRL=%s,TXSPK=%s",
                         cfg.mdc_unit_id, cfg.mdc_opcode, cfg.mdc_argument,
                         cfg.mdc_rx_mic ? "ON" : "OFF", cfg.mdc_rx_nrl ? "ON" : "OFF",
                         cfg.mdc_tx_nrl ? "ON" : "OFF", cfg.mdc_tx_speaker ? "ON" : "OFF");
            } else {
                snprintf(status, sizeof(status), "ID=%s,RXMIC=%s,RXNRL=%s,TXNRL=%s,TXSPK=%s",
                         cfg.dtmf_digits, cfg.dtmf_rx_mic ? "ON" : "OFF",
                         cfg.dtmf_rx_nrl ? "ON" : "OFF", cfg.dtmf_tx_nrl ? "ON" : "OFF",
                         cfg.dtmf_tx_speaker ? "ON" : "OFF");
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               mdc ? "MDC" : "DTMF", status);
            return;
        }
        bool ok = false;
        if (mdc) {
            char value[sizeof(command.value)];
            snprintf(value, sizeof(value), "%s", command.value);
            char *arg_text = strchr(value, ',');
            char *id_text = arg_text != nullptr ? strchr(arg_text + 1, ',') : nullptr;
            if (arg_text != nullptr && id_text != nullptr) {
                *arg_text++ = '\0';
                *id_text++ = '\0';
                unsigned long op = 0, arg = 0, unit_id = 0;
                ok = parseHexValue(value, &op) && op <= 0xFFUL &&
                     parseHexValue(arg_text, &arg) && arg <= 0xFFUL &&
                     parseHexValue(id_text, &unit_id) && unit_id <= 0xFFFFUL &&
                     SIGNALING_SetMdcPacket(static_cast<uint8_t>(op), static_cast<uint8_t>(arg),
                                            static_cast<uint16_t>(unit_id));
            }
        } else {
            ok = SIGNALING_SetDtmfDigits(command.value);
        }
        if (!ok) appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", mdc ? "MDC" : "DTMF");
        else appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, mdc ? "MDC" : "DTMF", command.value);
        return;
    }

    struct SignalingAtRoute {
        const char *command;
        bool mdc;
        SignalingRoute route;
    };
    static const SignalingAtRoute signaling_routes[] = {
        {"MDC_RX_MIC", true, SIGNAL_ROUTE_RX_MIC}, {"MDC_RX_NRL", true, SIGNAL_ROUTE_RX_NRL},
        {"MDC_TX_NRL", true, SIGNAL_ROUTE_TX_NRL}, {"MDC_TX_SPK", true, SIGNAL_ROUTE_TX_SPEAKER},
        {"DTMF_RX_MIC", false, SIGNAL_ROUTE_RX_MIC}, {"DTMF_RX_NRL", false, SIGNAL_ROUTE_RX_NRL},
        {"DTMF_TX_NRL", false, SIGNAL_ROUTE_TX_NRL}, {"DTMF_TX_SPK", false, SIGNAL_ROUTE_TX_SPEAKER},
    };
    for (const SignalingAtRoute &entry : signaling_routes) {
        if (!stringEqualsIgnoreCase(command.command, entry.command)) continue;
        SignalingConfig cfg{};
        SIGNALING_GetConfig(&cfg);
        bool enabled = false;
        if (entry.mdc) {
            if (entry.route == SIGNAL_ROUTE_RX_MIC) enabled = cfg.mdc_rx_mic;
            else if (entry.route == SIGNAL_ROUTE_RX_NRL) enabled = cfg.mdc_rx_nrl;
            else if (entry.route == SIGNAL_ROUTE_TX_NRL) enabled = cfg.mdc_tx_nrl;
            else enabled = cfg.mdc_tx_speaker;
        } else {
            if (entry.route == SIGNAL_ROUTE_RX_MIC) enabled = cfg.dtmf_rx_mic;
            else if (entry.route == SIGNAL_ROUTE_RX_NRL) enabled = cfg.dtmf_rx_nrl;
            else if (entry.route == SIGNAL_ROUTE_TX_NRL) enabled = cfg.dtmf_tx_nrl;
            else enabled = cfg.dtmf_tx_speaker;
        }
        if (!is_query) {
            if (!parseBoolValue(command.value, &enabled) ||
                !(entry.mdc ? SIGNALING_SetMdcRoute(entry.route, enabled)
                            : SIGNALING_SetDtmfRoute(entry.route, enabled))) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", entry.command);
                return;
            }
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           entry.command, enabled ? "ON" : "OFF");
        return;
    }
#endif // NRL_HAS_SIGNALING

    // APRS transceiver family:
    //   AT+APRS=ON|OFF|?          master switch / status summary
    //   AT+APRS_NET=ON|OFF        APRS-IS uplink/downlink
    //   AT+APRS_TX=ON|OFF         AFSK beacon out through the radio
    //   AT+APRS_RX=ON|OFF         demodulate radio audio
    //   AT+APRS_NRLTX=ON|OFF      AFSK audio out through the NRL network
    //   AT+APRS_NRLRX=ON|OFF      demodulate NRL network audio
    //   AT+APRS_AUTO=ON|OFF       speed/movement-adaptive beacon interval
    //   AT+APRS_FIXED=ON|OFF      allow default-position beacons without GPS
    //   AT+GPS_POWER=ON|OFF       GPS module power; OFF also stops the UART2
    //                             NMEA intake (no argument reports the state)
    //   AT+APRS_SERVER=host:port  APRS-IS server
    //   AT+APRS_SSID=0..15        SSID appended to the radio callsign
    //   AT+APRS_SYMBOL=/I         symbol table+code (TCP/IP by default)
    //   AT+APRS_INTERVAL=60       beacon interval, seconds
    //   AT+APRS_POS=ddmm.mmmm,dddmm.mmmm
    //                              default WGS-84 position (N/E automatic);
    //                              plain decimal degrees also accepted
    //   AT+APRS_PATH=WIDE1-1      RF digi path
    //   AT+APRS_COMMENT=text      beacon comment
    //   AT+APRS_BEACON            queue a beacon right now
    //   AT+APRS_MSG=DEST,text     send a text message to callsign DEST
    //   AT+APRS_FWD=DIR,ON|OFF    gateway forwarding between MIC(RF)/NRL/APRS-IS;
    //                             DIR = RF2IS|IS2RF|NRL2IS|IS2NRL|RF2NRL|NRL2RF
    //   AT+APRS_LIST              recent stations heard
    if (stringEqualsIgnoreCase(command.command, "APRS")) {
        if (is_query) {
            AprsConfig cfg;
            APRS_SERVICE_GetConfig(&cfg);
            char status[192];
            snprintf(status, sizeof(status), "%s net=%s%s rf_tx=%s rf_rx=%s nrl_tx=%s nrl_rx=%s fwd=%d%d%d%d%d%d auto=%s fixed=%s gps=%s pwr=%s rx=%lu tx=%lu",
                     cfg.enabled ? "ON" : "OFF",
                     cfg.net_enabled ? "ON" : "OFF",
                     APRS_SERVICE_IsNetConnected() ? "(conn)" : "",
                     cfg.rf_tx_enabled ? "ON" : "OFF",
                     cfg.rf_rx_enabled ? "ON" : "OFF",
                     cfg.nrl_tx_enabled ? "ON" : "OFF",
                     cfg.nrl_rx_enabled ? "ON" : "OFF",
                     (int)cfg.fwd[APRS_FWD_RF_TO_IS], (int)cfg.fwd[APRS_FWD_IS_TO_RF],
                     (int)cfg.fwd[APRS_FWD_NRL_TO_IS], (int)cfg.fwd[APRS_FWD_IS_TO_NRL],
                     (int)cfg.fwd[APRS_FWD_RF_TO_NRL], (int)cfg.fwd[APRS_FWD_NRL_TO_RF],
                     cfg.auto_interval ? "ON" : "OFF",
                     cfg.fixed_beacon_without_gps ? "ON" : "OFF",
                     APRS_SERVICE_GpsHasFix() ? "FIX" : "NO",
                     cfg.gps_power_enabled ? "ON" : "OFF",
                     static_cast<unsigned long>(APRS_SERVICE_GetRxCount()),
                     static_cast<unsigned long>(APRS_SERVICE_GetTxCount()));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS", status);
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) || !APRS_SERVICE_SetEnabled(enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS",
                           enabled ? "ON" : "OFF");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_NET") ||
        stringEqualsIgnoreCase(command.command, "APRS_TX") ||
        stringEqualsIgnoreCase(command.command, "APRS_RX") ||
        stringEqualsIgnoreCase(command.command, "APRS_NRLTX") ||
        stringEqualsIgnoreCase(command.command, "APRS_NRLRX") ||
        stringEqualsIgnoreCase(command.command, "APRS_AUTO") ||
        stringEqualsIgnoreCase(command.command, "APRS_FIXED")) {
        AprsConfig cfg;
        APRS_SERVICE_GetConfig(&cfg);
        const bool is_net = stringEqualsIgnoreCase(command.command, "APRS_NET");
        const bool is_tx = stringEqualsIgnoreCase(command.command, "APRS_TX");
        const bool is_nrl_tx = stringEqualsIgnoreCase(command.command, "APRS_NRLTX");
        const bool is_nrl_rx = stringEqualsIgnoreCase(command.command, "APRS_NRLRX");
        const bool is_auto = stringEqualsIgnoreCase(command.command, "APRS_AUTO");
        const bool is_fixed = stringEqualsIgnoreCase(command.command, "APRS_FIXED");
        if (!is_query) {
            bool enabled = false;
            bool ok = parseBoolValue(command.value, &enabled);
            if (ok) {
                if (is_net) {
                    ok = APRS_SERVICE_SetNetEnabled(enabled);
                } else if (is_tx) {
                    ok = APRS_SERVICE_SetRfTxEnabled(enabled);
                } else if (is_nrl_tx) {
                    ok = APRS_SERVICE_SetNrlTxEnabled(enabled);
                } else if (is_nrl_rx) {
                    ok = APRS_SERVICE_SetNrlRxEnabled(enabled);
                } else if (is_auto) {
                    ok = APRS_SERVICE_SetAutoInterval(enabled);
                } else if (is_fixed) {
                    ok = APRS_SERVICE_SetFixedBeaconWithoutGps(enabled);
                } else {
                    ok = APRS_SERVICE_SetRfRxEnabled(enabled);
                }
            }
            if (!ok) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", command.command);
                return;
            }
            APRS_SERVICE_GetConfig(&cfg);
        }
        const bool state = is_net ? cfg.net_enabled
                                  : (is_tx ? cfg.rf_tx_enabled
                                           : (is_nrl_tx ? cfg.nrl_tx_enabled
                                                        : (is_nrl_rx ? cfg.nrl_rx_enabled
                                                                     : (is_auto ? cfg.auto_interval
                                                                                : (is_fixed ? cfg.fixed_beacon_without_gps
                                                                                            : cfg.rf_rx_enabled)))));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           command.command, state ? "ON" : "OFF");
        return;
    }

    // GPS module power: drives the GPS_EN line where the hardware has one
    // and always gates the UART2 NMEA intake. No argument (or "=?") reads
    // back the current state.
    if (stringEqualsIgnoreCase(command.command, "GPS_POWER")) {
        if (!is_query && command.value[0] != '\0') {
            bool enabled = false;
            if (!parseBoolValue(command.value, &enabled) ||
                !APRS_SERVICE_SetGpsPower(enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "GPS_POWER");
                return;
            }
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "GPS_POWER", APRS_SERVICE_GpsPowerEnabled() ? "ON" : "OFF");
        return;
    }

    // Gateway forwarding switches between the three APRS channels:
    //   AT+APRS_FWD=?                 list all six directions
    //   AT+APRS_FWD=RF2IS,ON          set one direction (RF2IS|IS2RF|NRL2IS|
    //                                 IS2NRL|RF2NRL|NRL2RF)
    if (stringEqualsIgnoreCase(command.command, "APRS_FWD")) {
        static const char *dir_names[APRS_FWD_COUNT] = {
            "RF2IS", "IS2RF", "NRL2IS", "IS2NRL", "RF2NRL", "NRL2RF"};
        AprsConfig cfg;
        APRS_SERVICE_GetConfig(&cfg);
        if (is_query || command.value[0] == '\0') {
            char states[64] = {};
            size_t used = 0;
            for (size_t i = 0; i < APRS_FWD_COUNT && used + 10 < sizeof(states); ++i) {
                used += static_cast<size_t>(snprintf(
                    states + used, sizeof(states) - used, "%s%s=%s",
                    i > 0 ? " " : "", dir_names[i],
                    cfg.fwd[i] ? "ON" : "OFF"));
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_FWD", states);
            return;
        }
        char dir_name[8] = {};
        char bool_part[8] = {};
        if (sscanf(command.value, "%7[^,],%7s", dir_name, bool_part) != 2) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_FWD");
            return;
        }
        AprsFwdDir dir = APRS_FWD_COUNT;
        for (size_t i = 0; i < APRS_FWD_COUNT; ++i) {
            if (stringEqualsIgnoreCase(dir_name, dir_names[i])) {
                dir = static_cast<AprsFwdDir>(i);
                break;
            }
        }
        bool enabled = false;
        if (dir == APRS_FWD_COUNT || !parseBoolValue(bool_part, &enabled) ||
            !APRS_SERVICE_SetFwdEnabled(dir, enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_FWD");
            return;
        }
        char reply[24];
        snprintf(reply, sizeof(reply), "%s=%s", dir_names[dir], enabled ? "ON" : "OFF");
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_FWD", reply);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_SERVER")) {
        if (!is_query) {
            char host[65] = {};
            unsigned port = 14580;
            const char *colon = strrchr(command.value, ':');
            if (colon != nullptr && colon != command.value) {
                const size_t host_len = static_cast<size_t>(colon - command.value);
                if (host_len >= sizeof(host) || sscanf(colon + 1, "%u", &port) != 1) {
                    appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_SERVER");
                    return;
                }
                memcpy(host, command.value, host_len);
            } else {
                snprintf(host, sizeof(host), "%.64s", command.value);
            }
            if (port == 0 || port > 65535u || !APRS_SERVICE_SetServer(host, static_cast<uint16_t>(port))) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_SERVER");
                return;
            }
        }
        AprsConfig cfg;
        APRS_SERVICE_GetConfig(&cfg);
        char server[80];
        snprintf(server, sizeof(server), "%s:%u", cfg.server_host, static_cast<unsigned>(cfg.server_port));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_SERVER", server);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_SSID")) {
        AprsConfig cfg;
        if (!is_query) {
            unsigned ssid = 0;
            if (sscanf(command.value, "%u", &ssid) != 1 || ssid > 15u ||
                !APRS_SERVICE_SetSsid(static_cast<uint8_t>(ssid))) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_SSID");
                return;
            }
        }
        APRS_SERVICE_GetConfig(&cfg);
        char text[8];
        snprintf(text, sizeof(text), "%u", static_cast<unsigned>(cfg.ssid));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_SSID", text);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_SYMBOL")) {
        AprsConfig cfg;
        if (!is_query) {
            if (strlen(command.value) != 2u ||
                !APRS_SERVICE_SetSymbol(command.value[0], command.value[1])) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_SYMBOL");
                return;
            }
        }
        APRS_SERVICE_GetConfig(&cfg);
        char text[4] = {cfg.symbol_table, cfg.symbol_code, '\0'};
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_SYMBOL", text);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_INTERVAL")) {
        AprsConfig cfg;
        if (!is_query) {
            unsigned seconds = 0;
            if (sscanf(command.value, "%u", &seconds) != 1 || seconds > 65535u ||
                !APRS_SERVICE_SetBeaconInterval(static_cast<uint16_t>(seconds))) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_INTERVAL");
                return;
            }
        }
        APRS_SERVICE_GetConfig(&cfg);
        char text[8];
        snprintf(text, sizeof(text), "%u", static_cast<unsigned>(cfg.beacon_interval_s));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_INTERVAL", text);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_POS")) {
        if (!is_query) {
            double lat = 0.0, lon = 0.0;
            const char *comma = strchr(command.value, ',');
            if (comma == nullptr) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_POS");
                return;
            }
            char lat_text[24] = {};
            const size_t lat_len = static_cast<size_t>(comma - command.value);
            if (lat_len == 0u || lat_len >= sizeof(lat_text)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_POS");
                return;
            }
            memcpy(lat_text, command.value, lat_len);
            if (!APRS_SERVICE_ParseAprsCoord(lat_text, true, &lat) ||
                !APRS_SERVICE_ParseAprsCoord(comma + 1, false, &lon) ||
                !APRS_SERVICE_SetDefaultPosition(lat, lon)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_POS");
                return;
            }
        }
        double lat = 0.0, lon = 0.0, alt = 0.0;
        const bool fix = APRS_SERVICE_GetOwnPosition(&lat, &lon, &alt);
        char text[64];
        char lat_text[16], lon_text[16];
        APRS_SERVICE_FormatAprsCoord(lat, true, lat_text, sizeof(lat_text));
        APRS_SERVICE_FormatAprsCoord(lon, false, lon_text, sizeof(lon_text));
        snprintf(text, sizeof(text), "%s,%s %s", lat_text, lon_text, fix ? "GPS" : "DEFAULT");
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_POS", text);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_PATH")) {
        AprsConfig cfg;
        if (!is_query) {
            if (!APRS_SERVICE_SetPath(command.value)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_PATH");
                return;
            }
        }
        APRS_SERVICE_GetConfig(&cfg);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_PATH",
                           cfg.path[0] != '\0' ? cfg.path : "(none)");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_COMMENT")) {
        AprsConfig cfg;
        if (!is_query) {
            if (!APRS_SERVICE_SetComment(command.value)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_COMMENT");
                return;
            }
        }
        APRS_SERVICE_GetConfig(&cfg);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_COMMENT",
                           cfg.comment[0] != '\0' ? cfg.comment : "(none)");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "APRS_BEACON")) {
        if (!APRS_SERVICE_SendBeaconNow()) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_OFF");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_BEACON", "QUEUED");
        return;
    }

    // Manual text message: AT+APRS_MSG=DEST,text (DEST = callsign[-SSID]).
    if (stringEqualsIgnoreCase(command.command, "APRS_MSG")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_MSG",
                               "DEST,text");
            return;
        }
        const char *comma = strchr(command.value, ',');
        if (comma == nullptr || comma == command.value) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_MSG");
            return;
        }
        char dest[16] = {};
        const size_t dest_len = static_cast<size_t>(comma - command.value);
        if (dest_len >= sizeof(dest)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_MSG");
            return;
        }
        memcpy(dest, command.value, dest_len);
        if (!APRS_SERVICE_SendMessage(dest, comma + 1)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_MSG");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_MSG", "QUEUED");
        return;
    }

    // Station list. Replies must fit the 1024-byte remote-AT UDP budget, so
    // cap the station count and keep each line compact.
    if (stringEqualsIgnoreCase(command.command, "APRS_LIST")) {
        PsramScratch<AprsStationInfo> stations(8u);
        if (!stations) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "APRS_LIST");
            return;
        }
        const size_t count = APRS_SERVICE_GetStations(stations.get(), 8);
        if (count == 0) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "APRS_LIST", "EMPTY");
            return;
        }
        for (size_t i = 0; i < count; ++i) {
            const AprsStationInfo &s = stations.get()[i];
            char line[104];
            char spd[16] = "-";
            if (!isnan(s.speed_kmh)) {
                snprintf(spd, sizeof(spd), "%.0fkm/h", static_cast<double>(s.speed_kmh));
            } else if (!isnan(s.derived_speed_kmh)) {
                snprintf(spd, sizeof(spd), "~%.0fkm/h", static_cast<double>(s.derived_speed_kmh));
            }
            char dist[16] = "-";
            if (!isnan(s.distance_km)) {
                snprintf(dist, sizeof(dist), "%.1fkm", static_cast<double>(s.distance_km));
            }
            snprintf(line, sizeof(line), "%.4f,%.4f %s %s %s %lus",
                     static_cast<double>(s.lat), static_cast<double>(s.lon),
                     dist, spd, s.via_rf ? "RF" : "IS",
                     static_cast<unsigned long>(s.age_s));
            if (!appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                    s.name, line)) {
                break;
            }
        }
        return;
    }

    // Active mutually exclusive network voice mode: AT+COMM_MODE=NRL|FMO|DMR|?
    if (stringEqualsIgnoreCase(command.command, "COMM_MODE")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "COMM_MODE", COMM_MODE_Name(COMM_MODE_Get()));
            return;
        }
        CommMode target = COMM_MODE_COUNT;
        if (stringEqualsIgnoreCase(command.value, "NRL")) target = COMM_MODE_NRL;
        else if (stringEqualsIgnoreCase(command.value, "FMO")) target = COMM_MODE_FMO;
        else if (stringEqualsIgnoreCase(command.value, "DMR")) target = COMM_MODE_DMR;
        if (target == COMM_MODE_COUNT || !COMM_MODE_Set(target, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "COMM_MODE");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "COMM_MODE", COMM_MODE_Name(COMM_MODE_Get()));
        return;
    }

    // DMR AMBE+2 configuration & live xombe benchmark:
    //   AT+DMR?                  -> status + config summary
    //   AT+DMR_SERVER=host:port  -> Homebrew MMDVM master
    //   AT+DMR_PASS=password     -> Hotspot security password
    //   AT+DMR_ID=4601234        -> 7-digit DMR subscriber ID
    //   AT+DMR_ESSID=1           -> 0..99 ESSID suffix
    //   AT+DMR_TG=46001          -> Talkgroup (prefix P e.g. P9990 for private call)
    //   AT+DMR_SLOT=2            -> Timeslot 1 or 2
    //   AT+DMR_CC=1              -> Color Code 1..15
    //   AT+DMR_BENCH             -> Run 50-frame xombe encode/decode benchmark
    if (stringEqualsIgnoreCase(command.command, "DMR")) {
        DmrConfig cfg = {};
        DmrLinkStatus st = {};
        DMR_GetConfig(&cfg);
        DMR_GetLinkStatus(&st);
        char line[192];
        snprintf(line, sizeof(line),
                 "mode=%s state=%s host=%s:%u id=%lu essid=%u tg=%lu(%s) ts=%u cc=%u rx=%lu tx=%lu enc=%luus dec=%luus",
                 COMM_MODE_Name(COMM_MODE_Get()), st.state_text, cfg.host,
                 static_cast<unsigned>(cfg.port),
                 static_cast<unsigned long>(cfg.dmr_id),
                 static_cast<unsigned>(cfg.essid),
                 static_cast<unsigned long>(cfg.tg_id),
                 cfg.private_call ? "PC" : "TG",
                 static_cast<unsigned>(cfg.slot),
                 static_cast<unsigned>(cfg.color_code),
                 static_cast<unsigned long>(st.rx_frames),
                 static_cast<unsigned long>(st.tx_frames),
                 static_cast<unsigned long>(st.enc_last_us),
                 static_cast<unsigned long>(st.dec_last_us));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR", line);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_BENCH")) {
        DmrBenchResult br = {};
        if (!DMR_RunBenchmark(&br)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "DMR_BENCH");
            return;
        }
        char line[160];
        snprintf(line, sizeof(line),
                 "frames=%lu quant=%s enc_avg=%luus enc_max=%luus dec_avg=%luus dec_max=%luus",
                 static_cast<unsigned long>(br.frames),
                 br.open_quant ? "OPEN" : "CLOSED",
                 static_cast<unsigned long>(br.enc_avg_us),
                 static_cast<unsigned long>(br.enc_max_us),
                 static_cast<unsigned long>(br.dec_avg_us),
                 static_cast<unsigned long>(br.dec_max_us));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_BENCH", line);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_LOOKUP")) {
        unsigned long id = 0UL;
        if (is_query || !parseUnsignedValue(command.value, &id) || id == 0UL || id > 16777215UL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "DMR_LOOKUP");
            return;
        }
        char cs[16] = {};
        const bool hit = DMR_Dir_Lookup(static_cast<uint32_t>(id), cs, sizeof(cs));
        char out_val[32];
        snprintf(out_val, sizeof(out_val), "%lu=%s", id, hit ? cs : "PENDING");
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_LOOKUP", out_val);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_DIR_SYNC")) {
        if (is_query) {
            DmrDirStatus ds = {};
            DMR_Dir_GetStatus(&ds);
            char out_val[96];
            snprintf(out_val, sizeof(out_val), "db=%lu cache=%lu updating=%u kb=%lu matched=%lu st=%s",
                     static_cast<unsigned long>(ds.db_count),
                     static_cast<unsigned long>(ds.cache_count),
                     ds.updating ? 1u : 0u,
                     static_cast<unsigned long>(ds.progress_kb),
                     static_cast<unsigned long>(ds.matched_count),
                     ds.status_text);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "DMR_DIR_SYNC", out_val);
            return;
        }
        const DmrDirScope scope = stringEqualsIgnoreCase(command.value, "ASIA")
                                      ? DMR_DIR_SCOPE_ASIA
                                      : DMR_DIR_SCOPE_CN_HK_TW;
        const bool started = DMR_Dir_StartUpdate(scope);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_DIR_SYNC", started ? "STARTED" : "BUSY_OR_OFFLINE");
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_SERVER")) {
        DmrConfig cfg = {};
        DMR_GetConfig(&cfg);
        if (!is_query) {
            const char *colon = strrchr(command.value, ':');
            if (colon != nullptr) {
                const size_t hlen = static_cast<size_t>(colon - command.value);
                const size_t copy = hlen < DMR_HOST_MAX ? hlen : DMR_HOST_MAX;
                memcpy(cfg.host, command.value, copy);
                cfg.host[copy] = '\0';
                unsigned long p = 0UL;
                if (parseUnsignedValue(colon + 1, &p) && p >= 1UL && p <= 65535UL) {
                    cfg.port = static_cast<uint16_t>(p);
                }
            } else {
                snprintf(cfg.host, sizeof(cfg.host), "%.*s",
                         static_cast<int>(sizeof(cfg.host) - 1u), command.value);
            }
            (void)DMR_SetConfig(&cfg, true);
        }
        char val[96];
        snprintf(val, sizeof(val), "%s:%u", cfg.host, static_cast<unsigned>(cfg.port));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_SERVER", val);
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_CALL")) {
        DmrConfig cfg = {};
        DMR_GetConfig(&cfg);
        if (!is_query) {
            snprintf(cfg.callsign, sizeof(cfg.callsign), "%.*s",
                     static_cast<int>(sizeof(cfg.callsign) - 1u), command.value);
            (void)DMR_SetConfig(&cfg, true);
            DMR_GetConfig(&cfg);
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_CALL", cfg.callsign[0] != '\0' ? cfg.callsign : "N0CALL");
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_PASS")) {
        DmrConfig cfg = {};
        DMR_GetConfig(&cfg);
        if (!is_query) {
            snprintf(cfg.password, sizeof(cfg.password), "%.*s",
                     static_cast<int>(sizeof(cfg.password) - 1u), command.value);
            (void)DMR_SetConfig(&cfg, true);
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "DMR_PASS", "OK");
        return;
    }
    if (stringEqualsIgnoreCase(command.command, "DMR_ID") ||
        stringEqualsIgnoreCase(command.command, "DMR_ESSID") ||
        stringEqualsIgnoreCase(command.command, "DMR_TG") ||
        stringEqualsIgnoreCase(command.command, "DMR_SLOT") ||
        stringEqualsIgnoreCase(command.command, "DMR_CC")) {
        DmrConfig cfg = {};
        DMR_GetConfig(&cfg);
        if (!is_query) {
            const char *val_str = command.value;
            bool priv_prefix = false;
            if (stringEqualsIgnoreCase(command.command, "DMR_TG") &&
                (val_str[0] == 'P' || val_str[0] == 'p')) {
                priv_prefix = true;
                ++val_str;
            }
            unsigned long v = 0UL;
            if (!parseUnsignedValue(val_str, &v)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", command.command);
                return;
            }
            if (stringEqualsIgnoreCase(command.command, "DMR_ID") && v <= 16777215UL) cfg.dmr_id = static_cast<uint32_t>(v);
            else if (stringEqualsIgnoreCase(command.command, "DMR_ESSID") && v <= 99UL) cfg.essid = static_cast<uint8_t>(v);
            else if (stringEqualsIgnoreCase(command.command, "DMR_TG") && v >= 1UL && v <= 16777215UL) {
                cfg.tg_id = static_cast<uint32_t>(v);
                cfg.private_call = priv_prefix;
            }
            else if (stringEqualsIgnoreCase(command.command, "DMR_SLOT") && (v == 1UL || v == 2UL)) cfg.slot = static_cast<uint8_t>(v);
            else if (stringEqualsIgnoreCase(command.command, "DMR_CC") && v >= 1UL && v <= 15UL) cfg.color_code = static_cast<uint8_t>(v);
            else {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", command.command);
                return;
            }
            (void)DMR_SetConfig(&cfg, true);
        }
        char out_val[24];
        if (stringEqualsIgnoreCase(command.command, "DMR_ID")) snprintf(out_val, sizeof(out_val), "%lu", static_cast<unsigned long>(cfg.dmr_id));
        else if (stringEqualsIgnoreCase(command.command, "DMR_ESSID")) snprintf(out_val, sizeof(out_val), "%u", static_cast<unsigned>(cfg.essid));
        else if (stringEqualsIgnoreCase(command.command, "DMR_TG")) snprintf(out_val, sizeof(out_val), "%s%lu", cfg.private_call ? "P" : "", static_cast<unsigned long>(cfg.tg_id));
        else if (stringEqualsIgnoreCase(command.command, "DMR_SLOT")) snprintf(out_val, sizeof(out_val), "%u", static_cast<unsigned>(cfg.slot));
        else snprintf(out_val, sizeof(out_val), "%u", static_cast<unsigned>(cfg.color_code));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           command.command, out_val);
        return;
    }

    // Physical/user PTT target:
    //   AT+PTT_MODE=NRL     -> existing NRL uplink behavior
    //   AT+PTT_MODE=ESPNOW  -> the same PTT/SQL gate broadcasts over ESP-NOW
    //   AT+PTT_MODE=FMO     -> the same PTT/SQL gate transmits to FMO
    //   AT+PTT_MODE=DMR     -> the same PTT/SQL gate transmits to DMR
    if (stringEqualsIgnoreCase(command.command, "PTT_MODE")) {
        if (is_query) {
            const uint8_t mode = ESPNOW_LINK_GetPttMode();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "PTT_MODE", mode == 3u ? "DMR" : mode == 2u ? "FMO" : mode == 1u ? "ESPNOW" : "NRL");
            return;
        }
        uint8_t mode = 0xFFu;
        if (stringEqualsIgnoreCase(command.value, "NRL") ||
            stringEqualsIgnoreCase(command.value, "NET") ||
            stringEqualsIgnoreCase(command.value, "NETWORK")) {
            mode = 0u;
        } else if (stringEqualsIgnoreCase(command.value, "ESPNOW") ||
                   stringEqualsIgnoreCase(command.value, "ESP-NOW")) {
            mode = 1u;
        } else if (stringEqualsIgnoreCase(command.value, "FMO")) {
            mode = 2u;
        } else if (stringEqualsIgnoreCase(command.value, "DMR")) {
            mode = 3u;
        }
        if (mode > 3u) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "PTT_MODE");
            return;
        }
        if (mode == 0u) {
            (void)COMM_MODE_Set(COMM_MODE_NRL, true);
        } else if (mode == 1u && !ESPNOW_LINK_IsEnabled() &&
                   !ESPNOW_LINK_SetEnabled(true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "ESPNOW");
            return;
        } else if (mode == 2u) {
            (void)COMM_MODE_Set(COMM_MODE_FMO, true);
        } else if (mode == 3u) {
            (void)COMM_MODE_Set(COMM_MODE_DMR, true);
        }
        ESPNOW_LINK_SetPttMode(mode);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "PTT_MODE", mode == 3u ? "DMR" : mode == 2u ? "FMO" : mode == 1u ? "ESPNOW" : "NRL");
        return;
    }

    // FMO-V4 STATION server broadcast on APRS-IS: AT+FMO_BCAST=ON|OFF|?
    // (period/country/name/host/... are configured on the /fmo web page).
    if (stringEqualsIgnoreCase(command.command, "FMO_BCAST")) {
        FmoStationBroadcastConfig bcast = {};
        FMO_STATION_BCAST_GetConfig(&bcast);
        if (is_query) {
            FmoStationBroadcastStatus bstat = {};
            FMO_STATION_BCAST_GetStatus(&bstat);
            uint32_t auto_online = 0u, auto_peak = 0u;
            FMO_STATION_BCAST_GetAutoCounts(&auto_online, &auto_peak);
            char status[192];
            snprintf(status, sizeof(status),
                     "%s,MODE=%uMIN,SSID=%u,TX=%lu,LAST=%lu,GATED=%u,U=%lu/%lu,AUTO=%lu/%lu",
                     bcast.enabled ? "ON" : "OFF",
                     bcast.mode == FMO_STATION_BCAST_MODE_5MIN ? 5u :
                     bcast.mode == FMO_STATION_BCAST_MODE_10MIN ? 10u :
                     bcast.mode == FMO_STATION_BCAST_MODE_60MIN ? 60u : 0u,
                     static_cast<unsigned>(bcast.ssid),
                     static_cast<unsigned long>(bstat.tx_count),
                     static_cast<unsigned long>(bstat.last_sent_epoch),
                     bstat.gated ? 1u : 0u,
                     static_cast<unsigned long>(FMO_STATION_CORE_EffectiveCount(bcast.online, auto_online)),
                     static_cast<unsigned long>(FMO_STATION_CORE_EffectiveCount(bcast.peak, auto_peak)),
                     static_cast<unsigned long>(auto_online),
                     static_cast<unsigned long>(auto_peak));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCAST", status);
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "ON")) {
            bcast.enabled = true;
            if (!FMO_STATION_BCAST_SetConfig(&bcast, true)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", FMO_STATION_BCAST_GatesOk() ? "FMO_BCAST_CFG" : "FMO_BCAST_GATES");
                return;
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCAST", "ON");
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "OFF")) {
            bcast.enabled = false;
            if (!FMO_STATION_BCAST_SetConfig(&bcast, true)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", "FMO_BCAST");
                return;
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCAST", "OFF");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "ERR", "FMO_BCAST");
        return;
    }

    // FMO-V4 BEACON personal beacon: AT+FMO_BCN=ON|OFF|?
    // (freq/rig/ant/aprs_msg/notice/qso_msg are configured on the /fmo web page).
    if (stringEqualsIgnoreCase(command.command, "FMO_BCN")) {
        FmoBeaconConfig bcn = {};
        FMO_BEACON_GetConfig(&bcn);
        if (is_query) {
            FmoBeaconStatus bstat = {};
            FMO_BEACON_GetStatus(&bstat);
            char status[160];
            snprintf(status, sizeof(status),
                     "%s,SSID=%u,FREQ=%lu.%04lu,TX=%lu,LAST=%lu,GATED=%u",
                     bcn.enabled ? "ON" : "OFF",
                     static_cast<unsigned>(bcn.ssid),
                     static_cast<unsigned long>(bcn.freq_x10000 / 10000u),
                     static_cast<unsigned long>(bcn.freq_x10000 % 10000u),
                     static_cast<unsigned long>(bstat.tx_count),
                     static_cast<unsigned long>(bstat.last_sent_epoch),
                     bstat.gated ? 1u : 0u);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCN", status);
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "ON")) {
            bcn.enabled = true;
            if (!FMO_BEACON_SetConfig(&bcn, true)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", "FMO_BCN_CFG");
                return;
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCN", "ON");
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "OFF")) {
            bcn.enabled = false;
            if (!FMO_BEACON_SetConfig(&bcn, true)) {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                                   "ERR", "FMO_BCN");
                return;
            }
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_BCN", "OFF");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "ERR", "FMO_BCN");
        return;
    }

    // FMO QSO 呼叫信令（APRS APFMO0 消息）：
    //   AT+FMO_CALL=<呼号>[,<uid>]  发起呼叫（uid 可省，QTHANS 自动学习）
    //   AT+FMO_CALL=?               状态（阶段/对方/详情）
    //   AT+FMO_ANSWER=ON|OFF        接听 / 拒绝当前来电
    //   AT+FMO_CANCEL               取消出站呼叫 / 结束已建立的 QSO
    if (stringEqualsIgnoreCase(command.command, "FMO_CALL")) {
        if (is_query) {
            FmoQsoSnapshot qso = {};
            FMO_QSO_GetSnapshot(&qso);
            char status[208];
            snprintf(status, sizeof(status), "%s,PEER=%s,UID=%lu,%s,%s",
                     qso.phase_name, qso.peer,
                     static_cast<unsigned long>(qso.peer_uid),
                     qso.outgoing ? "OUT" : "IN", qso.detail);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_CALL", status);
            return;
        }
        char peer[24];
        snprintf(peer, sizeof(peer), "%.*s", static_cast<int>(sizeof(peer) - 1u), command.value);
        char *comma = strchr(peer, ',');
        uint32_t uid = 0u;
        if (comma != nullptr) {
            *comma = '\0';
            uid = static_cast<uint32_t>(strtoul(comma + 1, nullptr, 10));
        }
        char err[128];
        if (!FMO_QSO_StartCall(peer, uid, err, sizeof(err))) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "FMO_CALL");
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "FMO_CALL_ERR", err);
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "FMO_CALL", "CALLING");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "FMO_ANSWER")) {
        bool accept = false;
        if (stringEqualsIgnoreCase(command.value, "ON")) {
            accept = true;
        } else if (!stringEqualsIgnoreCase(command.value, "OFF")) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "FMO_ANSWER");
            return;
        }
        if (!FMO_QSO_Answer(accept)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "FMO_ANSWER");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "FMO_ANSWER", accept ? "ACCEPT" : "REJECT");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "FMO_CANCEL")) {
        FMO_QSO_Cancel();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "FMO_CANCEL", "OK");
        return;
    }

    // Nanny beacon: AT+BEACON=/sdcard/beacon/id.wav,30 (path, minutes),
    // AT+BEACON=OFF, AT+BEACON=?.
    if (stringEqualsIgnoreCase(command.command, "BEACON")) {
        char path[128];
        uint32_t interval = 0;
        if (is_query) {
            if (NANNY_GetBeacon(path, sizeof(path), &interval)) {
                char status[160];
                snprintf(status, sizeof(status), "%s,%lu", path, static_cast<unsigned long>(interval));
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "BEACON", status);
            } else {
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "BEACON", "OFF");
            }
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "OFF")) {
            NANNY_DisableBeacon();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "BEACON", "OFF");
            return;
        }
        char parse[160];
        snprintf(parse, sizeof(parse), "%.*s",
                 static_cast<int>(sizeof(parse) - 1u), command.value);
        char *comma = strrchr(parse, ',');
        unsigned long minutes = 0;
        if (comma == nullptr) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BEACON");
            return;
        }
        *comma++ = '\0';
        if (!parseUnsignedValue(comma, &minutes) ||
            !NANNY_SetBeacon(parse, static_cast<uint32_t>(minutes))) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "BEACON");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "BEACON", command.value);
        return;
    }

    // Music playback target (nanny 三档切换): AT+TARGET=LOCAL|NET|BOTH.
    // LOCAL = speaker only; NET = stream to the NRL server (8k G.711, mic
    // muted while streaming); BOTH = fan-out to both. Applies to the next
    // track started.
    if (stringEqualsIgnoreCase(command.command, "TARGET")) {
        static const char *kTargetNames[] = {"LOCAL", "NET", "BOTH"};
        if (is_query) {
            const int t = MUSIC_GetTarget();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TARGET",
                               (t >= 0 && t <= 2) ? kTargetNames[t] : "?");
            return;
        }
        int target = -1;
        if (stringEqualsIgnoreCase(command.value, "LOCAL")) {
            target = MUSIC_TARGET_LOCAL;
        } else if (stringEqualsIgnoreCase(command.value, "NET")) {
            target = MUSIC_TARGET_NET;
        } else if (stringEqualsIgnoreCase(command.value, "BOTH")) {
            target = MUSIC_TARGET_BOTH;
        }
        if (target < 0) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "TARGET");
            return;
        }
        MUSIC_SetTarget(target);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TARGET",
                           kTargetNames[target]);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "NEXT") ||
        stringEqualsIgnoreCase(command.command, "PREV")) {
        const bool ok = stringEqualsIgnoreCase(command.command, "NEXT") ? PLAYLIST_Next() : PLAYLIST_Prev();
        if (!ok) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "PLAYLIST_EMPTY");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "PLAY", MUSIC_CurrentPath());
        return;
    }

    // CJK font engine on the S31 LCD: AT+FONT=BMP (built-in bitmap subset)
    // or AT+FONT=FT (FreeType vector from /sdcard/fonts/cjk.ttf).
    if (stringEqualsIgnoreCase(command.command, "FONT")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "FONT",
                               (Display_GetCjkFontEngine() == DISPLAY_CJK_FONT_FREETYPE) ? "FT" : "BMP");
            return;
        }
        int engine = -1;
        if (stringEqualsIgnoreCase(command.value, "BMP")) {
            engine = DISPLAY_CJK_FONT_BITMAP;
        } else if (stringEqualsIgnoreCase(command.value, "FT")) {
            engine = DISPLAY_CJK_FONT_FREETYPE;
        }
        if (engine < 0 || !Display_SetCjkFontEngine(engine)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "FONT");
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "FONT",
                           (engine == DISPLAY_CJK_FONT_FREETYPE) ? "FT" : "BMP");
        return;
    }

    // SMB network share for music playback (S31):
    //   AT+SMB=server/share[,user[,password]]   configure + mount
    //   AT+SMB=OFF                              unmount + clear config
    //   AT+SMB=?                                status
    if (stringEqualsIgnoreCase(command.command, "SMB")) {
        char status[128];
        if (is_query) {
            STORAGE_SmbDescribe(status, sizeof(status));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SMB", status);
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "OFF")) {
            STORAGE_SmbClear();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SMB", "OFF");
            return;
        }
        char parse[192];
        snprintf(parse, sizeof(parse), "%.*s",
                 static_cast<int>(sizeof(parse) - 1u), command.value);
        char *user = strchr(parse, ',');
        char *pass = nullptr;
        if (user != nullptr) {
            *user++ = '\0';
            pass = strchr(user, ',');
            if (pass != nullptr) {
                *pass++ = '\0';
            }
        }
        char *share = strchr(parse, '/');
        if (share != nullptr) {
            *share++ = '\0';
        }
        if (share == nullptr || !STORAGE_SmbConfigure(parse, share, user, pass)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "SMB");
            return;
        }
        STORAGE_SmbDescribe(status, sizeof(status));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "SMB", status);
        return;
    }

    // Memory bandwidth microbenchmark: AT+MEMBENCH=1. Times memset/memcpy on
    // PSRAM and internal RAM so render-throughput problems can be split into
    // "PSRAM path is slow" vs "the drawing code is slow".
    if (stringEqualsIgnoreCase(command.command, "MEMBENCH")) {
        if (source != NRL_AT_SOURCE_SERIAL) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "MEMBENCH");
            return;
        }
        constexpr size_t kBench = 256 * 1024;
        uint8_t *ps = static_cast<uint8_t *>(heap_caps_malloc(kBench, MALLOC_CAP_SPIRAM));
        uint8_t *in = static_cast<uint8_t *>(heap_caps_malloc(32 * 1024, MALLOC_CAP_INTERNAL));
        char line[64];
        if (ps != nullptr) {
            int64_t t0 = esp_timer_get_time();
            for (int i = 0; i < 4; ++i) {
                memset(ps, i, kBench);
            }
            int64_t us = esp_timer_get_time() - t0;
            snprintf(line, sizeof(line), "psram memset %lld MB/s",
                     us > 0 ? static_cast<long long>(4LL * kBench * 1000000LL / us / 1048576LL) : 0LL);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", line);

            t0 = esp_timer_get_time();
            for (int i = 0; i < 4; ++i) {
                memcpy(ps, ps + kBench / 2, kBench / 2);
            }
            us = esp_timer_get_time() - t0;
            snprintf(line, sizeof(line), "psram memcpy %lld MB/s",
                     us > 0 ? static_cast<long long>(4LL * (kBench / 2) * 1000000LL / us / 1048576LL) : 0LL);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", line);
            heap_caps_free(ps);
        }
        if (in != nullptr) {
            const int64_t t0 = esp_timer_get_time();
            for (int i = 0; i < 32; ++i) {
                memset(in, i, 32 * 1024);
            }
            const int64_t us = esp_timer_get_time() - t0;
            snprintf(line, sizeof(line), "iram memset %lld MB/s",
                     us > 0 ? static_cast<long long>(32LL * 32768LL * 1000000LL / us / 1048576LL) : 0LL);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", line);
            heap_caps_free(in);
        }
        const long fb_mbps = Display_FramebufferBenchMBps();
        snprintf(line, sizeof(line), "framebuffer memset %ld MB/s", fb_mbps);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", line);
        // Flash-through-cache read: what CJK glyph lookups actually pay during
        // rendering. 256 KB sequential mmap read defeats the cache, so this
        // times the cache-miss fill path, which the RAM benches above never see.
        uint8_t *dst = static_cast<uint8_t *>(heap_caps_malloc(kBench, MALLOC_CAP_SPIRAM));
        const esp_partition_t *app_part = esp_partition_find_first(
            ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
        if (dst != nullptr && app_part != nullptr) {
            const void *mapped = nullptr;
            esp_partition_mmap_handle_t map_handle = 0;
            if (esp_partition_mmap(app_part, 0, kBench, ESP_PARTITION_MMAP_DATA,
                                   &mapped, &map_handle) == ESP_OK) {
                const int64_t t0 = esp_timer_get_time();
                for (int i = 0; i < 4; ++i) {
                    memcpy(dst, mapped, kBench);
                }
                const int64_t us = esp_timer_get_time() - t0;
                esp_partition_munmap(map_handle);
                snprintf(line, sizeof(line), "flash read %lld MB/s",
                         us > 0 ? static_cast<long long>(4LL * kBench * 1000000LL / us / 1048576LL) : 0LL);
                appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "MEM", line);
            }
        }
        if (dst != nullptr) {
            heap_caps_free(dst);
        }
        return;
    }

    // On-demand breakdown of the work executed by nrl_main_loop. Profiling is
    // normally off, so its timestamp calls cannot affect regular CPU usage.
    // Start it, wait several seconds, then query the averages and maxima:
    //   AT+LOOP=1
    //   AT+LOOP=?
    //   AT+LOOP=0
    if (stringEqualsIgnoreCase(command.command, "LOOP")) {
        if (!is_query) {
            bool enabled = false;
            if (!parseBoolValue(command.value, &enabled)) {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", "LOOP");
                return;
            }
            MAIN_LOOP_PROFILE_SetEnabled(enabled);
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "LOOP", enabled ? "STARTED" : "STOPPED");
            return;
        }

        static constexpr const char *kStageNames[MAIN_LOOP_STAGE_COUNT] = {
            "status", "wifi_portal", "ble", "bt", "serial", "display",
        };
        MainLoopProfileSnapshot snapshot{};
        MAIN_LOOP_PROFILE_Get(&snapshot);
        char line[80];
        snprintf(line, sizeof(line), "%s loops=%lu",
                 snapshot.enabled ? "RUNNING" : "STOPPED",
                 static_cast<unsigned long>(snapshot.loops));
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "LOOP", line);
        for (size_t i = 0; i < MAIN_LOOP_STAGE_COUNT; ++i) {
            const uint64_t average_us = snapshot.loops != 0u
                ? snapshot.total_us[i] / snapshot.loops : 0u;
            snprintf(line, sizeof(line), "%-11s avg=%llu us max=%lu us",
                     kStageNames[i], static_cast<unsigned long long>(average_us),
                     static_cast<unsigned long>(snapshot.max_us[i]));
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "LOOP", line);
        }
        return;
    }

    // Per-task CPU usage, top consumers first. The first request reports the
    // cumulative average since boot; later requests report the interval since
    // the previous request. This is intentionally non-blocking: TOP is handled
    // by nrl_main_loop, so sleeping here would hide that task's own CPU usage.
    if (stringEqualsIgnoreCase(command.command, "TOP")) {
#if defined(CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS) && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
        SemaphoreHandle_t top_mtx = ensureTopMutex();
        if (top_mtx != nullptr && xSemaphoreTake(top_mtx, pdMS_TO_TICKS(200)) != pdTRUE) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "TOP");
            return;
        }
        constexpr UBaseType_t kMaxTasks = 40;
        struct Row {
            const TaskStatus_t *task;
            uint32_t delta;
        };
        // Keep snapshots and sort rows out of the 6 KB nrl_main_loop stack.
        NRL_PSRAM_BSS static TaskStatus_t s_previous[kMaxTasks];
        NRL_PSRAM_BSS static TaskStatus_t s_current[kMaxTasks];
        NRL_PSRAM_BSS static Row s_rows[kMaxTasks];
        static UBaseType_t s_previous_n = 0u;
        static uint32_t s_previous_us = 0u;
        const uint32_t now_us = static_cast<uint32_t>(esp_timer_get_time());
        const UBaseType_t current_n = uxTaskGetSystemState(s_current, kMaxTasks, nullptr);
        const uint32_t window_us = s_previous_us == 0u ? now_us : now_us - s_previous_us;

        UBaseType_t rows_n = 0;
        for (UBaseType_t i = 0; i < current_n; ++i) {
            uint32_t before = 0;
            bool found = s_previous_n == 0u;
            for (UBaseType_t j = 0; j < s_previous_n; ++j) {
                // Heap reuse can give a newly-created task the same TCB
                // address as a deleted task. Match FreeRTOS' unique task
                // number as well as the handle, otherwise the subtraction
                // underflows and TOP reports impossible values (e.g. 3777%).
                if (s_previous[j].xHandle == s_current[i].xHandle &&
                    s_previous[j].xTaskNumber == s_current[i].xTaskNumber) {
                    before = s_previous[j].ulRunTimeCounter;
                    found = true;
                    break;
                }
            }
            // A task created after the previous sample has no valid interval
            // baseline; start reporting it on the next request.
            s_rows[rows_n].task = &s_current[i];
            uint32_t delta = found ? s_current[i].ulRunTimeCounter - before : 0u;
            // A single task cannot consume more than one core over the sample
            // window. This also contains any counter/identity anomaly without
            // hiding legitimate aggregate dual-core load in the other rows.
            if (delta > window_us) delta = window_us;
            s_rows[rows_n].delta = delta;
            ++rows_n;
        }
        for (UBaseType_t i = 1; i < rows_n; ++i) { // insertion sort, desc
            const Row key = s_rows[i];
            UBaseType_t j = i;
            while (j > 0 && s_rows[j - 1].delta < key.delta) {
                s_rows[j] = s_rows[j - 1];
                --j;
            }
            s_rows[j] = key;
        }
        const UBaseType_t show = (rows_n < 12u) ? rows_n : 12u;
        for (UBaseType_t i = 0; i < show; ++i) {
            // Percent of ONE core over the window, one decimal.
            const unsigned pct10 = (window_us != 0u)
                ? static_cast<unsigned>(static_cast<uint64_t>(s_rows[i].delta) * 1000u / window_us)
                : 0u;
            char core_ch = '*';
#if defined(CONFIG_FREERTOS_VTASKLIST_INCLUDE_COREID) && CONFIG_FREERTOS_VTASKLIST_INCLUDE_COREID
            if (s_rows[i].task->xCoreID == 0) core_ch = '0';
            else if (s_rows[i].task->xCoreID == 1) core_ch = '1';
#endif
            char line[64];
            snprintf(line, sizeof(line), "%-16s c%c %u.%u%%",
                     s_rows[i].task->pcTaskName, core_ch, pct10 / 10u, pct10 % 10u);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TOP", line);
        }
        memcpy(s_previous, s_current, current_n * sizeof(s_current[0]));
        s_previous_n = current_n;
        s_previous_us = now_us;
        if (top_mtx != nullptr) xSemaphoreGive(top_mtx);
        return;
#else
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "TOP");
        return;
#endif
    }

    if (stringEqualsIgnoreCase(command.command, "PLAYLIST")) {
        if (is_query) {
            char count_line[16];
            snprintf(count_line, sizeof(count_line), "%u", static_cast<unsigned>(PLAYLIST_Count()));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TRACKS", count_line);
            return;
        }
        const size_t found = PLAYLIST_Scan();
        char count_line[16];
        snprintf(count_line, sizeof(count_line), "%u", static_cast<unsigned>(found));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "TRACKS", count_line);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "HP_DRIVE")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "HP_DRIVE", config->hp_drive_enabled ? "ON" : "OFF");
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "HP_DRIVE");
            return;
        }
        if (!EXTERNAL_RADIO_SetHpDriveEnabled(enabled, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "HP_DRIVE");
            return;
        }
        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "HP_DRIVE", updated->hp_drive_enabled ? "ON" : "OFF");
        return;
    }

#if defined(NRL_ENABLE_AEC) && NRL_ENABLE_AEC
    if (stringEqualsIgnoreCase(command.command, "AEC")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AEC", config->aec_enabled ? "ON" : "OFF");
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "AEC");
            return;
        }
        if (!EXTERNAL_RADIO_SetAecEnabled(enabled, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "AEC");
            return;
        }
        // AEC is brought up by the ES8311 driver at boot; the new value takes
        // effect after a restart.
        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "AEC", updated->aec_enabled ? "ON" : "OFF");
        return;
    }
#endif

    if (stringEqualsIgnoreCase(command.command, "UART0")) {
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           is_query ? "UART0" : "ERR",
                           is_query ? "RESERVED(LOG/AT)" : "UART0_RESERVED");
        return;
    }

    // Speaker policy when several network voice streams (NRL/FMO/ESP-NOW/AI)
    // are live at once: OFF = arbitration (priority ESPNOW>AI>NRL>FMO, 300 ms
    // tail holdoff), ON = sample-sum mix. Default OFF.
    if (stringEqualsIgnoreCase(command.command, "VOICEMIX")) {
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "VOICEMIX", config->voice_mix_enabled ? "ON" : "OFF");
            return;
        }
        bool enabled = false;
        if (!parseBoolValue(command.value, &enabled) ||
            !EXTERNAL_RADIO_SetVoiceMixEnabled(enabled, true)) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "VOICEMIX");
            return;
        }
        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "VOICEMIX", updated->voice_mix_enabled ? "ON" : "OFF");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "UART1_ENABLE") ||
        stringEqualsIgnoreCase(command.command, "UART2_ENABLE")) {
        const bool uart1 = stringEqualsIgnoreCase(command.command, "UART1_ENABLE");
        const char *reply_key = uart1 ? "UART1_ENABLE" : "UART2_ENABLE";
        SerialPortConfig old_config{};
        SERIAL_PORT_CONFIG_Get(&old_config);
        if (is_query) {
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               reply_key,
                               (uart1 ? old_config.uart1_enabled : old_config.uart2_enabled)
                                   ? "ON" : "OFF");
            return;
        }
        bool enabled = false;
        SerialPortConfig updated = old_config;
        bool ok = parseBoolValue(command.value, &enabled);
        if (ok) {
            if (uart1) updated.uart1_enabled = enabled;
            else updated.uart2_enabled = enabled;
        }
        ok = ok && SERIAL_PORT_CONFIG_Set(&updated, true) &&
             SERIAL_PORT_CONFIG_ReloadDrivers();
        if (!ok) {
            (void)SERIAL_PORT_CONFIG_Set(&old_config, true);
            (void)SERIAL_PORT_CONFIG_ReloadDrivers();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", reply_key);
            return;
        }
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           reply_key, enabled ? "ON" : "OFF");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "UART1_IO") ||
        stringEqualsIgnoreCase(command.command, "UART2_IO")) {
        const bool uart1 = stringEqualsIgnoreCase(command.command, "UART1_IO");
        SerialPortConfig old_config{};
        SERIAL_PORT_CONFIG_Get(&old_config);
        if (is_query) {
            char text[24];
            snprintf(text, sizeof(text), "%d,%d",
                     uart1 ? old_config.uart1_rx_pin : old_config.uart2_rx_pin,
                     uart1 ? old_config.uart1_tx_pin : old_config.uart2_tx_pin);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               uart1 ? "UART1_IO" : "UART2_IO", text);
            return;
        }
        int rx = -1, tx = -1;
        SerialPortConfig updated = old_config;
        bool ok = parseIoConfigValue(command.value, &rx, &tx);
        if (ok && uart1) {
            updated.uart1_rx_pin = rx;
            updated.uart1_tx_pin = tx;
        } else if (ok) {
            updated.uart2_rx_pin = rx;
            updated.uart2_tx_pin = tx;
        }
        ok = ok && SERIAL_PORT_CONFIG_Set(&updated, true) &&
             SERIAL_PORT_CONFIG_ReloadDrivers();
        if (!ok) {
            (void)SERIAL_PORT_CONFIG_Set(&old_config, true);
            (void)SERIAL_PORT_CONFIG_ReloadDrivers();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", uart1 ? "UART1_IO" : "UART2_IO");
            return;
        }
        char text[24];
        snprintf(text, sizeof(text), "%d,%d", rx, tx);
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           uart1 ? "UART1_IO" : "UART2_IO", text);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "UART2")) {
        SerialPortConfig old_config{};
        SERIAL_PORT_CONFIG_Get(&old_config);
        char uart_config[32];
        if (is_query) {
            snprintf(uart_config, sizeof(uart_config), "%lu,%u,%c,%u",
                     static_cast<unsigned long>(old_config.uart2_baud),
                     static_cast<unsigned>(old_config.uart2_data_bits),
                     old_config.uart2_parity,
                     static_cast<unsigned>(old_config.uart2_stop_bits));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "UART2", uart_config);
            return;
        }
        SerialPortConfig updated = old_config;
        bool ok = parseSciConfigValue(command.value, &updated.uart2_baud,
                                      &updated.uart2_data_bits, &updated.uart2_parity,
                                      &updated.uart2_stop_bits) &&
                  SERIAL_PORT_CONFIG_Set(&updated, true) &&
                  SERIAL_PORT_CONFIG_ReloadDrivers();
        if (!ok) {
            (void)SERIAL_PORT_CONFIG_Set(&old_config, true);
            (void)SERIAL_PORT_CONFIG_ReloadDrivers();
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                               "ERR", "UART2");
            return;
        }
        snprintf(uart_config, sizeof(uart_config), "%lu,%u,%c,%u",
                 static_cast<unsigned long>(updated.uart2_baud),
                 static_cast<unsigned>(updated.uart2_data_bits), updated.uart2_parity,
                 static_cast<unsigned>(updated.uart2_stop_bits));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size,
                           "UART2", uart_config);
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "SCI") ||
        stringEqualsIgnoreCase(command.command, "UART1")) {
        const bool sci_alias = stringEqualsIgnoreCase(command.command, "SCI");
        const char *reply_key = sci_alias ? "SCI" : "UART1";
        char sci_config[32];
        if (is_query) {
            formatSciConfig(config->sci, sci_config, sizeof(sci_config));
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, reply_key, sci_config);
            return;
        }

        const SciSerialConfig old_sci = config->sci;
        uint32_t baud = 0u;
        uint8_t data_bits = 0u;
        char parity = '\0';
        uint8_t stop_bits = 0u;
        if (!parseSciConfigValue(command.value, &baud, &data_bits, &parity, &stop_bits) ||
            !EXTERNAL_RADIO_SetSciConfig(baud, data_bits, parity, stop_bits, true) ||
            !SCI_SERIAL_ApplyConfig(baud, data_bits, parity, stop_bits)) {
            (void)EXTERNAL_RADIO_SetSciConfig(old_sci.baud, old_sci.data_bits,
                                              old_sci.parity, old_sci.stop_bits, true);
            (void)SCI_SERIAL_ApplyConfig(old_sci.baud, old_sci.data_bits,
                                         old_sci.parity, old_sci.stop_bits);
            appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", reply_key);
            return;
        }

        const ExternalRadioConfig *updated = EXTERNAL_RADIO_GetConfig();
        formatSciConfig(updated->sci, sci_config, sizeof(sci_config));
        appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, reply_key, sci_config);
        return;
    }

    // SSTV picture transmission:
    //   AT+SSTV=ROBOT36,<path>   start a Robot 36 frame (320x240, ~37 s)
    //   AT+SSTV=MARTIN1,<path>   start a Martin M1 frame (320x256, ~115 s)
    //   AT+SSTV=PD120,<path>     start a PD120 frame (640x496, ~127 s)
    //   AT+SSTV?                 state / mode / progress
    //   AT+SSTV=STOP             abort the running frame
    //   AT+SSTV=RX,MIC|NRL       start receiving from the mic tap / NRL downlink
    //   AT+SSTV=RX,OFF           stop receiving
    if (stringEqualsIgnoreCase(command.command, "SSTV")) {
        if (is_query) {
            SstvSnapshot snap{};
            SSTV_SERVICE_GetSnapshot(&snap);
            const char *state = "IDLE";
            if (snap.state == SSTV_STATE_PREPARING) state = "PREPARING";
            else if (snap.state == SSTV_STATE_SENDING) state = "SENDING";
            else if (snap.state == SSTV_STATE_DONE) state = "DONE";
            else if (snap.state == SSTV_STATE_ERROR) state = "ERROR";
            char status[192];
            snprintf(status, sizeof(status), "%s,MODE=%s,PROGRESS=%u%%,PATH=%s,ERR=%s",
                     state, snap.mode == SSTV_MODE_ROBOT36 ? "ROBOT36" :
                             snap.mode == SSTV_MODE_MARTIN_M1 ? "MARTIN1" : "PD120",
                     static_cast<unsigned>(snap.progress_percent), snap.path, snap.error);
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "SSTV", status);
            const char *rx_state = "OFF";
            if (snap.rx_active) {
                rx_state = snap.rx_state == SSTV_RX_VIS ? "VIS" :
                           snap.rx_state == SSTV_RX_LINES ? "RECEIVING" :
                           snap.rx_state == SSTV_RX_DONE ? "DONE" : "LISTENING";
            }
            char rx_status[96];
            snprintf(rx_status, sizeof(rx_status), "%s,SRC=%s,MODE=%s,LINES=%u/%u,Q=%u",
                     rx_state, snap.rx_source == SSTV_SOURCE_MIC ? "MIC" : "NRL",
                     snap.rx_mode == SSTV_MODE_ROBOT36 ? "ROBOT36" : "MARTIN1",
                     static_cast<unsigned>(snap.rx_lines),
                     static_cast<unsigned>(snap.rx_lines_total),
                     static_cast<unsigned>(snap.rx_quality));
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "SSTV_RX", rx_status);
            return;
        }
        if (strncasecmp(command.value, "RX,", 3u) == 0) {
            const char *arg = command.value + 3u;
            if (stringEqualsIgnoreCase(arg, "OFF")) {
                const bool was = SSTV_SERVICE_StopRx();
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "SSTV_RX", was ? "OFF" : "IDLE");
                return;
            }
            SstvRxSource source = SSTV_SOURCE_MIC;
            if (stringEqualsIgnoreCase(arg, "MIC")) {
                source = SSTV_SOURCE_MIC;
            } else if (stringEqualsIgnoreCase(arg, "NRL")) {
                source = SSTV_SOURCE_NRL;
            } else {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", "SSTV_RX");
                return;
            }
            const bool ok = SSTV_SERVICE_StartRx(source);
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "SSTV_RX",
                               ok ? (source == SSTV_SOURCE_MIC ? "MIC" : "NRL") : "BUSY");
            return;
        }
        if (stringEqualsIgnoreCase(command.value, "STOP")) {
            const bool stopped = SSTV_SERVICE_Stop();
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "SSTV", stopped ? "STOPPED" : "IDLE");
            return;
        }
        const char *comma = strchr(command.value, ',');
        if (comma == nullptr || comma == command.value || comma[1] == '\0') {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "SSTV");
            return;
        }
        SSTV_Mode mode = SSTV_MODE_ROBOT36;
        const size_t mode_len = static_cast<size_t>(comma - command.value);
        if (mode_len == 7u && strncasecmp(command.value, "ROBOT36", 7u) == 0) {
            mode = SSTV_MODE_ROBOT36;
        } else if ((mode_len == 7u && strncasecmp(command.value, "MARTIN1", 7u) == 0) ||
                   (mode_len == 9u && strncasecmp(command.value, "MARTIN_M1", 9u) == 0)) {
            mode = SSTV_MODE_MARTIN_M1;
        } else if (mode_len == 5u && strncasecmp(command.value, "PD120", 5u) == 0) {
            mode = SSTV_MODE_PD120;
        } else {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "SSTV_MODE");
            return;
        }
        const bool started = SSTV_SERVICE_SendJpeg(comma + 1, mode);
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "SSTV", started ? "STARTED" : "BUSY");
        return;
    }

#if NRL_BOARD == NRL_BOARD_BH4TDV_RF
    // Bare SR-110U module commands (AT+DMO...) forward straight to the module
    // and echo its reply, so format/band questions can be settled from the
    // console (serial and NRL remote alike) without a USB-serial tool.
    if (strncasecmp(command.command, "DMO", 3u) == 0) {
        char wire[320] = {};
        snprintf(wire, sizeof(wire), "AT+%s%s%s", command.command,
                 command.value[0] != 0 ? "=" : "", command.value);
        char response[96] = {};
        if (!SR110U_Command(wire, response, sizeof(response), 800u)) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", command.command);
            return;
        }
        char *end = response + strlen(response);
        while (end > response && (end[-1] == 13 || end[-1] == 10)) *--end = 0;
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, command.command, response);
        return;
    }
#endif

    if (stringEqualsIgnoreCase(command.command, "4G")) {
        if (!CELLULAR_4G_IsSupported()) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "4G", "UNSUPPORTED");
            return;
        }
        if (!is_query && stringEqualsIgnoreCase(command.value, "RECONNECT")) {
            CELLULAR_4G_Reconnect();
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "4G", "RECONNECTING");
            return;
        }
        Cellular4gConfig c4cfg = {};
        Cellular4gStatus c4st = {};
        CELLULAR_4G_GetConfig(&c4cfg);
        CELLULAR_4G_GetStatus(&c4st);
        char c4_ip[16] = "0.0.0.0";
        if (c4st.ip_addr != 0u) {
            ipText(c4st.ip_addr, c4_ip, sizeof(c4_ip));
        }
        char line[256] = {};
        snprintf(line, sizeof(line), "STATE=%.23s IP=%s CSQ=%d RSSI=%d OP=%.31s EN=%u PREF_WIFI=%u KEEP_AP=%u APN=%.63s",
                 c4st.state[0] ? c4st.state : "--",
                 c4_ip,
                 static_cast<int>(c4st.csq),
                 static_cast<int>(c4st.rssi_dbm),
                 c4st.operator_name[0] ? c4st.operator_name : "--",
                 c4cfg.enabled ? 1u : 0u,
                 c4cfg.prefer_wifi ? 1u : 0u,
                 c4cfg.keep_ap_on_4g ? 1u : 0u,
                 c4cfg.apn[0] ? c4cfg.apn : "AUTO");
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "4G", line);
        if (c4st.model[0] != '\0' || c4st.imei[0] != '\0' || c4st.iccid[0] != '\0') {
            snprintf(line, sizeof(line), "MODEL=%s IMEI=%s ICCID=%s RECONN=%lu",
                     c4st.model[0] ? c4st.model : "--",
                     c4st.imei[0] ? c4st.imei : "--",
                     c4st.iccid[0] ? c4st.iccid : "--",
                     static_cast<unsigned long>(c4st.reconnects));
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "4G_INFO", line);
        }
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "4G_EN") ||
        stringEqualsIgnoreCase(command.command, "4G_PREFER_WIFI") ||
        stringEqualsIgnoreCase(command.command, "4G_KEEP_AP")) {
        if (!CELLULAR_4G_IsSupported()) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "UNSUPPORTED");
            return;
        }
        Cellular4gConfig c4cfg = {};
        CELLULAR_4G_GetConfig(&c4cfg);
        if (!is_query) {
            bool flag = false;
            if (!parseBoolValue(command.value, &flag)) {
                appendKeyValueLine(result->payload, sizeof(result->payload),
                                   &result->payload_size, "ERR", command.command);
                return;
            }
            if (stringEqualsIgnoreCase(command.command, "4G_EN")) c4cfg.enabled = flag;
            else if (stringEqualsIgnoreCase(command.command, "4G_PREFER_WIFI")) c4cfg.prefer_wifi = flag;
            else c4cfg.keep_ap_on_4g = flag;
            (void)CELLULAR_4G_SetConfig(&c4cfg, true);
        }
        const bool cur = stringEqualsIgnoreCase(command.command, "4G_EN") ? c4cfg.enabled
                       : stringEqualsIgnoreCase(command.command, "4G_PREFER_WIFI") ? c4cfg.prefer_wifi
                       : c4cfg.keep_ap_on_4g;
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, command.command, cur ? "1" : "0");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "4G_APN")) {
        if (!CELLULAR_4G_IsSupported()) {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "UNSUPPORTED");
            return;
        }
        Cellular4gConfig c4cfg = {};
        CELLULAR_4G_GetConfig(&c4cfg);
        if (!is_query) {
            if (stringEqualsIgnoreCase(command.value, "AUTO") ||
                stringEqualsIgnoreCase(command.value, "CLEAR") ||
                strcmp(command.value, "-") == 0) {
                c4cfg.apn[0] = '\0';
            } else {
                snprintf(c4cfg.apn, sizeof(c4cfg.apn), "%.63s", command.value);
            }
            (void)CELLULAR_4G_SetConfig(&c4cfg, true);
        }
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "4G_APN",
                           c4cfg.apn[0] ? c4cfg.apn : "AUTO");
        return;
    }

    if (stringEqualsIgnoreCase(command.command, "4G_AT")) {
        if (source != NRL_AT_SOURCE_SERIAL ||
            !CELLULAR_4G_IsSupported() || is_query || command.value[0] == '\0') {
            appendKeyValueLine(result->payload, sizeof(result->payload),
                               &result->payload_size, "ERR", "4G_AT");
            return;
        }
        char resp[256] = {};
        const bool ok = CELLULAR_4G_ExecAt(command.value, resp, sizeof(resp), 2500u);
        appendKeyValueLine(result->payload, sizeof(result->payload),
                           &result->payload_size, "4G_AT",
                           resp[0] ? resp : (ok ? "OK" : "ERR"));
        return;
    }

    ESP_LOGI(TAG, "unknown AT command: %s=%s, returning command list",
             command.command,
             command.value);
    if (!appendKeyValueLine(result->payload, sizeof(result->payload), &result->payload_size, "ERR", "UNKNOWN") ||
        !appendSupportedAtList(result->payload, sizeof(result->payload), &result->payload_size)) {
        result->should_reply = false;
    }
}
