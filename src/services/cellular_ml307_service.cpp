#include "cellular_ml307_service.h"

#include "../app/driver/board_pins.h"
#include "../lib/nrl_net_compat.h"
#include "config_notify.h"

#include <string.h>

#if defined(NRL_HAS_ML307_UART_4G) && NRL_HAS_ML307_UART_4G

#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <nvs.h>

#include <atomic>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

namespace {

constexpr const char *TAG = "ML307_4G";
constexpr const char *kNvsNamespace = "cell4g";
constexpr const char *kNvsKey = "cfg";
constexpr uint32_t kCfgMagic = 0x34474331u; // '4GC1'
constexpr uint8_t kCfgVersion = 1u;

constexpr uart_port_t kUartNum = static_cast<uart_port_t>(NRL_ML307_UART_NUM);
constexpr int kDefaultBaud = 115200;
constexpr int kTargetBaud = NRL_ML307_UART_BAUD;
constexpr int kUartRxBufBytes = 8192;
constexpr int kUartTxBufBytes = 2048;

constexpr int kMaxSockets = 6;
constexpr size_t kUdpPktMax = 512u;
constexpr size_t kUdpQueueCap = 8u;
constexpr size_t kTcpBufCap = 2048u;
constexpr size_t kUartLineCap = 2048u;
constexpr size_t kMaxSendChunk = 512u;
constexpr uint32_t kHealthPollMs = 15000u;

struct __attribute__((packed)) Persisted4gConfig {
    uint32_t magic;
    uint8_t version;
    uint8_t enabled;
    uint8_t prefer_wifi;
    uint8_t keep_ap_on_4g;
    char apn[64];
};

struct UdpPkt {
    uint16_t len;
    uint8_t data[kUdpPktMax];
};

struct Ml307Socket {
    bool allocated;
    bool open;
    bool is_tcp;
    bool remote_closed;
    // UDP packet queue (allocated in PSRAM on demand/init)
    UdpPkt *udp_q;
    uint8_t udp_head;
    uint8_t udp_tail;
    uint8_t udp_count;
    // TCP byte ring (allocated in PSRAM on demand/init)
    uint8_t *tcp_buf;
    uint16_t tcp_head;
    uint16_t tcp_tail;
    uint16_t tcp_count;
};

enum class ReqType : uint8_t {
    None = 0,
    Open,
    Send,
    Close,
    RawAt,
};

struct ModemReq {
    ReqType type;
    int sock_id;
    bool is_tcp;
    char host[96];
    uint16_t port;
    uint32_t timeout_ms;
    const uint8_t *tx_data;
    size_t tx_len;
    char raw_cmd[160];
    char raw_resp[512];
    int result;
    bool ok;
};

SemaphoreHandle_t s_lock = nullptr;
StaticSemaphore_t s_lock_buf;

SemaphoreHandle_t s_sock_lock = nullptr;
StaticSemaphore_t s_sock_lock_buf;

SemaphoreHandle_t s_req_lock = nullptr;
StaticSemaphore_t s_req_lock_buf;

SemaphoreHandle_t s_req_done = nullptr;
StaticSemaphore_t s_req_done_buf;

Cellular4gConfig s_cfg = {
    true,  // enabled
    true,  // prefer_wifi
    true,  // keep_ap_on_4g
    "",    // apn (auto)
};

Cellular4gStatus s_status = {};
bool s_cfg_loaded = false;
bool s_initialized = false;
bool s_uart_installed = false;
bool s_pwr_pin_inited = false;
bool s_time_synced_from_lte = false;

TaskHandle_t s_task = nullptr;
Ml307Socket s_sockets[kMaxSockets] = {};
char *s_line_buf = nullptr;
size_t s_line_len = 0u;
char *s_tx_cmd_buf = nullptr; // ~1200 bytes for HEX AT+MIPSEND line

std::atomic<bool> s_online{false};
std::atomic<bool> s_pdp_dropped{false};
std::atomic<bool> s_reconfig_req{false};
std::atomic<bool> s_reconnect_req{false};
std::atomic<bool> s_req_pending{false};

ModemReq s_req = {};

// Async +MIPOPEN completion tracking (updated only by ml307Task URC handler)
bool s_mipopen_done[kMaxSockets] = {};
int s_mipopen_err[kMaxSockets] = {};

inline uint32_t nowMs()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

void *allocPsramOrHeap(const size_t bytes)
{
    void *p = heap_caps_calloc(1u, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == nullptr) {
        p = calloc(1u, bytes);
    }
    return p;
}

void ensureLocks()
{
    if (s_lock == nullptr) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
    if (s_sock_lock == nullptr) {
        s_sock_lock = xSemaphoreCreateMutexStatic(&s_sock_lock_buf);
    }
    if (s_req_lock == nullptr) {
        s_req_lock = xSemaphoreCreateMutexStatic(&s_req_lock_buf);
    }
    if (s_req_done == nullptr) {
        s_req_done = xSemaphoreCreateBinaryStatic(&s_req_done_buf);
    }
}

inline void lockState()
{
    ensureLocks();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

inline void unlockState()
{
    xSemaphoreGive(s_lock);
}

inline void lockSocks()
{
    ensureLocks();
    xSemaphoreTake(s_sock_lock, portMAX_DELAY);
}

inline void unlockSocks()
{
    xSemaphoreGive(s_sock_lock);
}

void sanitizeApn(const char *src, char *dst, const size_t dst_size)
{
    if (dst == nullptr || dst_size == 0u) return;
    dst[0] = '\0';
    if (src == nullptr) return;
    size_t out = 0u;
    for (size_t i = 0u; src[i] != '\0' && out + 1u < dst_size; ++i) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (isalnum(c) || c == '.' || c == '-' || c == '_') {
            dst[out++] = static_cast<char>(c);
        }
    }
    dst[out] = '\0';
}

void loadConfig()
{
    if (s_cfg_loaded) return;
    s_cfg_loaded = true;
    nvs_handle_t nvs = 0;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &nvs) != ESP_OK) {
        return;
    }
    Persisted4gConfig blob = {};
    size_t len = sizeof(blob);
    const esp_err_t err = nvs_get_blob(nvs, kNvsKey, &blob, &len);
    nvs_close(nvs);
    if (err == ESP_OK && len == sizeof(blob) &&
        blob.magic == kCfgMagic && blob.version == kCfgVersion) {
        s_cfg.enabled = blob.enabled != 0u;
        s_cfg.prefer_wifi = blob.prefer_wifi != 0u;
        s_cfg.keep_ap_on_4g = blob.keep_ap_on_4g != 0u;
        blob.apn[sizeof(blob.apn) - 1u] = '\0';
        sanitizeApn(blob.apn, s_cfg.apn, sizeof(s_cfg.apn));
    }
}

bool saveConfigLocked()
{
    Persisted4gConfig blob = {};
    blob.magic = kCfgMagic;
    blob.version = kCfgVersion;
    blob.enabled = s_cfg.enabled ? 1u : 0u;
    blob.prefer_wifi = s_cfg.prefer_wifi ? 1u : 0u;
    blob.keep_ap_on_4g = s_cfg.keep_ap_on_4g ? 1u : 0u;
    snprintf(blob.apn, sizeof(blob.apn), "%s", s_cfg.apn);

    nvs_handle_t nvs = 0;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &nvs) != ESP_OK) {
        return false;
    }
    const esp_err_t set_err = nvs_set_blob(nvs, kNvsKey, &blob, sizeof(blob));
    const esp_err_t commit_err = (set_err == ESP_OK) ? nvs_commit(nvs) : set_err;
    nvs_close(nvs);
    return set_err == ESP_OK && commit_err == ESP_OK;
}

void setStateText(const char *state)
{
    lockState();
    snprintf(s_status.state, sizeof(s_status.state), "%s", state != nullptr ? state : "");
    unlockState();
}

void formatPrintableResp(const char *src, char *dst, const size_t dst_size)
{
    if (dst == nullptr || dst_size == 0u) return;
    dst[0] = '\0';
    if (src == nullptr) return;
    size_t out = 0u;
    for (size_t i = 0u; src[i] != '\0' && out + 1u < dst_size; ++i) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        if (c == '\r') continue;
        if (c == '\n') {
            if (out > 0u && dst[out - 1u] != ' ') dst[out++] = ' ';
        } else if (c >= 0x20u && c <= 0x7Eu) {
            dst[out++] = static_cast<char>(c);
        }
    }
    while (out > 0u && dst[out - 1u] == ' ') --out;
    dst[out] = '\0';
}

void extractFirstDataLine(const char *resp, char *out, const size_t out_size)
{
    if (out == nullptr || out_size == 0u) return;
    out[0] = '\0';
    if (resp == nullptr) return;
    const char *p = resp;
    while (*p != '\0') {
        while (*p == '\r' || *p == '\n' || *p == ' ') ++p;
        if (*p == '\0') break;
        const char *end = p;
        while (*end != '\0' && *end != '\r' && *end != '\n') ++end;
        const size_t len = static_cast<size_t>(end - p);
        if (len > 0u &&
            !(len == 2u && strncmp(p, "OK", 2) == 0) &&
            strncmp(p, "AT", 2) != 0) {
            const size_t copy = (len < out_size - 1u) ? len : (out_size - 1u);
            memcpy(out, p, copy);
            out[copy] = '\0';
            return;
        }
        p = end;
    }
}

int hexVal(const char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t hexDecode(const char *hex, const size_t max_bytes, uint8_t *out)
{
    if (hex == nullptr || out == nullptr || max_bytes == 0u) return 0u;
    if (*hex == '"') ++hex;
    size_t n = 0u;
    while (n < max_bytes && hex[0] != '\0' && hex[0] != '"' && hex[1] != '\0' && hex[1] != '"') {
        const int hi = hexVal(hex[0]);
        const int lo = hexVal(hex[1]);
        if (hi < 0 || lo < 0) break;
        out[n++] = static_cast<uint8_t>((hi << 4) | lo);
        hex += 2;
    }
    return n;
}

void hexEncode(const uint8_t *src, const size_t len, char *dst)
{
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (size_t i = 0u; i < len; ++i) {
        dst[i * 2u] = kHex[src[i] >> 4];
        dst[i * 2u + 1u] = kHex[src[i] & 0x0Fu];
    }
    dst[len * 2u] = '\0';
}

bool parseIpv4String(const char *s, uint32_t *out_ip)
{
    if (s == nullptr || out_ip == nullptr) return false;
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 &&
        a <= 255u && b <= 255u && c <= 255u && d <= 255u &&
        !(a == 0u && b == 0u && c == 0u && d == 0u) && a != 127u) {
        *out_ip = NRL_IPV4(a, b, c, d);
        return true;
    }
    return false;
}

// Pure Gregorian civil date -> days since 1970-01-01 (Howard Hinnant algorithm).
int64_t daysFromCivil(int64_t y, unsigned m, unsigned d)
{
    y -= (m <= 2u) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2u ? -3u : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

void maybeSyncClockFromCclk(const char *resp)
{
    if (s_time_synced_from_lte || resp == nullptr) return;
    if (time(nullptr) >= 1672531200) { // Already >= 2023-01-01 (e.g., SNTP synced)
        s_time_synced_from_lte = true;
        return;
    }
    const char *p = strstr(resp, "+CCLK:");
    if (p == nullptr) return;
    const char *q = strchr(p, '"');
    if (q == nullptr) return;
    int yy = 0, mm = 0, dd = 0, hh = 0, mi = 0, ss = 0;
    if (sscanf(q + 1, "%d/%d/%d,%d:%d:%d", &yy, &mm, &dd, &hh, &mi, &ss) != 6) {
        return;
    }
    const int year = (yy < 100) ? (2000 + yy) : yy;
    if (year < 2023 || year > 2099 || mm < 1 || mm > 12 || dd < 1 || dd > 31 ||
        hh < 0 || hh > 23 || mi < 0 || mi > 59 || ss < 0 || ss > 60) {
        return;
    }
    const int64_t days = daysFromCivil(year, static_cast<unsigned>(mm), static_cast<unsigned>(dd));
    const int64_t epoch = days * 86400LL + hh * 3600LL + mi * 60LL + ss;
    if (epoch < 1672531200LL) return;
    struct timeval tv = {};
    tv.tv_sec = static_cast<time_t>(epoch);
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
    s_time_synced_from_lte = true;
    ESP_LOGI(TAG, "Wall clock synced from 4G LTE (+CCLK): %04d-%02d-%02d %02d:%02d:%02d UTC",
             year, mm, dd, hh, mi, ss);
}

void resetAllSocketsLocked()
{
    for (int i = 0; i < kMaxSockets; ++i) {
        s_sockets[i].allocated = false;
        s_sockets[i].open = false;
        s_sockets[i].remote_closed = true;
        s_sockets[i].udp_head = 0u;
        s_sockets[i].udp_tail = 0u;
        s_sockets[i].udp_count = 0u;
        s_sockets[i].tcp_head = 0u;
        s_sockets[i].tcp_tail = 0u;
        s_sockets[i].tcp_count = 0u;
    }
}

bool ensureSocketBuffers(Ml307Socket &sock, const bool is_tcp)
{
    if (is_tcp) {
        if (sock.tcp_buf == nullptr) {
            sock.tcp_buf = static_cast<uint8_t *>(allocPsramOrHeap(kTcpBufCap));
        }
        return sock.tcp_buf != nullptr;
    }
    if (sock.udp_q == nullptr) {
        sock.udp_q = static_cast<UdpPkt *>(allocPsramOrHeap(sizeof(UdpPkt) * kUdpQueueCap));
    }
    return sock.udp_q != nullptr;
}

// Returns true if `line` was consumed as an asynchronous URC.
bool handleUrcLine(const char *line)
{
    if (line == nullptr || line[0] == '\0') return false;

    if (strncmp(line, "+MIPURC:", 8) == 0) {
        const char *p = line + 8;
        while (*p == ' ') ++p;
        if (strncmp(p, "\"rudp\",", 7) == 0) {
            p += 7;
            char *end1 = nullptr;
            const long id = strtol(p, &end1, 10);
            if (end1 == nullptr || *end1 != ',' || id < 0 || id >= kMaxSockets) return true;
            char *end2 = nullptr;
            const long dlen = strtol(end1 + 1, &end2, 10);
            if (end2 == nullptr || *end2 != ',' || dlen <= 0) return true;
            const char *hex = end2 + 1;
            const size_t want = (static_cast<size_t>(dlen) <= kUdpPktMax)
                                    ? static_cast<size_t>(dlen)
                                    : kUdpPktMax;
            uint8_t tmp[kUdpPktMax];
            const size_t decoded = hexDecode(hex, want, tmp);
            if (decoded > 0u) {
                lockSocks();
                Ml307Socket &sock = s_sockets[id];
                if (sock.allocated && !sock.is_tcp && sock.udp_q != nullptr) {
                    if (sock.udp_count >= kUdpQueueCap) {
                        // Drop oldest packet to keep voice latency low.
                        sock.udp_head = static_cast<uint8_t>((sock.udp_head + 1u) % kUdpQueueCap);
                        --sock.udp_count;
                    }
                    UdpPkt &slot = sock.udp_q[sock.udp_tail];
                    slot.len = static_cast<uint16_t>(decoded);
                    memcpy(slot.data, tmp, decoded);
                    sock.udp_tail = static_cast<uint8_t>((sock.udp_tail + 1u) % kUdpQueueCap);
                    ++sock.udp_count;
                }
                unlockSocks();
            }
            return true;
        }
        if (strncmp(p, "\"rtcp\",", 7) == 0) {
            p += 7;
            char *end1 = nullptr;
            const long id = strtol(p, &end1, 10);
            if (end1 == nullptr || *end1 != ',' || id < 0 || id >= kMaxSockets) return true;
            char *end2 = nullptr;
            const long dlen = strtol(end1 + 1, &end2, 10);
            if (end2 == nullptr || *end2 != ',' || dlen <= 0) return true;
            const char *hex = end2 + 1;
            const size_t want = (static_cast<size_t>(dlen) <= kUdpPktMax)
                                    ? static_cast<size_t>(dlen)
                                    : kUdpPktMax;
            uint8_t tmp[kUdpPktMax];
            const size_t decoded = hexDecode(hex, want, tmp);
            if (decoded > 0u) {
                lockSocks();
                Ml307Socket &sock = s_sockets[id];
                if (sock.allocated && sock.is_tcp && sock.tcp_buf != nullptr) {
                    for (size_t i = 0u; i < decoded; ++i) {
                        if (sock.tcp_count >= kTcpBufCap) break;
                        sock.tcp_buf[sock.tcp_tail] = tmp[i];
                        sock.tcp_tail = static_cast<uint16_t>((sock.tcp_tail + 1u) % kTcpBufCap);
                        ++sock.tcp_count;
                    }
                }
                unlockSocks();
            }
            return true;
        }
        if (strncmp(p, "\"disconn\",", 10) == 0 || strncmp(p, "\"closed\",", 9) == 0) {
            const char *comma = strchr(p, ',');
            if (comma != nullptr) {
                const int id = atoi(comma + 1);
                if (id >= 0 && id < kMaxSockets) {
                    lockSocks();
                    s_sockets[id].open = false;
                    s_sockets[id].remote_closed = true;
                    unlockSocks();
                    ESP_LOGW(TAG, "Socket %d remote closed (%s)", id, line);
                }
            }
            return true;
        }
        return true;
    }

    if (strncmp(line, "+MIPOPEN:", 9) == 0) {
        int id = -1;
        int err = -1;
        if (sscanf(line + 9, " %d,%d", &id, &err) == 2 && id >= 0 && id < kMaxSockets) {
            s_mipopen_err[id] = err;
            s_mipopen_done[id] = true;
        }
        return true;
    }

    if (strncmp(line, "+MIPCLOSE:", 10) == 0) {
        int id = -1;
        if (sscanf(line + 10, " %d", &id) == 1 && id >= 0 && id < kMaxSockets) {
            lockSocks();
            s_sockets[id].open = false;
            unlockSocks();
        }
        return true;
    }

    if (strncmp(line, "+MIPCALL: 1,0", 13) == 0) {
        ESP_LOGW(TAG, "PDP bearer dropped URC: %s", line);
        s_pdp_dropped.store(true, std::memory_order_release);
        return true;
    }

    return false;
}

// Feed raw UART bytes into line assembler; invoke cb(line) for each non-empty line.
// Always dispatches async URCs before passing non-URC lines to caller.
template <typename LineCb>
void pumpUartLines(const uint32_t wait_ms, LineCb &&cb)
{
    if (!s_uart_installed || s_line_buf == nullptr) return;
    uint8_t chunk[128];
    const int n = uart_read_bytes(kUartNum, chunk, sizeof(chunk), pdMS_TO_TICKS(wait_ms));
    if (n <= 0) return;
    for (int i = 0; i < n; ++i) {
        const uint8_t b = chunk[i];
        if (b == '\r') continue;
        if (b == '\n') {
            if (s_line_len > 0u) {
                s_line_buf[s_line_len] = '\0';
                const bool is_urc = handleUrcLine(s_line_buf);
                cb(s_line_buf, is_urc);
                s_line_len = 0u;
            }
        } else if (b != '\0') {
            if (s_line_len + 1u < kUartLineCap) {
                s_line_buf[s_line_len++] = static_cast<char>(b);
            }
        }
    }
}

void setModemPowerPin(const bool on)
{
#if defined(NRL_PIN_ML307_POWER) && NRL_PIN_ML307_POWER >= 0
    if (!s_pwr_pin_inited) {
        gpio_reset_pin(static_cast<gpio_num_t>(NRL_PIN_ML307_POWER));
        gpio_set_direction(static_cast<gpio_num_t>(NRL_PIN_ML307_POWER), GPIO_MODE_INPUT_OUTPUT);
        s_pwr_pin_inited = true;
    }
    const int level = on ? (NRL_PIN_ML307_POWER_ON_LEVEL ? 1 : 0)
                         : (NRL_PIN_ML307_POWER_ON_LEVEL ? 0 : 1);
    gpio_set_level(static_cast<gpio_num_t>(NRL_PIN_ML307_POWER), level);
    ESP_LOGI(TAG, "ML307 PWRKEY GPIO%d=%d (%s)", NRL_PIN_ML307_POWER, level, on ? "ASSERT" : "RELEASE");
#else
    (void)on;
#endif
}

bool ensureUartInstalled()
{
    if (s_uart_installed) return true;
    if (s_line_buf == nullptr) {
        s_line_buf = static_cast<char *>(allocPsramOrHeap(kUartLineCap));
    }
    if (s_tx_cmd_buf == nullptr) {
        s_tx_cmd_buf = static_cast<char *>(allocPsramOrHeap(kMaxSendChunk * 2u + 64u));
    }
    if (s_line_buf == nullptr || s_tx_cmd_buf == nullptr) {
        ESP_LOGE(TAG, "failed to allocate UART line buffers");
        return false;
    }

    // Detach GPIO42 (MTMS/JTAG default function on ESP32-S3) and GPIO1 before
    // routing them through the UART1 GPIO matrix.
    gpio_reset_pin(static_cast<gpio_num_t>(NRL_PIN_ML307_UART_RX));
    gpio_reset_pin(static_cast<gpio_num_t>(NRL_PIN_ML307_UART_TX));
    gpio_set_pull_mode(static_cast<gpio_num_t>(NRL_PIN_ML307_UART_RX), GPIO_PULLUP_ONLY);

    uart_config_t ucfg = {};
    ucfg.baud_rate = kDefaultBaud;
    ucfg.data_bits = UART_DATA_8_BITS;
    ucfg.parity = UART_PARITY_DISABLE;
    ucfg.stop_bits = UART_STOP_BITS_1;
    ucfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    ucfg.source_clk = UART_SCLK_DEFAULT;

    esp_err_t err = uart_driver_install(kUartNum, kUartRxBufBytes, kUartTxBufBytes, 0, nullptr, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "UART%d install failed: %s", static_cast<int>(kUartNum), esp_err_to_name(err));
        return false;
    }
    err = uart_param_config(kUartNum, &ucfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART%d param config failed: %s", static_cast<int>(kUartNum), esp_err_to_name(err));
        return false;
    }
    err = uart_set_pin(kUartNum, NRL_PIN_ML307_UART_TX, NRL_PIN_ML307_UART_RX,
                       UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "UART%d set_pin TX=%d RX=%d failed: %s",
                 static_cast<int>(kUartNum), NRL_PIN_ML307_UART_TX, NRL_PIN_ML307_UART_RX,
                 esp_err_to_name(err));
        return false;
    }
    s_uart_installed = true;
    return true;
}

// Send an AT command and wait for OK / ERROR while transparently dispatching
// any incoming +MIPURC / +MIPOPEN URCs that arrive during the transaction!
bool sendAtCommand(const char *cmd, char *resp, const size_t resp_size,
                   const uint32_t timeout_ms, const bool flush_rx = false)
{
    if (!s_uart_installed || cmd == nullptr) return false;
    if (flush_rx) {
        (void)uart_flush_input(kUartNum);
        s_line_len = 0u;
    }
    uart_write_bytes(kUartNum, cmd, strlen(cmd));
    uart_write_bytes(kUartNum, "\r\n", 2);

    if (resp != nullptr && resp_size > 0u) resp[0] = '\0';
    size_t rlen = 0u;
    bool done = false;
    bool ok = false;

    const uint32_t start = nowMs();
    while (!done && (nowMs() - start) < timeout_ms) {
        pumpUartLines(15u, [&](const char *line, const bool is_urc) {
            if (is_urc) return;
            if (resp != nullptr && resp_size > 1u) {
                const int w = snprintf(resp + rlen, resp_size - rlen,
                                       "%s%s", rlen > 0u ? "\n" : "", line);
                if (w > 0) {
                    const size_t adv = static_cast<size_t>(w);
                    rlen = (rlen + adv < resp_size) ? (rlen + adv) : (resp_size - 1u);
                }
            }
            if (strcmp(line, "OK") == 0) {
                done = true;
                ok = true;
            } else if (strcmp(line, "ERROR") == 0 ||
                       strncmp(line, "+CME ERROR:", 11) == 0 ||
                       strncmp(line, "+CMS ERROR:", 11) == 0) {
                done = true;
                ok = false;
            }
        });
    }
    return ok;
}

bool probeAtAtBaud(const int baud)
{
    (void)uart_set_baudrate(kUartNum, static_cast<uint32_t>(baud));
    vTaskDelay(pdMS_TO_TICKS(50));
    for (int i = 0; i < 3; ++i) {
        if (sendAtCommand("AT", nullptr, 0u, 350u, true)) {
            ESP_LOGI(TAG, "AT probe OK at %d bps", baud);
            return true;
        }
    }
    return false;
}

bool syncModemBaud()
{
    static constexpr int kProbeBauds[] = {921600, 115200, 460800, 230400, 57600, 9600};
    for (const int baud : kProbeBauds) {
        if (probeAtAtBaud(baud)) {
            if (baud != kTargetBaud) {
                char cmd[32];
                snprintf(cmd, sizeof(cmd), "AT+IPR=%d", kTargetBaud);
                if (sendAtCommand(cmd, nullptr, 0u, 600u, true)) {
                    vTaskDelay(pdMS_TO_TICKS(100));
                    if (probeAtAtBaud(kTargetBaud)) {
                        ESP_LOGI(TAG, "ML307R UART switched %d -> %d bps", baud, kTargetBaud);
                        return true;
                    }
                }
                (void)uart_set_baudrate(kUartNum, static_cast<uint32_t>(baud));
                ESP_LOGW(TAG, "ML307R staying at %d bps", baud);
            }
            return true;
        }
    }
    return false;
}

void querySignalAndOperator(const bool query_operator)
{
    char resp[256] = {};
    if (sendAtCommand("AT+CSQ", resp, sizeof(resp), 800u)) {
        const char *p = strstr(resp, "+CSQ:");
        if (p != nullptr) {
            int rssi = 99;
            int ber = 99;
            if (sscanf(p + 5, " %d,%d", &rssi, &ber) >= 1) {
                lockState();
                s_status.csq = static_cast<int8_t>(rssi);
                s_status.rssi_dbm = (rssi >= 0 && rssi <= 31)
                                        ? static_cast<int16_t>(-113 + rssi * 2)
                                        : 0;
                unlockState();
            }
        }
    }
    if (!query_operator) return;

    resp[0] = '\0';
    if (sendAtCommand("AT+COPS?", resp, sizeof(resp), 1000u)) {
        const char *q1 = strchr(resp, '"');
        if (q1 != nullptr) {
            const char *q2 = strchr(q1 + 1, '"');
            if (q2 != nullptr && q2 > q1 + 1) {
                char op[32] = {};
                const size_t len = static_cast<size_t>(q2 - (q1 + 1));
                const size_t copy = (len < sizeof(op) - 1u) ? len : (sizeof(op) - 1u);
                memcpy(op, q1 + 1, copy);
                op[copy] = '\0';
                lockState();
                snprintf(s_status.operator_name, sizeof(s_status.operator_name), "%s", op);
                unlockState();
            }
        }
    }
}

bool checkPsRegistered()
{
    char resp[256] = {};
    const char *cmds[2] = {"AT+CEREG?", "AT+CGREG?"};
    for (const char *cmd : cmds) {
        resp[0] = '\0';
        if (sendAtCommand(cmd, resp, sizeof(resp), 800u)) {
            const char *p = strchr(resp, ':');
            if (p != nullptr) {
                int n = 0;
                int stat = 0;
                if (sscanf(p + 1, " %d,%d", &n, &stat) == 2 && (stat == 1 || stat == 5)) {
                    return true;
                }
            }
        }
    }
    return false;
}

// Parse "+MIPCALL: 1,1,\"10.39.9.82\",..." -> extracts IPv4.
bool queryMipcallIpv4(uint32_t *out_ip)
{
    if (out_ip != nullptr) *out_ip = 0u;
    char resp[256] = {};
    if (!sendAtCommand("AT+MIPCALL?", resp, sizeof(resp), 1200u)) {
        return false;
    }
    const char *p = strstr(resp, "+MIPCALL:");
    if (p == nullptr) return false;
    int cid = 0, state = 0;
    if (sscanf(p + 9, " %d,%d", &cid, &state) != 2 || state != 1) {
        return false;
    }
    const char *q1 = strchr(p, '"');
    if (q1 == nullptr) return false;
    const char *q2 = strchr(q1 + 1, '"');
    if (q2 == nullptr || q2 <= q1 + 1) return false;
    char ip_str[32] = {};
    const size_t len = static_cast<size_t>(q2 - (q1 + 1));
    if (len >= sizeof(ip_str)) return false;
    memcpy(ip_str, q1 + 1, len);
    ip_str[len] = '\0';
    return parseIpv4String(ip_str, out_ip);
}

bool activatePdpIpv4(const Cellular4gConfig &cfg, uint32_t *out_ip)
{
    // If no custom APN is set and carrier default bearer is already active with IPv4, use it immediately!
    if (cfg.apn[0] == '\0' && queryMipcallIpv4(out_ip)) {
        return true;
    }

    if (cfg.apn[0] != '\0') {
        (void)sendAtCommand("AT+MIPCALL=0,1", nullptr, 0u, 2000u);
        char apn_cmd[96];
        snprintf(apn_cmd, sizeof(apn_cmd), "AT+CGDCONT=1,\"IP\",\"%s\"", cfg.apn);
        (void)sendAtCommand(apn_cmd, nullptr, 0u, 1500u);
    }

    (void)sendAtCommand("AT+MIPCALL=1,1", nullptr, 0u, 5000u);
    for (int i = 0; i < 6; ++i) {
        if (queryMipcallIpv4(out_ip)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    // Fallback: if carrier defaulted to IPv6-only after reactivation, force IPv4 context.
    (void)sendAtCommand("AT+MIPCALL=0,1", nullptr, 0u, 2000u);
    char ip_ctx[96];
    snprintf(ip_ctx, sizeof(ip_ctx), "AT+CGDCONT=1,\"IP\",\"%s\"", cfg.apn);
    (void)sendAtCommand(ip_ctx, nullptr, 0u, 1500u);
    (void)sendAtCommand("AT+MIPCALL=1,1", nullptr, 0u, 5000u);
    for (int i = 0; i < 8; ++i) {
        if (queryMipcallIpv4(out_ip)) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return false;
}

void doHandleOpenReq(ModemReq &req)
{
    req.result = -1;
    req.ok = false;
    if (!s_online.load(std::memory_order_acquire)) return;

    int id = -1;
    lockSocks();
    for (int i = 0; i < kMaxSockets; ++i) {
        if (!s_sockets[i].allocated) {
            if (!ensureSocketBuffers(s_sockets[i], req.is_tcp)) {
                unlockSocks();
                ESP_LOGE(TAG, "OOM allocating 4G socket %d buffer", i);
                return;
            }
            s_sockets[i].allocated = true;
            s_sockets[i].open = false;
            s_sockets[i].is_tcp = req.is_tcp;
            s_sockets[i].remote_closed = false;
            s_sockets[i].udp_head = 0u;
            s_sockets[i].udp_tail = 0u;
            s_sockets[i].udp_count = 0u;
            s_sockets[i].tcp_head = 0u;
            s_sockets[i].tcp_tail = 0u;
            s_sockets[i].tcp_count = 0u;
            id = i;
            break;
        }
    }
    unlockSocks();
    if (id < 0) {
        ESP_LOGW(TAG, "No free ML307R socket slots (max %d)", kMaxSockets);
        return;
    }

    char cmd[192];
    char resp[128] = {};
    snprintf(cmd, sizeof(cmd), "AT+MIPCLOSE=%d", id);
    (void)sendAtCommand(cmd, nullptr, 0u, 500u);

    // Configure HEX encoding for both TX and RX so binary packets are 100% framed.
    snprintf(cmd, sizeof(cmd), "AT+MIPCFG=\"encoding\",%d,1,1", id);
    if (!sendAtCommand(cmd, resp, sizeof(resp), 1000u)) {
        ESP_LOGW(TAG, "MIPCFG encoding failed on sock %d: %s", id, resp);
    }

    s_mipopen_done[id] = false;
    s_mipopen_err[id] = -1;
    snprintf(cmd, sizeof(cmd), "AT+MIPOPEN=%d,\"%s\",\"%s\",%u,60,0",
             id, req.is_tcp ? "TCP" : "UDP", req.host, static_cast<unsigned>(req.port));
    const bool cmd_ok = sendAtCommand(cmd, resp, sizeof(resp), 3000u);
    if (!cmd_ok) {
        ESP_LOGW(TAG, "MIPOPEN cmd failed (%s:%u): %s", req.host, static_cast<unsigned>(req.port), resp);
        lockSocks();
        s_sockets[id].allocated = false;
        unlockSocks();
        return;
    }

    // Wait for async +MIPOPEN: <id>,<err> URC (may already have arrived during OK).
    const uint32_t wait_start = nowMs();
    const uint32_t wait_ms = (req.timeout_ms >= 1000u) ? req.timeout_ms : 6000u;
    while (!s_mipopen_done[id] && (nowMs() - wait_start) < wait_ms) {
        pumpUartLines(20u, [](const char *, const bool) {});
    }

    if (s_mipopen_done[id] && s_mipopen_err[id] == 0) {
        lockSocks();
        s_sockets[id].open = true;
        s_sockets[id].remote_closed = false;
        unlockSocks();
        req.result = id;
        req.ok = true;
        ESP_LOGI(TAG, "4G %s socket %d opened -> %s:%u",
                 req.is_tcp ? "TCP" : "UDP", id, req.host, static_cast<unsigned>(req.port));
    } else {
        ESP_LOGW(TAG, "4G %s socket %d open failed (%s:%u done=%d err=%d)",
                 req.is_tcp ? "TCP" : "UDP", id, req.host, static_cast<unsigned>(req.port),
                 s_mipopen_done[id] ? 1 : 0, s_mipopen_err[id]);
        snprintf(cmd, sizeof(cmd), "AT+MIPCLOSE=%d", id);
        (void)sendAtCommand(cmd, nullptr, 0u, 500u);
        lockSocks();
        s_sockets[id].allocated = false;
        s_sockets[id].open = false;
        unlockSocks();
    }
}

void doHandleSendReq(ModemReq &req)
{
    req.result = -1;
    req.ok = false;
    const int id = req.sock_id;
    if (id < 0 || id >= kMaxSockets || req.tx_data == nullptr || req.tx_len == 0u ||
        !s_online.load(std::memory_order_acquire) || s_tx_cmd_buf == nullptr) {
        return;
    }

    bool is_open = false;
    bool is_tcp = false;
    lockSocks();
    is_open = s_sockets[id].allocated && s_sockets[id].open;
    is_tcp = s_sockets[id].is_tcp;
    unlockSocks();
    if (!is_open) return;

    size_t sent_total = 0u;
    while (sent_total < req.tx_len) {
        size_t chunk = req.tx_len - sent_total;
        if (chunk > kMaxSendChunk) {
            if (!is_tcp) {
                chunk = kMaxSendChunk; // truncate oversized UDP datagram
            } else {
                chunk = kMaxSendChunk;
            }
        }
        const int hdr_len = snprintf(s_tx_cmd_buf, 32u, "AT+MIPSEND=%d,%u,\"",
                                     id, static_cast<unsigned>(chunk));
        hexEncode(req.tx_data + sent_total, chunk, s_tx_cmd_buf + hdr_len);
        const size_t pos = static_cast<size_t>(hdr_len) + chunk * 2u;
        s_tx_cmd_buf[pos] = '"';
        s_tx_cmd_buf[pos + 1u] = '\0';

        char resp[128] = {};
        if (!sendAtCommand(s_tx_cmd_buf, resp, sizeof(resp), 2000u)) {
            ESP_LOGW(TAG, "4G MIPSEND sock=%d len=%u failed: %s",
                     id, static_cast<unsigned>(chunk), resp);
            if (strstr(resp, "553") != nullptr || strstr(resp, "552") != nullptr) {
                lockSocks();
                s_sockets[id].open = false;
                s_sockets[id].remote_closed = true;
                unlockSocks();
            }
            return;
        }
        sent_total += chunk;
        if (!is_tcp) break;
    }
    req.result = static_cast<int>(sent_total);
    req.ok = true;
}

void doHandleCloseReq(ModemReq &req)
{
    const int id = req.sock_id;
    if (id >= 0 && id < kMaxSockets) {
        char cmd[32];
        snprintf(cmd, sizeof(cmd), "AT+MIPCLOSE=%d", id);
        (void)sendAtCommand(cmd, nullptr, 0u, 800u);
        lockSocks();
        s_sockets[id].allocated = false;
        s_sockets[id].open = false;
        s_sockets[id].remote_closed = false;
        s_sockets[id].udp_head = 0u;
        s_sockets[id].udp_tail = 0u;
        s_sockets[id].udp_count = 0u;
        s_sockets[id].tcp_head = 0u;
        s_sockets[id].tcp_tail = 0u;
        s_sockets[id].tcp_count = 0u;
        unlockSocks();
    }
    req.result = 0;
    req.ok = true;
}

void servicePendingReq()
{
    if (!s_req_pending.load(std::memory_order_acquire)) return;
    switch (s_req.type) {
    case ReqType::Open:
        doHandleOpenReq(s_req);
        break;
    case ReqType::Send:
        doHandleSendReq(s_req);
        break;
    case ReqType::Close:
        doHandleCloseReq(s_req);
        break;
    case ReqType::RawAt: {
        char raw[512] = {};
        s_req.ok = sendAtCommand(s_req.raw_cmd, raw, sizeof(raw), s_req.timeout_ms);
        formatPrintableResp(raw, s_req.raw_resp, sizeof(s_req.raw_resp));
        s_req.result = s_req.ok ? 0 : -1;
        break;
    }
    case ReqType::None:
        break;
    }
    s_req_pending.store(false, std::memory_order_release);
    xSemaphoreGive(s_req_done);
}

bool submitReq(const uint32_t wait_ms)
{
    (void)xSemaphoreTake(s_req_done, 0);
    s_req_pending.store(true, std::memory_order_release);
    const bool done = (xSemaphoreTake(s_req_done, pdMS_TO_TICKS(wait_ms)) == pdTRUE);
    if (!done) {
        s_req_pending.store(false, std::memory_order_release);
    }
    return done;
}

bool anySocketOpen()
{
    bool any = false;
    lockSocks();
    for (int i = 0; i < kMaxSockets; ++i) {
        if (s_sockets[i].allocated && s_sockets[i].open) {
            any = true;
            break;
        }
    }
    unlockSocks();
    return any;
}

void goOffline()
{
    const bool was_online = s_online.exchange(false, std::memory_order_acq_rel);
    lockSocks();
    resetAllSocketsLocked();
    unlockSocks();
    lockState();
    s_status.connected = false;
    s_status.ip_addr = 0u;
    s_status.dns_addr = 0u;
    unlockState();
    if (was_online) {
        CONFIG_NOTIFY_Bump();
    }
}

void ml307Task(void *)
{
    if (!ensureUartInstalled()) {
        setStateText("ERROR");
        vTaskDelete(nullptr);
        return;
    }

    uint32_t backoff_ms = 2000u;
    bool first_boot = true;

    for (;;) {
        Cellular4gConfig cfg = {};
        CELLULAR_4G_GetConfig(&cfg);

        if (!cfg.enabled) {
            goOffline();
            lockState();
            s_status.enabled = false;
            s_status.modem_ready = false;
            s_status.sim_ready = false;
            s_status.registered = false;
            s_status.csq = -1;
            s_status.rssi_dbm = 0;
            snprintf(s_status.state, sizeof(s_status.state), "OFF");
            unlockState();
            if (probeAtAtBaud(kTargetBaud) || probeAtAtBaud(kDefaultBaud)) {
                (void)sendAtCommand("AT+CFUN=0", nullptr, 0u, 1000u);
            }
            setModemPowerPin(false);
            while (true) {
                vTaskDelay(pdMS_TO_TICKS(500));
                CELLULAR_4G_GetConfig(&cfg);
                if (cfg.enabled) {
                    first_boot = true;
                    break;
                }
            }
            continue;
        }

        s_reconfig_req.store(false, std::memory_order_relaxed);
        s_reconnect_req.store(false, std::memory_order_relaxed);
        s_pdp_dropped.store(false, std::memory_order_relaxed);
        goOffline();

        lockState();
        s_status.enabled = true;
        unlockState();

        // Step 1: Match official ESP32-S3-AI-2E gezipai_board.cc: hold GPIO17=1
        // continuously so ML307R powers on and stays on.
        setStateText("BOOTING");
        if (!s_pwr_pin_inited || first_boot) {
            setModemPowerPin(true);
            first_boot = false;
            (void)uart_set_baudrate(kUartNum, static_cast<uint32_t>(kDefaultBaud));
            char boot_rx[160] = {};
            size_t boot_len = 0u;
            const uint32_t wait_start = nowMs();
            while ((nowMs() - wait_start) < 3500u) {
                uint8_t chunk[64];
                const int n = uart_read_bytes(kUartNum, chunk, sizeof(chunk), pdMS_TO_TICKS(100));
                if (n > 0) {
                    for (int i = 0; i < n && boot_len + 1u < sizeof(boot_rx); ++i) {
                        boot_rx[boot_len++] = (chunk[i] >= 0x20 && chunk[i] <= 0x7E)
                                                  ? static_cast<char>(chunk[i])
                                                  : '.';
                    }
                    boot_rx[boot_len] = '\0';
                    if (strstr(boot_rx, "READY") != nullptr || strstr(boot_rx, "RDY") != nullptr) {
                        break;
                    }
                }
            }
            if (boot_len > 0u) {
                ESP_LOGI(TAG, "ML307R boot RX (%uB): %s", static_cast<unsigned>(boot_len), boot_rx);
            }
        }

        setStateText("PROBING");
        if (!syncModemBaud()) {
            ESP_LOGW(TAG, "ML307R not responding on UART%d (TX=%d RX=%d), retrying in %lu ms",
                     static_cast<int>(kUartNum), NRL_PIN_ML307_UART_TX, NRL_PIN_ML307_UART_RX,
                     static_cast<unsigned long>(backoff_ms));
            setStateText("NO_MODEM");
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            backoff_ms = (backoff_ms < 10000u) ? (backoff_ms + 2000u) : 10000u;
            continue;
        }
        backoff_ms = 2000u;

        (void)sendAtCommand("ATE0", nullptr, 0u, 500u, true);
        (void)sendAtCommand("AT+CMEE=1", nullptr, 0u, 500u);
        (void)sendAtCommand("AT+CFUN=1", nullptr, 0u, 1500u);

        char resp[256] = {};
        char line[64] = {};
        if (sendAtCommand("AT+CGMM", resp, sizeof(resp), 800u)) {
            extractFirstDataLine(resp, line, sizeof(line));
            lockState();
            snprintf(s_status.model, sizeof(s_status.model), "%s", line);
            s_status.modem_ready = true;
            unlockState();
        } else {
            lockState();
            s_status.modem_ready = true;
            unlockState();
        }
        if (sendAtCommand("AT+CGSN=1", resp, sizeof(resp), 800u)) {
            const char *p = strchr(resp, ':');
            extractFirstDataLine(p != nullptr ? p + 1 : resp, line, sizeof(line));
            lockState();
            snprintf(s_status.imei, sizeof(s_status.imei), "%s", line);
            unlockState();
        } else if (sendAtCommand("AT+CGSN", resp, sizeof(resp), 800u)) {
            extractFirstDataLine(resp, line, sizeof(line));
            lockState();
            snprintf(s_status.imei, sizeof(s_status.imei), "%s", line);
            unlockState();
        }

        // Close any stale sockets from a previous warm ESP32 reset.
        for (int i = 0; i < kMaxSockets; ++i) {
            char close_cmd[24];
            snprintf(close_cmd, sizeof(close_cmd), "AT+MIPCLOSE=%d", i);
            (void)sendAtCommand(close_cmd, nullptr, 0u, 300u);
        }

        // Step 2: Wait for SIM READY.
        bool sim_ok = false;
        for (int attempt = 0; attempt < 15 && !s_reconfig_req.load(std::memory_order_relaxed); ++attempt) {
            resp[0] = '\0';
            if (sendAtCommand("AT+CPIN?", resp, sizeof(resp), 1000u) &&
                strstr(resp, "READY") != nullptr) {
                sim_ok = true;
                break;
            }
            setStateText("NO_SIM");
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        lockState();
        s_status.sim_ready = sim_ok;
        unlockState();
        if (!sim_ok) {
            ESP_LOGW(TAG, "SIM not ready, retrying...");
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        resp[0] = '\0';
        if (sendAtCommand("AT+ICCID", resp, sizeof(resp), 800u) ||
            sendAtCommand("AT+CCID", resp, sizeof(resp), 800u)) {
            const char *p = strchr(resp, ':');
            extractFirstDataLine(p != nullptr ? p + 1 : resp, line, sizeof(line));
            lockState();
            snprintf(s_status.iccid, sizeof(s_status.iccid), "%s", line);
            unlockState();
        }

        // Step 3: Wait for LTE PS network registration.
        setStateText("REGISTERING");
        bool reg_ok = false;
        for (int attempt = 0; attempt < 45 && !s_reconfig_req.load(std::memory_order_relaxed); ++attempt) {
            if ((attempt % 3) == 0) {
                querySignalAndOperator(true);
            }
            if (checkPsRegistered()) {
                reg_ok = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        lockState();
        s_status.registered = reg_ok;
        unlockState();
        if (!reg_ok) {
            ESP_LOGW(TAG, "4G PS registration timed out, retrying...");
            vTaskDelay(pdMS_TO_TICKS(3000));
            continue;
        }
        querySignalAndOperator(true);

        // Step 4: Activate ML307R native IPv4 PDP bearer (+MIPCALL).
        CELLULAR_4G_GetConfig(&cfg);
        if (!cfg.enabled) continue;
        setStateText("DIALING");

        uint32_t ip_addr = 0u;
        if (!activatePdpIpv4(cfg, &ip_addr)) {
            ESP_LOGW(TAG, "4G PDP activation (+MIPCALL) failed to obtain IPv4, retrying...");
            vTaskDelay(pdMS_TO_TICKS(4000));
            continue;
        }

        // Sync system clock from LTE network time if SNTP hasn't synced yet.
        if (sendAtCommand("AT+CCLK?", resp, sizeof(resp), 800u)) {
            maybeSyncClockFromCclk(resp);
        }

        lockState();
        s_status.connected = true;
        s_status.ip_addr = ip_addr;
        snprintf(s_status.state, sizeof(s_status.state), "ONLINE");
        unlockState();
        s_online.store(true, std::memory_order_release);
        CONFIG_NOTIFY_Bump();

        char ip_text[16] = {};
        nrlIpToString(ip_addr, ip_text, sizeof(ip_text));
        ESP_LOGI(TAG, "4G ONLINE (ML307R AT-Socket): ip=%s op=%s rssi=%d dBm",
                 ip_text, s_status.operator_name, static_cast<int>(s_status.rssi_dbm));

        // Step 5: Online multiplexing loop (URC RX pump + synchronous socket TX/open/close).
        uint32_t last_health_ms = nowMs();
        while (!s_pdp_dropped.load(std::memory_order_acquire) &&
               !s_reconfig_req.load(std::memory_order_acquire) &&
               !s_reconnect_req.load(std::memory_order_acquire)) {
            servicePendingReq();

            const uint32_t poll_ms = anySocketOpen() ? 5u : 25u;
            pumpUartLines(poll_ms, [](const char *, const bool) {});

            servicePendingReq();

            const uint32_t now = nowMs();
            if ((now - last_health_ms) >= kHealthPollMs) {
                last_health_ms = now;
                querySignalAndOperator(false);
                uint32_t cur_ip = 0u;
                if (!queryMipcallIpv4(&cur_ip)) {
                    ESP_LOGW(TAG, "4G health check: +MIPCALL IPv4 lost -> reconnecting");
                    break;
                }
                if (cur_ip != ip_addr) {
                    ip_addr = cur_ip;
                    lockState();
                    s_status.ip_addr = ip_addr;
                    unlockState();
                    CONFIG_NOTIFY_Bump();
                }
                if (!s_time_synced_from_lte && sendAtCommand("AT+CCLK?", resp, sizeof(resp), 600u)) {
                    maybeSyncClockFromCclk(resp);
                }
            }
        }

        goOffline();
        lockState();
        ++s_status.reconnects;
        unlockState();
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
}

} // namespace

extern "C" bool CELLULAR_4G_Init(void)
{
    ensureLocks();
    loadConfig();
    if (s_initialized) return true;

    lockState();
    memset(&s_status, 0, sizeof(s_status));
    s_status.supported = true;
    s_status.enabled = s_cfg.enabled;
    s_status.csq = -1;
    snprintf(s_status.state, sizeof(s_status.state), s_cfg.enabled ? "BOOTING" : "OFF");
    unlockState();

    // Internal DRAM stack (4 KB) so NVS writes & UART calls are always safe.
    if (xTaskCreatePinnedToCore(ml307Task, "ml307_4g", 4096u, nullptr, 4, &s_task, 0) != pdPASS) {
        ESP_LOGE(TAG, "failed to create ml307_4g task");
        s_task = nullptr;
        return false;
    }

    s_initialized = true;
    ESP_LOGI(TAG, "ML307R UART 4G AT-Socket service initialized (UART%d TX=%d RX=%d PWR=%d)",
             static_cast<int>(kUartNum), NRL_PIN_ML307_UART_TX,
             NRL_PIN_ML307_UART_RX, NRL_PIN_ML307_POWER);
    return true;
}

extern "C" bool CELLULAR_4G_IsSupported(void) { return true; }

extern "C" bool CELLULAR_4G_IsConnected(void)
{
    return s_online.load(std::memory_order_acquire);
}

extern "C" bool CELLULAR_4G_KeepApOnCellular(void)
{
    loadConfig();
    lockState();
    const bool keep = s_cfg.keep_ap_on_4g;
    unlockState();
    return keep;
}

extern "C" uint32_t CELLULAR_4G_Ip(void)
{
    if (!s_online.load(std::memory_order_acquire)) return 0u;
    lockState();
    const uint32_t ip = s_status.ip_addr;
    unlockState();
    return ip;
}

extern "C" bool CELLULAR_4G_ShouldUseForTraffic(void)
{
    if (!s_online.load(std::memory_order_acquire)) {
        return false;
    }
    const bool has_lan_or_wifi = nrlExternalNetworkConnected() || nrlWifiStaConnected();
    if (!has_lan_or_wifi) {
        return true;
    }
    loadConfig();
    lockState();
    const bool prefer_wifi = s_cfg.prefer_wifi;
    unlockState();
    return !prefer_wifi;
}

extern "C" void CELLULAR_4G_GetConfig(Cellular4gConfig *out)
{
    if (out == nullptr) return;
    loadConfig();
    lockState();
    *out = s_cfg;
    unlockState();
}

extern "C" bool CELLULAR_4G_SetConfig(const Cellular4gConfig *cfg, const bool persist)
{
    if (cfg == nullptr) return false;
    loadConfig();
    char clean_apn[sizeof(s_cfg.apn)] = {};
    sanitizeApn(cfg->apn, clean_apn, sizeof(clean_apn));

    bool need_reconfig = false;
    bool ok = true;
    lockState();
    if (s_cfg.enabled != cfg->enabled ||
        strcmp(s_cfg.apn, clean_apn) != 0) {
        need_reconfig = true;
    }
    s_cfg.enabled = cfg->enabled;
    s_cfg.prefer_wifi = cfg->prefer_wifi;
    s_cfg.keep_ap_on_4g = cfg->keep_ap_on_4g;
    snprintf(s_cfg.apn, sizeof(s_cfg.apn), "%s", clean_apn);
    s_status.enabled = s_cfg.enabled;
    if (persist) {
        ok = saveConfigLocked();
    }
    unlockState();

    if (need_reconfig) {
        s_reconfig_req.store(true, std::memory_order_release);
    }
    CONFIG_NOTIFY_Bump();
    return ok;
}

extern "C" void CELLULAR_4G_GetStatus(Cellular4gStatus *out)
{
    if (out == nullptr) return;
    loadConfig();
    lockState();
    *out = s_status;
    out->supported = true;
    out->enabled = s_cfg.enabled;
    unlockState();
}

extern "C" void CELLULAR_4G_Reconnect(void)
{
    s_reconnect_req.store(true, std::memory_order_release);
}

extern "C" bool CELLULAR_4G_ExecAt(const char *cmd, char *resp, const size_t resp_size,
                                   const uint32_t timeout_ms)
{
    if (resp != nullptr && resp_size > 0u) resp[0] = '\0';
    if (cmd == nullptr || cmd[0] == '\0' || !s_initialized) {
        return false;
    }
    ensureLocks();
    if (xSemaphoreTake(s_req_lock, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return false;
    }
    s_req.type = ReqType::RawAt;
    snprintf(s_req.raw_cmd, sizeof(s_req.raw_cmd), "%s", cmd);
    s_req.timeout_ms = (timeout_ms >= 200u && timeout_ms <= 8000u) ? timeout_ms : 2000u;
    s_req.raw_resp[0] = '\0';
    s_req.ok = false;

    const bool done = submitReq(s_req.timeout_ms + 3000u);
    const bool ok = done && s_req.ok;
    if (done && resp != nullptr && resp_size > 0u) {
        snprintf(resp, resp_size, "%s", s_req.raw_resp);
    }
    xSemaphoreGive(s_req_lock);
    return ok;
}

extern "C" int CELLULAR_4G_SocketOpen(const bool is_tcp, const char *host,
                                      const uint16_t port, const uint32_t timeout_ms)
{
    if (!s_initialized || !s_online.load(std::memory_order_acquire) ||
        host == nullptr || host[0] == '\0' || port == 0u) {
        return -1;
    }
    ensureLocks();
    if (xSemaphoreTake(s_req_lock, pdMS_TO_TICKS(3000)) != pdTRUE) {
        return -1;
    }
    s_req.type = ReqType::Open;
    s_req.is_tcp = is_tcp;
    snprintf(s_req.host, sizeof(s_req.host), "%s", host);
    s_req.port = port;
    s_req.timeout_ms = (timeout_ms >= 1000u && timeout_ms <= 15000u) ? timeout_ms : 6000u;
    s_req.result = -1;
    s_req.ok = false;

    const bool done = submitReq(s_req.timeout_ms + 4000u);
    const int handle = (done && s_req.ok) ? s_req.result : -1;
    xSemaphoreGive(s_req_lock);
    return handle;
}

extern "C" int CELLULAR_4G_SocketSend(const int handle, const void *data, const size_t len)
{
    if (!s_initialized || !s_online.load(std::memory_order_acquire) ||
        handle < 0 || handle >= kMaxSockets || data == nullptr || len == 0u) {
        return -1;
    }
    ensureLocks();
    if (xSemaphoreTake(s_req_lock, pdMS_TO_TICKS(250)) != pdTRUE) {
        return -1;
    }
    s_req.type = ReqType::Send;
    s_req.sock_id = handle;
    s_req.tx_data = static_cast<const uint8_t *>(data);
    s_req.tx_len = len;
    s_req.result = -1;
    s_req.ok = false;

    const bool done = submitReq(2500u);
    const int sent = (done && s_req.ok) ? s_req.result : -1;
    xSemaphoreGive(s_req_lock);
    return sent;
}

extern "C" int CELLULAR_4G_SocketRecv(const int handle, void *buf, const size_t max_len)
{
    if (!s_initialized || handle < 0 || handle >= kMaxSockets || buf == nullptr || max_len == 0u) {
        return -1;
    }
    lockSocks();
    Ml307Socket &sock = s_sockets[handle];
    if (!sock.allocated) {
        unlockSocks();
        return -1;
    }
    if (!sock.is_tcp) {
        if (sock.udp_count == 0u) {
            const bool closed = !sock.open && sock.remote_closed;
            unlockSocks();
            return closed ? -1 : 0;
        }
        const UdpPkt &pkt = sock.udp_q[sock.udp_head];
        const size_t copy = (pkt.len <= max_len) ? pkt.len : max_len;
        memcpy(buf, pkt.data, copy);
        sock.udp_head = static_cast<uint8_t>((sock.udp_head + 1u) % kUdpQueueCap);
        --sock.udp_count;
        unlockSocks();
        return static_cast<int>(copy);
    }

    if (sock.tcp_count == 0u) {
        const bool closed = !sock.open && sock.remote_closed;
        unlockSocks();
        return closed ? -1 : 0;
    }
    const size_t take = (sock.tcp_count <= max_len) ? sock.tcp_count : max_len;
    auto *dst = static_cast<uint8_t *>(buf);
    for (size_t i = 0u; i < take; ++i) {
        dst[i] = sock.tcp_buf[sock.tcp_head];
        sock.tcp_head = static_cast<uint16_t>((sock.tcp_head + 1u) % kTcpBufCap);
    }
    sock.tcp_count = static_cast<uint16_t>(sock.tcp_count - take);
    unlockSocks();
    return static_cast<int>(take);
}

extern "C" bool CELLULAR_4G_SocketIsOpen(const int handle)
{
    if (!s_initialized || handle < 0 || handle >= kMaxSockets) return false;
    lockSocks();
    const bool open = s_sockets[handle].allocated && s_sockets[handle].open;
    unlockSocks();
    return open;
}

extern "C" void CELLULAR_4G_SocketClose(const int handle)
{
    if (!s_initialized || handle < 0 || handle >= kMaxSockets) return;
    ensureLocks();
    if (xSemaphoreTake(s_req_lock, pdMS_TO_TICKS(1500)) != pdTRUE) {
        lockSocks();
        s_sockets[handle].allocated = false;
        s_sockets[handle].open = false;
        unlockSocks();
        return;
    }
    s_req.type = ReqType::Close;
    s_req.sock_id = handle;
    (void)submitReq(1500u);
    xSemaphoreGive(s_req_lock);
}

#else // !NRL_HAS_ML307_UART_4G

extern "C" bool CELLULAR_4G_Init(void) { return true; }
extern "C" bool CELLULAR_4G_IsSupported(void) { return false; }
extern "C" bool CELLULAR_4G_IsConnected(void) { return false; }
extern "C" bool CELLULAR_4G_KeepApOnCellular(void) { return false; }
extern "C" uint32_t CELLULAR_4G_Ip(void) { return 0u; }
extern "C" bool CELLULAR_4G_ShouldUseForTraffic(void) { return false; }

extern "C" void CELLULAR_4G_GetConfig(Cellular4gConfig *out)
{
    if (out != nullptr) memset(out, 0, sizeof(*out));
}

extern "C" bool CELLULAR_4G_SetConfig(const Cellular4gConfig *, bool)
{
    return false;
}

extern "C" void CELLULAR_4G_GetStatus(Cellular4gStatus *out)
{
    if (out != nullptr) memset(out, 0, sizeof(*out));
}

extern "C" void CELLULAR_4G_Reconnect(void) {}
extern "C" bool CELLULAR_4G_ExecAt(const char *, char *resp, const size_t resp_size, uint32_t)
{
    if (resp != nullptr && resp_size > 0u) resp[0] = '\0';
    return false;
}

extern "C" int CELLULAR_4G_SocketOpen(bool, const char *, uint16_t, uint32_t) { return -1; }
extern "C" int CELLULAR_4G_SocketSend(int, const void *, size_t) { return -1; }
extern "C" int CELLULAR_4G_SocketRecv(int, void *, size_t) { return -1; }
extern "C" bool CELLULAR_4G_SocketIsOpen(int) { return false; }
extern "C" void CELLULAR_4G_SocketClose(int) {}

#endif
