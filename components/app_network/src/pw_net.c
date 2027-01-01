// SPDX-License-Identifier: Apache-2.0
/* Wi-Fi station bring-up for Pixel Weather (Task 6). See include/app_network.h
 * for the contract and README.md for responsibilities/dependencies.
 *
 * Design notes:
 *  - Wi-Fi config storage is RAM-only: credentials live in app_settings'
 *    NVS (or Vibe shared keys, read-only); the driver must not keep its own
 *    persisted copy.
 *  - Connection state is a single bool updated from the event handlers
 *    (GOT_IP sets, STA_DISCONNECTED / LOST_IP clears) and read by the
 *    scheduler worker and the UI task; a bool needs no further locking.
 *  - SNTP starts on the first IP so the scheduler's day/night computation
 *    and snapshot timestamps use NTP time. Explicit public pool servers are
 *    configured because home routers frequently omit the DHCP option 42 NTP
 *    servers (round-8 device evidence: the device never synced and the clock
 *    ran on the snapshot fallback). esp_sntp_init() is idempotent. */
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>

#include "app_network.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "pw_net";

static bool s_initialized;
static atomic_bool s_connected;
/* The scheduler and setup worker share one station. Only one blocking
 * connection attempt may own it at a time. */
static atomic_flag s_connecting = ATOMIC_FLAG_INIT;
static bool s_sntp_started;

/* SNTP servers: the DHCP-provided option 42 list first, then public pools
 * (Google, then Cloudflare). Home routers frequently provide no NTP option,
 * which left the device clock unsynced for a whole feedback round (round-8:
 * time() ran on uptime and the clock showed the stale snapshot fallback). */
static const char *const s_sntp_servers[] = {
    "time.google.com",
    "time.cloudflare.com",
};

/* SNTP sync callback (esp_sntp_ctx): log the synced wall-clock epoch so the
 * device logs carry direct evidence of the clock state (round-8 diagnosis
 * had to infer it; never again). */
static void sntp_time_cb(struct timeval *tv)
{
    if (tv != NULL) {
        ESP_LOGI(TAG, "SNTP synced, epoch %lld", (long long)tv->tv_sec);
    }
}

/* SSID of the associated network (System page Wi-Fi row, round-5 fix).
 * Written on the connect request and on GOT_IP; cleared on disconnect.
 * Guarded by s_ssid_lock: readers may race the event-handler task. The
 * password copy in wifi_config_t is cleared right after set_config, so only
 * the SSID is ever retained here (header: RAM-only, never logged). */
static char s_ssid[PW_NET_SSID_MAX];
static portMUX_TYPE s_ssid_lock = portMUX_INITIALIZER_UNLOCKED;

/* Latest scan results (Task 7 Wi-Fi overlay). The scan-done callback fills
 * s_scan_*; pw_net_scan_copy() publishes them to the UI task under
 * s_scan_lock. s_scan_count == 0 means "no scan completed yet". */
#define PW_SCAN_CAP PW_NET_SCAN_MAX
static pw_net_scan_result_t s_scan[PW_SCAN_CAP];
static volatile size_t s_scan_count;
static bool s_scan_valid;
static uint32_t s_scan_gen; /* Bumped on every completed scan (see header). */
static portMUX_TYPE s_scan_lock = portMUX_INITIALIZER_UNLOCKED;

static void scan_done_handler(void *arg, esp_event_base_t base, int32_t event_id,
                              void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    if (event_id != WIFI_EVENT_SCAN_DONE) {
        return;
    }
    uint16_t number = 0;
    if (esp_wifi_scan_get_ap_num(&number) != ESP_OK || number == 0) {
        taskENTER_CRITICAL(&s_scan_lock);
        s_scan_valid = false;
        s_scan_gen++; /* A scan completed (zero usable networks). */
        taskEXIT_CRITICAL(&s_scan_lock);
        return;
    }
    /* wifi_ap_record_t is ~96 B; keep the batch on the static array instead
     * of the event-handler task stack. */
    static wifi_ap_record_t records[PW_SCAN_CAP];
    if (number > PW_SCAN_CAP) {
        number = PW_SCAN_CAP;
    }
    if (esp_wifi_scan_get_ap_records(&number, records) != ESP_OK) {
        taskENTER_CRITICAL(&s_scan_lock);
        s_scan_valid = false;
        s_scan_gen++; /* Scan completed but records could not be fetched. */
        taskEXIT_CRITICAL(&s_scan_lock);
        return;
    }
    /* Only the event loop owns the staging area. Publish a complete batch
     * under the same lock used by pw_net_scan_copy(). */
    static pw_net_scan_result_t staged[PW_SCAN_CAP];
    uint8_t n = 0;
    for (uint16_t i = 0; i < number; i++) {
        if (records[i].ssid[0] == '\0') { /* Hidden SSIDs are not listable. */
            continue;
        }
        if (strlen((const char *)records[i].ssid) >= PW_NET_SSID_MAX) {
            continue;
        }
        pw_net_scan_result_t *dst = &staged[n];
        strlcpy(dst->ssid, (const char *)records[i].ssid, sizeof(dst->ssid));
        dst->rssi = records[i].rssi;
        dst->authmode = records[i].authmode;
        n++;
    }
    /* Insertion-sort by descending RSSI (few entries; no alloc). */
    for (size_t i = 1; i < n; i++) {
        pw_net_scan_result_t key = staged[i];
        size_t j = i;
        while (j > 0 && staged[j - 1].rssi < key.rssi) {
            staged[j] = staged[j - 1];
            j--;
        }
        staged[j] = key;
    }
    taskENTER_CRITICAL(&s_scan_lock);
    memcpy(s_scan, staged, n * sizeof(*staged));
    s_scan_count = n;
    s_scan_valid = true;
    s_scan_gen++;
    taskEXIT_CRITICAL(&s_scan_lock);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        taskENTER_CRITICAL(&s_ssid_lock);
        s_ssid[0] = '\0';
        taskEXIT_CRITICAL(&s_ssid_lock);
        ESP_LOGI(TAG, "station disconnected");
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        taskENTER_CRITICAL(&s_scan_lock);
        s_scan_valid = false; /* Connection succeeded: cached scan is stale. */
        taskEXIT_CRITICAL(&s_scan_lock);
        if (!s_sntp_started) {
            s_sntp_started = true;
            for (size_t i = 0; i < sizeof(s_sntp_servers) / sizeof(s_sntp_servers[0]); i++) {
                (void)esp_sntp_setservername((int)i, s_sntp_servers[i]);
            }
            esp_sntp_set_time_sync_notification_cb(sntp_time_cb);
            (void)esp_sntp_init(); /* DHCP option 42 servers first, then the pool. */
        }
        ESP_LOGI(TAG, "station connected, SNTP started");
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_LOST_IP) {
        s_connected = false;
        ESP_LOGW(TAG, "station lost IP");
    }
}

esp_err_t pw_net_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err; /* Already initialized elsewhere: keep going. */
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    esp_netif_t *sta = esp_netif_create_default_wifi_sta();
    if (sta == NULL) {
        return ESP_FAIL;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL, NULL);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                                  wifi_event_handler, NULL, NULL);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(WIFI_EVENT,
                                                  WIFI_EVENT_SCAN_DONE,
                                                  scan_done_handler, NULL, NULL);
    }
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    /* Never persist credentials in the driver's own NVS storage. */
    err = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_initialized = true;
    return ESP_OK;
}

esp_err_t pw_net_connect(const char *ssid, const char *password)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) >= PW_NET_SSID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    wifi_config_t config = {0};
    size_t len = strlen(ssid);
    if (len > sizeof(config.sta.ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(config.sta.ssid, ssid, len);
    if (password != NULL && password[0] != '\0') {
        len = strlen(password);
        if (len >= sizeof(config.sta.password)) {
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(config.sta.password, password, len);
        /* Accept WPA/WPA2/WPA3 PSK networks; an empty password is open. */
        config.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
    }
    const esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &config);
    memset(&config, 0, sizeof(config));
    if (err != ESP_OK) {
        return err;
    }
    /* Remember the requested SSID for the System page row (display only). */
    taskENTER_CRITICAL(&s_ssid_lock);
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    taskEXIT_CRITICAL(&s_ssid_lock);
    return esp_wifi_connect();
}

bool pw_net_is_connected(void)
{
    return s_connected;
}

void pw_net_ssid_get(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    taskENTER_CRITICAL(&s_ssid_lock);
    strlcpy(out, s_ssid, cap);
    taskEXIT_CRITICAL(&s_ssid_lock);
}

static esp_err_t connect_and_wait(const char *ssid, const char *password)
{
    /* A previous IP must never be counted as success for new credentials. */
    if (s_connected) {
        const esp_err_t disconnect_err = esp_wifi_disconnect();
        if (disconnect_err != ESP_OK) {
            return disconnect_err;
        }
        const int64_t deadline = esp_timer_get_time() + 2000000;
        while (s_connected) {
            if (esp_timer_get_time() >= deadline) {
                return ESP_ERR_TIMEOUT;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    const esp_err_t err = pw_net_connect(ssid, password);
    if (err != ESP_OK) {
        return err;
    }
    const int64_t deadline_us =
        esp_timer_get_time() + (int64_t)PW_NET_CONNECT_TIMEOUT_MS * 1000;
    while (!s_connected) {
        if (esp_timer_get_time() >= deadline_us) {
            (void)esp_wifi_disconnect(); /* Cancel the pending attempt. */
            return ESP_ERR_TIMEOUT;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return ESP_OK;
}

esp_err_t pw_net_connect_blocking(const char *ssid, const char *password)
{
    if (ssid == NULL || !ssid[0] || strlen(ssid) >= PW_NET_SSID_MAX ||
        (password && strlen(password) > 63)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (atomic_flag_test_and_set(&s_connecting)) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = connect_and_wait(ssid, password);
    atomic_flag_clear(&s_connecting);
    return err;
}

esp_err_t pw_net_scan_start(void)
{
    if (!s_initialized) {
        return ESP_ERR_INVALID_STATE;
    }
    /* All-SSID, all-channel active scan; hidden SSIDs are skipped by the
     * driver (show_hidden = false) and filtered again in the handler. */
    wifi_scan_config_t config = {
        .ssid = NULL, .bssid = NULL, .channel = 0, .show_hidden = false,
    };
    return esp_wifi_scan_start(&config, false); /* false = async */
}

size_t pw_net_scan_copy(pw_net_scan_result_t *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return 0;
    }
    taskENTER_CRITICAL(&s_scan_lock);
    const size_t available = s_scan_valid ? s_scan_count : 0;
    const size_t n = available < cap ? available : cap;
    if (n > 0) {
        memcpy(out, s_scan, n * sizeof(pw_net_scan_result_t));
    }
    taskEXIT_CRITICAL(&s_scan_lock);
    return n;
}

uint32_t pw_net_scan_generation(void)
{
    uint32_t g;
    taskENTER_CRITICAL(&s_scan_lock);
    g = s_scan_gen;
    taskEXIT_CRITICAL(&s_scan_lock);
    return g;
}