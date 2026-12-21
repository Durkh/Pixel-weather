// SPDX-License-Identifier: Apache-2.0
#include <time.h>

#include "app_config.h"
#include "app_display.h"
#include "app_hello.h"
#include "app_network.h"
#include "app_scheduler.h"
#include "app_settings.h"
#include "app_weather.h"
#include "esp_iris.h"
#include "esp_log.h"
#include "iris_ota_support.h"
#include "iris_screen_mirror.h"
#include "mbedtls/platform_util.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ui_bundle.h"

static const char *TAG = "pixel_weather";

/* The composition root retains owned handles, never controller internals. */
static struct {
    esp_gsp_handle_t ui;
    app_hello_handle_t controller;
} application;

/* Scheduler ops: the composition root is the only place that knows every
 * dependency; the scheduler core itself stays component-agnostic (and
 * host-testable). No credentials pass through here. */
static int64_t scheduler_clock_now(void)
{
    return (int64_t)time(NULL);
}

static void scheduler_notify(pw_sched_state_t state, bool has_error, int64_t retry_delay_ms,
                             void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "scheduler: %s%s (next attempt in %lld ms)",
             pw_sched_state_name(state), has_error ? " [error]" : "",
             (long long)retry_delay_ms);
}

static const pw_scheduler_ops_t scheduler_ops = {
    .city_code_get = pw_city_code_get,
    .wifi_prefs_get = pw_wifi_prefs_get,
    .wifi_is_connected = pw_net_is_connected,
    .wifi_connect = pw_net_connect_blocking,
    .geo_resolve = pw_geo_resolve,
    .forecast_fetch = pw_forecast_fetch,
    .cache_store = pw_cache_store,
    .cache_load = pw_cache_load,
    .now_unix = scheduler_clock_now,
};

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
    iris_ota_support_start();

    /* Provision shared credentials in Vibe Mode; consume them through app_config.
     * This example reads saved configuration. Networking owns connection policy. */
    app_config_wifi_t wifi;
    const esp_err_t wifi_err = app_config_load_wifi(&wifi);
    if (wifi_err == ESP_OK) {
        ESP_LOGI(TAG, "Shared Wi-Fi configuration available");
        /* A device networking component can consume wifi here before it is cleared. */
    } else if (wifi_err == ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGI(TAG, "Wi-Fi unconfigured; set it up in Vibe Mode");
    } else {
        ESP_LOGW(TAG, "Shared Wi-Fi configuration unavailable (%s); check Vibe Mode settings",
                 esp_err_to_name(wifi_err));
    }
    mbedtls_platform_zeroize(&wifi, sizeof(wifi));

    esp_gsp_config_t config;
    const esp_err_t err = ui_bundle_open(&config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "GSP UI unavailable (0x%x); Recovery RPC remains active", err);
        return;
    }
    esp_gsp_esp_lcd_config_t display;
    const esp_err_t display_err = app_display_init(&display);
    if (display_err != ESP_OK) {
        ESP_LOGE(TAG, "Display unavailable (0x%x); Recovery RPC remains active", display_err);
        return;
    }
    ESP_ERROR_CHECK(iris_screen_mirror_init());
    ESP_ERROR_CHECK(esp_gsp_esp_lcd_start(&config, &display, &application.ui));
    ESP_ERROR_CHECK(iris_screen_mirror_attach(application.ui));
    ESP_ERROR_CHECK(app_hello_create(application.ui, &application.controller));
    /* GSP retains the callback context. Device UI/controller live until reboot;
     * teardown requires quiescing GSP before app_hello_destroy(), then closing UI. */

    /* Task 6: boot the poll scheduler. Failures degrade to the scheduler's
     * own states (NEEDS_WIFI/NEEDS_CITY) and never block the UI or Recovery. */
    const esp_err_t settings_err = pw_settings_init();
    if (settings_err != ESP_OK) {
        ESP_LOGE(TAG, "Settings unavailable (0x%x); scheduler will report unconfigured",
                 settings_err);
    }
    const esp_err_t net_err = pw_net_init();
    if (net_err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi init failed (0x%x); scheduler will retry", net_err);
    }
    const esp_err_t sched_err =
        pw_scheduler_task_start(&scheduler_ops, scheduler_notify, NULL);
    if (sched_err != ESP_OK) {
        ESP_LOGE(TAG, "Scheduler start failed (0x%x)", sched_err);
    }
    ESP_LOGI(TAG, "GSP Hello World ready");
}
