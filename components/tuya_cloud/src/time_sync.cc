#include "tuya_cloud/time_sync.h"

#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_netif_sntp.h>
#include <esp_timer.h>

#include <sys/time.h>

#include <cstdio>
#include <cstring>

#include "sdkconfig.h"

static const char* TAG = "TimeSync";

namespace tuya_cloud {

namespace {

// 2024-01-01T00:00:00Z — anything earlier is the unsynced boot epoch.
constexpr int64_t kMinValidEpochMs = 1704067200000LL;

// One short SNTP attempt per server: a single lost UDP packet must not burn
// the whole budget (lwIP sends exactly one request per start).
constexpr uint32_t kPerServerWaitMs = 5000;

const char* const kServers[] = {
    CONFIG_TUYA_NTP_SERVER,
    "time.google.com",
    "time.cloudflare.com",
    "vn.pool.ntp.org",
};
constexpr size_t kServerCount = sizeof(kServers) / sizeof(kServers[0]);

// Plain HTTP on purpose: TLS is pointless for a Date header and must not
// depend on the clock we are trying to set.
constexpr const char* kHttpDateUrl = "http://connectivitycheck.gstatic.com/generate_204";

// Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant).
int64_t DaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

// RFC 7231 IMF-fixdate: "Sun, 06 Nov 1994 08:49:37 GMT".
bool ParseHttpDate(const char* s, int64_t* epoch_s) {
    static const char* const kMonths[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char wday[4] = {}, mon[4] = {};
    int day = 0, year = 0, hh = 0, mm = 0, ss = 0;
    if (std::sscanf(s, "%3s %d %3s %d %d:%d:%d", wday, &day, mon, &year, &hh, &mm, &ss) != 7) {
        return false;
    }
    unsigned month = 0;
    for (unsigned i = 0; i < 12; ++i) {
        if (std::strcmp(mon, kMonths[i]) == 0) {
            month = i + 1;
            break;
        }
    }
    if (month == 0 || day < 1 || day > 31 || year < 2024 || hh > 23 || mm > 59 || ss > 60) {
        return false;
    }
    *epoch_s = DaysFromCivil(year, month, static_cast<unsigned>(day)) * 86400 + hh * 3600 +
               mm * 60 + ss;
    return true;
}

struct DateCapture {
    char value[40] = {};
};

esp_err_t OnHttpEvent(esp_http_client_event_t* evt) {
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key != nullptr &&
        evt->header_value != nullptr && strcasecmp(evt->header_key, "Date") == 0) {
        auto* cap = static_cast<DateCapture*>(evt->user_data);
        strlcpy(cap->value, evt->header_value, sizeof(cap->value));
    }
    return ESP_OK;
}

}  // namespace

int64_t TimeSync::NowMs() {
    struct timeval tv = {};
    gettimeofday(&tv, nullptr);
    return static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

bool TimeSync::ClockValid() {
    return NowMs() >= kMinValidEpochMs;
}

bool TimeSync::SyncBlocking(uint32_t timeout_ms) {
    if (timeout_ms == 0) {
        // A zero timeout would fall through the semaphore take immediately.
        ESP_LOGW(TAG, "SyncBlocking with timeout 0 ms");
        return false;
    }

    const int64_t start_us = esp_timer_get_time();
    const int64_t budget_us = static_cast<int64_t>(timeout_ms) * 1000;
    // Rotates across calls too, so retries do not always start on the same server.
    static size_t next_server = 0;

    while (esp_timer_get_time() - start_us < budget_us) {
        const char* server = kServers[next_server % kServerCount];
        next_server++;

        // Fresh client per attempt: re-resolves DNS and sends a new request now.
        // After a success it stays initialized and lwIP keeps re-polling hourly.
        esp_netif_sntp_deinit();
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(server);
        esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK) {
            // esp_netif (tcpip) not up yet, or allocation failure.
            ESP_LOGE(TAG, "esp_netif_sntp_init(%s) failed: 0x%x (is the network up?)", server,
                     err);
            return false;
        }

        const int64_t left_ms = (budget_us - (esp_timer_get_time() - start_us)) / 1000;
        const uint32_t wait_ms =
            left_ms < kPerServerWaitMs ? static_cast<uint32_t>(left_ms > 0 ? left_ms : 1)
                                       : kPerServerWaitMs;
        err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(wait_ms));
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "Time synced via %s: now=%lld ms", server,
                     static_cast<long long>(NowMs()));
            return true;
        }
        ESP_LOGW(TAG, "SNTP %s: no reply within %u ms (err=0x%x) — trying next server", server,
                 static_cast<unsigned>(wait_ms), err);
    }

    ESP_LOGE(TAG, "SNTP sync did not complete within %u ms on any server — trying HTTP Date",
             static_cast<unsigned>(timeout_ms));
    return SyncFromHttpDate();
}

bool TimeSync::SyncFromHttpDate() {
    DateCapture cap;
    esp_http_client_config_t cfg = {};
    cfg.url = kHttpDateUrl;
    cfg.method = HTTP_METHOD_HEAD;
    cfg.timeout_ms = 8000;
    cfg.event_handler = &OnHttpEvent;
    cfg.user_data = &cap;
    cfg.disable_auto_redirect = true;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (client == nullptr) {
        ESP_LOGE(TAG, "HTTP Date: client init failed");
        return false;
    }
    const esp_err_t err = esp_http_client_perform(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP Date: request failed: %s", esp_err_to_name(err));
        return false;
    }

    int64_t epoch_s = 0;
    if (cap.value[0] == '\0' || !ParseHttpDate(cap.value, &epoch_s)) {
        ESP_LOGE(TAG, "HTTP Date: missing/unparseable header '%s'", cap.value);
        return false;
    }
    struct timeval tv = {};
    tv.tv_sec = static_cast<time_t>(epoch_s);
    settimeofday(&tv, nullptr);
    ESP_LOGW(TAG, "Time set from HTTP Date (%s): now=%lld ms — SNTP keeps retrying hourly",
             cap.value, static_cast<long long>(NowMs()));
    return true;
}

}  // namespace tuya_cloud
