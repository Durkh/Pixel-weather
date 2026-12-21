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
 *    and snapshot timestamps use NTP time. esp_sntp_init() is idempotent. */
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
static volatile bool s_connected;
static bool s_sntp_started;

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *data)
{
    (void)arg;
    (void)data;
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        ESP_LOGI(TAG, "station disconnected");
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        if (!s_sntp_started) {
            s_sntp_started = true;
            (void)esp_sntp_init(); /* NTP from the DHCP-provided servers. */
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
    if (len >= sizeof(config.sta.ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(config.sta.ssid, ssid, len);
    if (password != NULL) {
        len = strlen(password);
        if (len >= sizeof(config.sta.password)) {
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(config.sta.password, password, len);
        /* Accept WPA/WPA2/WPA3 PSK networks; an empty password is open. */
        config.sta.threshold.authmode = WIFI_AUTH_WPA_PSK;
    }
    const esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (err != ESP_OK) {
        return err;
    }
    /* Clear the password copy as soon as the driver holds it. */
    memset(&config, 0, sizeof(config));
    return esp_wifi_connect();
}

bool pw_net_is_connected(void)
{
    return s_connected;
}

esp_err_t pw_net_connect_blocking(const char *ssid, const char *password)
{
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