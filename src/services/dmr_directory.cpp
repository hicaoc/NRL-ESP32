#include "services/dmr_directory.h"

#include "lib/nrl_net_compat.h"
#include "lib/nrl_psram.h"
#include "services/config_notify.h"
#include "services/server_list_store.h"

#include <esp_crt_bundle.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_memory_utils.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

namespace {

constexpr const char *TAG = "DMR_DIR";
constexpr const char *kDbPath = "/serverfs/dmr_ids.bin";
constexpr const char *kDbTmpPath = "/serverfs/dmr_ids.tmp";
constexpr const char *kCachePath = "/serverfs/dmr_cache.bin";
constexpr const char *kCsvUrl = "https://radioid.net/static/user.csv";

constexpr uint32_t kDbMagic = 0x31524944u;    // 'DIR1'
constexpr uint32_t kCacheMagic = 0x31435244u; // 'DRC1'
constexpr uint32_t kDbVersion = 1u;

constexpr size_t kLruCapacity = 512u;
constexpr size_t kMissCapacity = 64u;
constexpr size_t kApiQueueCap = 8u;
constexpr size_t kMaxCnEntries = 26000u;
constexpr size_t kMaxAsiaEntries = 38000u;

struct __attribute__((packed)) DmrDirHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t scope;
    uint32_t count;
};

struct __attribute__((packed)) DmrDirEntry {
    uint32_t id;
    char callsign[8]; // ASCII uppercase, NUL-padded if < 8
};

struct __attribute__((packed)) DmrCacheHeader {
    uint32_t magic;
    uint32_t count;
};

// All persistent cache memory lives in PSRAM (512 * 12 = 6 KB; 0 B internal DRAM).
NRL_PSRAM_BSS DmrDirEntry s_lru[kLruCapacity];
size_t s_lru_count = 0u;
bool s_cache_dirty = false;
uint32_t s_cache_dirty_hits = 0u;
uint32_t s_last_cache_dirty_ms = 0u;
uint32_t s_last_cache_save_ms = 0u;

constexpr uint32_t kCacheSaveIdleMs = 15000u;     // wait 15 s after last new hit
constexpr uint32_t kCacheSaveIntervalMs = 300000u; // or at most every 5 min
constexpr uint32_t kCacheSaveBatchHits = 16u;

inline uint32_t nowMsDir()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
}

uint32_t s_miss_ids[kMissCapacity] = {};
size_t s_miss_head = 0u;

uint32_t s_api_queue[kApiQueueCap] = {};
size_t s_api_q_head = 0u;
size_t s_api_q_tail = 0u;

SemaphoreHandle_t s_lock = nullptr;
StaticSemaphore_t s_lock_buf;
SemaphoreHandle_t s_api_wake = nullptr;
StaticSemaphore_t s_api_wake_buf;
TaskHandle_t s_api_task = nullptr;
bool s_inited = false;

uint32_t s_db_count = 0u;
uint8_t s_db_scope = DMR_DIR_SCOPE_CN_HK_TW;

std::atomic<bool> s_updating{false};
std::atomic<uint32_t> s_progress_kb{0u};
std::atomic<uint32_t> s_matched_count{0u};
char s_status_text[48] = "READY";

void ensureLock()
{
    if (s_lock == nullptr) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
    if (s_api_wake == nullptr) {
        s_api_wake = xSemaphoreCreateBinaryStatic(&s_api_wake_buf);
    }
}

inline bool currentStackIsInternal()
{
    volatile int probe = 0;
    return esp_ptr_internal(const_cast<int *>(&probe));
}

void lockDir()
{
    ensureLock();
    if (s_lock != nullptr) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void unlockDir()
{
    if (s_lock != nullptr) {
        xSemaphoreGive(s_lock);
    }
}

bool ensureFs()
{
    return SERVER_LIST_STORE_Ready() || SERVER_LIST_STORE_Init();
}

void copyEntryCallsign(const DmrDirEntry &e, char *out, const size_t out_size)
{
    if (out == nullptr || out_size == 0u) return;
    size_t n = 0u;
    while (n < sizeof(e.callsign) && n + 1u < out_size && e.callsign[n] != '\0') {
        out[n] = e.callsign[n];
        ++n;
    }
    out[n] = '\0';
}

bool matchesScope(const uint32_t id, const DmrDirScope scope)
{
    if (scope == DMR_DIR_SCOPE_ASIA) {
        return id >= 4000000u && id < 5000000u;
    }
    // DMR_DIR_SCOPE_CN_HK_TW: China (460, 461), HK (454), Macau (455), Taiwan (466)
    const uint32_t mcc = id / 10000u;
    return mcc == 460u || mcc == 461u || mcc == 454u || mcc == 455u || mcc == 466u;
}

void loadDbHeaderLocked()
{
    s_db_count = 0u;
    if (!ensureFs()) return;
    FILE *fp = fopen(kDbPath, "rb");
    if (fp == nullptr) return;
    DmrDirHeader hdr = {};
    if (fread(&hdr, 1u, sizeof(hdr), fp) == sizeof(hdr) &&
        hdr.magic == kDbMagic && hdr.version == kDbVersion && hdr.count <= 100000u) {
        s_db_count = hdr.count;
        s_db_scope = static_cast<uint8_t>(hdr.scope);
    }
    fclose(fp);
}

void loadCacheLocked()
{
    s_lru_count = 0u;
    if (!ensureFs()) return;
    FILE *fp = fopen(kCachePath, "rb");
    if (fp == nullptr) return;
    DmrCacheHeader hdr = {};
    if (fread(&hdr, 1u, sizeof(hdr), fp) == sizeof(hdr) &&
        hdr.magic == kCacheMagic && hdr.count <= kLruCapacity) {
        const size_t n = fread(s_lru, sizeof(DmrDirEntry), hdr.count, fp);
        s_lru_count = n;
    }
    fclose(fp);
}

void saveCacheLocked()
{
    if (!s_cache_dirty || !ensureFs()) return;
    FILE *fp = fopen(kCachePath, "wb");
    if (fp == nullptr) return;
    DmrCacheHeader hdr = {kCacheMagic, static_cast<uint32_t>(s_lru_count)};
    (void)fwrite(&hdr, 1u, sizeof(hdr), fp);
    // Stage writes through internal DRAM so LittleFS never reads PSRAM while
    // SPI Flash writes disable the MSPI cache.
    DmrDirEntry stage[32];
    size_t written = 0u;
    while (written < s_lru_count) {
        const size_t chunk = (s_lru_count - written > 32u) ? 32u : (s_lru_count - written);
        memcpy(stage, &s_lru[written], chunk * sizeof(DmrDirEntry));
        (void)fwrite(stage, sizeof(DmrDirEntry), chunk, fp);
        written += chunk;
    }
    fclose(fp);
    s_cache_dirty = false;
    s_cache_dirty_hits = 0u;
    s_last_cache_save_ms = nowMsDir();
}

bool lruLookupLocked(const uint32_t id, char *out, const size_t out_size)
{
    for (size_t i = 0u; i < s_lru_count; ++i) {
        if (s_lru[i].id == id) {
            copyEntryCallsign(s_lru[i], out, out_size);
            // Move hit to index 0 (most recently used)
            if (i > 0u) {
                const DmrDirEntry hit = s_lru[i];
                memmove(&s_lru[1], &s_lru[0], i * sizeof(DmrDirEntry));
                s_lru[0] = hit;
            }
            return true;
        }
    }
    return false;
}

void lruInsertLocked(const uint32_t id, const char *callsign)
{
    if (id == 0u || callsign == nullptr || callsign[0] == '\0') return;
    DmrDirEntry entry = {};
    entry.id = id;
    size_t pos = 0u;
    for (size_t i = 0u; callsign[i] != '\0' && pos < sizeof(entry.callsign); ++i) {
        const unsigned char ch = static_cast<unsigned char>(callsign[i]);
        if (isalnum(ch) || ch == '-' || ch == '/') {
            entry.callsign[pos++] = static_cast<char>(toupper(ch));
        }
    }
    if (pos == 0u) return;

    // Remove existing entry for same ID if present
    for (size_t i = 0u; i < s_lru_count; ++i) {
        if (s_lru[i].id == id) {
            if (i > 0u) {
                memmove(&s_lru[1], &s_lru[0], i * sizeof(DmrDirEntry));
            }
            s_lru[0] = entry;
            s_cache_dirty = true;
            return;
        }
    }
    const size_t shift = (s_lru_count < kLruCapacity) ? s_lru_count : (kLruCapacity - 1u);
    if (shift > 0u) {
        memmove(&s_lru[1], &s_lru[0], shift * sizeof(DmrDirEntry));
    }
    s_lru[0] = entry;
    if (s_lru_count < kLruCapacity) {
        ++s_lru_count;
    }
    s_cache_dirty = true;
}

// Pure LittleFS O(log N) binary search: 0 permanent RAM, ~15 seeks (< 1 ms).
// Guarded so it can never be executed from a PSRAM-stack task (SPI Flash cache safety).
bool fileLookupLocked(const uint32_t id, char *out, const size_t out_size)
{
    if (s_db_count == 0u || !currentStackIsInternal() || !ensureFs()) return false;
    FILE *fp = fopen(kDbPath, "rb");
    if (fp == nullptr) return false;

    uint32_t lo = 0u;
    uint32_t hi = s_db_count;
    bool found = false;
    DmrDirEntry cur = {};
    while (lo < hi) {
        const uint32_t mid = lo + ((hi - lo) >> 1);
        const long offset = static_cast<long>(sizeof(DmrDirHeader) +
                                              static_cast<size_t>(mid) * sizeof(DmrDirEntry));
        if (fseek(fp, offset, SEEK_SET) != 0 ||
            fread(&cur, 1u, sizeof(cur), fp) != sizeof(cur)) {
            break;
        }
        if (cur.id == id) {
            copyEntryCallsign(cur, out, out_size);
            found = true;
            break;
        }
        if (cur.id < id) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    fclose(fp);
    return found;
}

bool inMissCacheLocked(const uint32_t id)
{
    for (size_t i = 0u; i < kMissCapacity; ++i) {
        if (s_miss_ids[i] == id) return true;
    }
    return false;
}

void addMissCacheLocked(const uint32_t id)
{
    s_miss_ids[s_miss_head] = id;
    s_miss_head = (s_miss_head + 1u) % kMissCapacity;
}

// Extract "callsign":"..." from RadioID JSON without heap-heavy cJSON tree.
bool extractJsonCallsign(const char *json, char *out, const size_t out_size)
{
    if (json == nullptr || out == nullptr || out_size < 2u) return false;
    const char *key = strstr(json, "\"callsign\"");
    if (key == nullptr) return false;
    const char *colon = strchr(key + 10, ':');
    if (colon == nullptr) return false;
    const char *p = colon + 1;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '"') return false;
    ++p;
    size_t n = 0u;
    while (*p != '\0' && *p != '"' && n + 1u < out_size) {
        out[n++] = static_cast<char>(toupper(static_cast<unsigned char>(*p++)));
    }
    out[n] = '\0';
    return n >= 3u;
}

bool fetchCallsignOnline(const uint32_t dmr_id, char *out, const size_t out_size)
{
    char url[80];
    snprintf(url, sizeof(url), "https://radioid.net/api/dmr/user/?id=%lu",
             static_cast<unsigned long>(dmr_id));

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.timeout_ms = 4000;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.buffer_size = 1024;
    cfg.buffer_size_tx = 512;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) return false;

    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        (void)esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            char body[768] = {};
            int total = 0;
            while (total < static_cast<int>(sizeof(body) - 1u)) {
                const int r = esp_http_client_read(client, body + total,
                                                   static_cast<int>(sizeof(body) - 1u) - total);
                if (r <= 0) break;
                total += r;
            }
            body[total] = '\0';
            ok = extractJsonCallsign(body, out, out_size);
        }
        (void)esp_http_client_close(client);
    }
    esp_http_client_cleanup(client);
    return ok;
}

void apiLookupWorker(void *)
{
    for (;;) {
        uint32_t next_id = 0u;
        lockDir();
        if (s_api_q_tail != s_api_q_head) {
            next_id = s_api_queue[s_api_q_tail];
            s_api_q_tail = (s_api_q_tail + 1u) % kApiQueueCap;
        }
        unlockDir();

        if (next_id == 0u) {
            // Flush dirty PSRAM LRU cache to LittleFS in batches once idle,
            // avoiding Flash erase/write stalls on every individual API hit.
            bool should_flush = false;
            const uint32_t now = nowMsDir();
            lockDir();
            if (s_cache_dirty && !s_updating.load(std::memory_order_relaxed)) {
                const uint32_t idle_ms = now - s_last_cache_dirty_ms;
                const uint32_t since_save_ms = now - s_last_cache_save_ms;
                if (idle_ms >= kCacheSaveIdleMs &&
                    (s_cache_dirty_hits >= kCacheSaveBatchHits ||
                     s_last_cache_save_ms == 0u ||
                     since_save_ms >= kCacheSaveIntervalMs)) {
                    should_flush = true;
                }
            }
            if (should_flush) {
                saveCacheLocked();
            }
            unlockDir();
            if (should_flush) {
                ESP_LOGI(TAG, "saved DMR LRU cache (%u entries)",
                         static_cast<unsigned>(s_lru_count));
            }
            if (s_api_wake != nullptr) {
                (void)xSemaphoreTake(s_api_wake, pdMS_TO_TICKS(1000));
            } else {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            continue;
        }

        // Step 1: fast local LittleFS binary search (< 1 ms, safe on internal-DRAM stack).
        char cs[12] = {};
        bool local_hit = false;
        lockDir();
        if (lruLookupLocked(next_id, cs, sizeof(cs))) {
            local_hit = true;
        } else if (fileLookupLocked(next_id, cs, sizeof(cs))) {
            const bool was_dirty = s_cache_dirty;
            lruInsertLocked(next_id, cs);
            s_cache_dirty = was_dirty;
            local_hit = true;
        }
        unlockDir();
        if (local_hit) {
            CONFIG_NOTIFY_Bump();
            continue;
        }

        // Step 2: online RadioID single-ID fallback when not in local regional DB.
        if (!nrlNetworkConnected() || s_updating.load(std::memory_order_relaxed)) {
            continue;
        }
        if (fetchCallsignOnline(next_id, cs, sizeof(cs))) {
            lockDir();
            lruInsertLocked(next_id, cs);
            ++s_cache_dirty_hits;
            s_last_cache_dirty_ms = nowMsDir();
            unlockDir();
            ESP_LOGI(TAG, "API hit: %lu -> %s", static_cast<unsigned long>(next_id), cs);
            CONFIG_NOTIFY_Bump();
        } else {
            ESP_LOGD(TAG, "API miss: %lu", static_cast<unsigned long>(next_id));
        }
    }
}

void ensureApiWorkerLocked()
{
    if (s_api_task != nullptr) return;
    // Internal DRAM stack is required because apiLookupWorker accesses LittleFS Flash.
    (void)xTaskCreate(apiLookupWorker, "dmr_id_api", 6144u, nullptr, 3, &s_api_task);
}

void enqueueApiLookupLocked(const uint32_t id)
{
    if (id < 1000000u || id > 9999999u) return;
    if (inMissCacheLocked(id)) return;
    addMissCacheLocked(id);
    const size_t next_head = (s_api_q_head + 1u) % kApiQueueCap;
    if (next_head == s_api_q_tail) return; // queue full
    s_api_queue[s_api_q_head] = id;
    s_api_q_head = next_head;
    ensureApiWorkerLocked();
    if (s_api_wake != nullptr) {
        (void)xSemaphoreGive(s_api_wake);
    }
}

int compareEntryById(const void *a, const void *b)
{
    const uint32_t ia = static_cast<const DmrDirEntry *>(a)->id;
    const uint32_t ib = static_cast<const DmrDirEntry *>(b)->id;
    return (ia < ib) ? -1 : (ia > ib) ? 1 : 0;
}

void parseCsvLine(const char *line, const DmrDirScope scope,
                  DmrDirEntry *arr, size_t *count, const size_t max_entries)
{
    if (line == nullptr || *count >= max_entries) return;
    const char *p = line;
    if (!isdigit(static_cast<unsigned char>(*p))) return;

    uint32_t id = 0u;
    while (isdigit(static_cast<unsigned char>(*p))) {
        id = id * 10u + static_cast<uint32_t>(*p - '0');
        ++p;
    }
    if (*p != ',' || !matchesScope(id, scope)) return;
    ++p;

    DmrDirEntry e = {};
    e.id = id;
    size_t len = 0u;
    while (*p != '\0' && *p != ',' && *p != '\r' && *p != '\n' && len < sizeof(e.callsign)) {
        const unsigned char ch = static_cast<unsigned char>(*p++);
        if (isalnum(ch) || ch == '-' || ch == '/') {
            e.callsign[len++] = static_cast<char>(toupper(ch));
        }
    }
    if (len < 3u) return;
    arr[(*count)++] = e;
}

struct SyncTaskArg {
    DmrDirScope scope;
};

void syncWorkerTask(void *arg)
{
    const DmrDirScope scope = static_cast<SyncTaskArg *>(arg)->scope;
    free(arg);

    const size_t max_entries = (scope == DMR_DIR_SCOPE_ASIA) ? kMaxAsiaEntries : kMaxCnEntries;
    DmrDirEntry *entries = static_cast<DmrDirEntry *>(
        heap_caps_malloc(max_entries * sizeof(DmrDirEntry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    char *rx_buf = static_cast<char *>(
        heap_caps_malloc(4096u, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));

    bool ok = false;
    size_t matched = 0u;
    char err_msg[48] = "OK";

    if (entries == nullptr || rx_buf == nullptr) {
        snprintf(err_msg, sizeof(err_msg), "PSRAM_OOM");
    } else if (!ensureFs()) {
        snprintf(err_msg, sizeof(err_msg), "FS_UNAVAILABLE");
    } else {
        esp_http_client_config_t cfg = {};
        cfg.url = kCsvUrl;
        cfg.timeout_ms = 20000;
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
        cfg.buffer_size = 4096;
        cfg.buffer_size_tx = 512;

        esp_http_client_handle_t client = esp_http_client_init(&cfg);
        if (client == nullptr) {
            snprintf(err_msg, sizeof(err_msg), "HTTP_INIT_FAIL");
        } else {
            ESP_LOGI(TAG, "streaming %s (scope=%u, cap=%u)",
                     kCsvUrl, static_cast<unsigned>(scope), static_cast<unsigned>(max_entries));
            if (esp_http_client_open(client, 0) == ESP_OK) {
                (void)esp_http_client_fetch_headers(client);
                const int status = esp_http_client_get_status_code(client);
                if (status == 200) {
                    char line_buf[256];
                    size_t line_len = 0u;
                    uint64_t total_bytes = 0u;
                    uint32_t chunks_since_yield = 0u;
                    bool read_err = false;
                    for (;;) {
                        const int r = esp_http_client_read(client, rx_buf, 4096);
                        if (r < 0) {
                            read_err = true;
                            break;
                        }
                        if (r == 0) {
                            if (esp_http_client_is_complete_data_received(client)) {
                                break;
                            }
                            read_err = true;
                            break;
                        }
                        total_bytes += static_cast<uint64_t>(r);
                        s_progress_kb.store(static_cast<uint32_t>(total_bytes / 1024ULL),
                                            std::memory_order_relaxed);
                        for (int i = 0; i < r; ++i) {
                            const char c = rx_buf[i];
                            if (c == '\n') {
                                line_buf[line_len] = '\0';
                                parseCsvLine(line_buf, scope, entries, &matched, max_entries);
                                line_len = 0u;
                            } else if (c != '\r' && line_len + 1u < sizeof(line_buf)) {
                                line_buf[line_len++] = c;
                            }
                        }
                        s_matched_count.store(static_cast<uint32_t>(matched),
                                              std::memory_order_relaxed);
                        if (++chunks_since_yield >= 4u) {
                            chunks_since_yield = 0u;
                            vTaskDelay(1);
                        }
                    }
                    if (line_len > 0u) {
                        line_buf[line_len] = '\0';
                        parseCsvLine(line_buf, scope, entries, &matched, max_entries);
                    }
                    if (!read_err && matched > 0u) {
                        qsort(entries, matched, sizeof(DmrDirEntry), compareEntryById);
                        vTaskDelay(1);
                        // Deduplicate sorted entries in-place
                        size_t uniq = 0u;
                        for (size_t i = 0u; i < matched; ++i) {
                            if (uniq == 0u || entries[i].id != entries[uniq - 1u].id) {
                                entries[uniq++] = entries[i];
                            }
                        }
                        matched = uniq;

                        FILE *fp = fopen(kDbTmpPath, "wb");
                        if (fp != nullptr) {
                            DmrDirHeader hdr = {
                                kDbMagic,
                                kDbVersion,
                                static_cast<uint32_t>(scope),
                                static_cast<uint32_t>(matched),
                            };
                            bool w_ok = fwrite(&hdr, 1u, sizeof(hdr), fp) == sizeof(hdr);
                            // Stage writes through a small internal-DRAM buffer and yield
                            // periodically so Flash erases never starve WDT or audio.
                            DmrDirEntry stage[64];
                            size_t written = 0u;
                            while (w_ok && written < matched) {
                                const size_t batch = (matched - written) < 64u ? (matched - written) : 64u;
                                memcpy(stage, &entries[written], batch * sizeof(DmrDirEntry));
                                if (fwrite(stage, sizeof(DmrDirEntry), batch, fp) != batch) {
                                    w_ok = false;
                                    break;
                                }
                                written += batch;
                                if ((written & 511u) == 0u) {
                                    vTaskDelay(1);
                                }
                            }
                            fclose(fp);
                            if (w_ok) {
                                lockDir();
                                (void)unlink(kDbPath);
                                ok = (rename(kDbTmpPath, kDbPath) == 0);
                                if (ok) {
                                    s_db_count = static_cast<uint32_t>(matched);
                                    s_db_scope = static_cast<uint8_t>(scope);
                                    memset(s_miss_ids, 0, sizeof(s_miss_ids));
                                } else {
                                    (void)unlink(kDbTmpPath);
                                }
                                unlockDir();
                                if (!ok) snprintf(err_msg, sizeof(err_msg), "FS_RENAME_FAIL");
                            } else {
                                (void)unlink(kDbTmpPath);
                                snprintf(err_msg, sizeof(err_msg), "FS_FULL");
                            }
                        } else {
                            snprintf(err_msg, sizeof(err_msg), "FS_OPEN_FAIL");
                        }
                    } else if (read_err) {
                        snprintf(err_msg, sizeof(err_msg), "STREAM_INTERRUPTED");
                    } else {
                        snprintf(err_msg, sizeof(err_msg), "NO_MATCHES");
                    }
                } else {
                    snprintf(err_msg, sizeof(err_msg), "HTTP_%d", status);
                }
                (void)esp_http_client_close(client);
            } else {
                snprintf(err_msg, sizeof(err_msg), "CONNECT_FAIL");
            }
            esp_http_client_cleanup(client);
        }
    }

    heap_caps_free(rx_buf);
    heap_caps_free(entries);

    lockDir();
    if (ok) {
        snprintf(s_status_text, sizeof(s_status_text), "OK (%lu)",
                 static_cast<unsigned long>(matched));
        ESP_LOGI(TAG, "sync complete: %lu entries (%lu KB)",
                 static_cast<unsigned long>(matched),
                 static_cast<unsigned long>((sizeof(DmrDirHeader) + matched * sizeof(DmrDirEntry)) / 1024u));
    } else {
        snprintf(s_status_text, sizeof(s_status_text), "ERR:%s", err_msg);
        ESP_LOGW(TAG, "sync failed: %s", err_msg);
    }
    unlockDir();

    s_updating.store(false, std::memory_order_release);
    CONFIG_NOTIFY_Bump();
    vTaskDelete(nullptr);
}

} // namespace

extern "C" void DMR_Dir_Init(void)
{
    lockDir();
    if (!s_inited) {
        s_inited = true;
        loadDbHeaderLocked();
        loadCacheLocked();
        ESP_LOGI(TAG, "init ok (db=%lu scope=%u cache=%u)",
                 static_cast<unsigned long>(s_db_count),
                 static_cast<unsigned>(s_db_scope),
                 static_cast<unsigned>(s_lru_count));
    }
    unlockDir();
}

extern "C" bool DMR_Dir_Lookup(const uint32_t dmr_id, char *out_callsign, const size_t out_size)
{
    if (out_callsign != nullptr && out_size > 0u) {
        out_callsign[0] = '\0';
    }
    if (dmr_id == 0u || out_callsign == nullptr || out_size < 2u) {
        return false;
    }
    // Never touch LittleFS/Flash from this function: callers like dmrTask run on
    // PSRAM stacks where SPI Flash cache disabling would trigger an assertion.
    lockDir();
    if (lruLookupLocked(dmr_id, out_callsign, out_size)) {
        unlockDir();
        return true;
    }
    enqueueApiLookupLocked(dmr_id);
    unlockDir();
    return false;
}

extern "C" bool DMR_Dir_LookupSync(const uint32_t dmr_id, char *out_callsign, const size_t out_size)
{
    if (out_callsign != nullptr && out_size > 0u) {
        out_callsign[0] = '\0';
    }
    if (dmr_id == 0u || out_callsign == nullptr || out_size < 2u) {
        return false;
    }
    if (!s_inited && currentStackIsInternal()) {
        DMR_Dir_Init();
    }

    lockDir();
    if (lruLookupLocked(dmr_id, out_callsign, out_size)) {
        unlockDir();
        return true;
    }
    if (fileLookupLocked(dmr_id, out_callsign, out_size)) {
        const bool was_dirty = s_cache_dirty;
        lruInsertLocked(dmr_id, out_callsign);
        s_cache_dirty = was_dirty;
        unlockDir();
        return true;
    }
    enqueueApiLookupLocked(dmr_id);
    unlockDir();
    return false;
}

extern "C" bool DMR_Dir_StartUpdate(const DmrDirScope scope)
{
    if (!nrlNetworkConnected()) {
        return false;
    }
    if (s_updating.exchange(true, std::memory_order_acq_rel)) {
        return false; // already running
    }
    s_progress_kb.store(0u, std::memory_order_relaxed);
    s_matched_count.store(0u, std::memory_order_relaxed);
    lockDir();
    snprintf(s_status_text, sizeof(s_status_text), "DOWNLOADING");
    unlockDir();

    SyncTaskArg *arg = static_cast<SyncTaskArg *>(malloc(sizeof(SyncTaskArg)));
    if (arg == nullptr) {
        s_updating.store(false, std::memory_order_release);
        return false;
    }
    arg->scope = scope;
    // Internal DRAM stack is required because syncWorkerTask writes to LittleFS Flash.
    if (xTaskCreate(syncWorkerTask, "dmr_dir_sync", 8192u, arg, 2, nullptr) != pdPASS) {
        free(arg);
        s_updating.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

extern "C" void DMR_Dir_GetStatus(DmrDirStatus *out)
{
    if (out == nullptr) return;
    if (!s_inited) {
        DMR_Dir_Init();
    }
    memset(out, 0, sizeof(*out));
    lockDir();
    out->db_count = s_db_count;
    out->db_scope = s_db_scope;
    out->cache_count = static_cast<uint32_t>(s_lru_count);
    snprintf(out->status_text, sizeof(out->status_text), "%s", s_status_text);
    unlockDir();
    out->updating = s_updating.load(std::memory_order_relaxed);
    out->progress_kb = s_progress_kb.load(std::memory_order_relaxed);
    out->matched_count = s_matched_count.load(std::memory_order_relaxed);
}

extern "C" void DMR_Dir_Clear(void)
{
    lockDir();
    s_db_count = 0u;
    s_lru_count = 0u;
    s_cache_dirty = false;
    memset(s_miss_ids, 0, sizeof(s_miss_ids));
    if (ensureFs()) {
        (void)unlink(kDbPath);
        (void)unlink(kDbTmpPath);
        (void)unlink(kCachePath);
    }
    snprintf(s_status_text, sizeof(s_status_text), "CLEARED");
    unlockDir();
}
