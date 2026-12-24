// SPDX-License-Identifier: Apache-2.0
#include <string.h>
#include <time.h>

#include "app_config.h"
#include "app_display.h"
#include "app_network.h"
#include "app_orientation.h"
#include "app_scheduler.h"
#include "app_settings.h"
#include "app_weather.h"
#include "app_weather_ui.h"
#include "bsp/button.h"
#include "bsp/display.h"
#include "esp_iris.h"
#include "esp_timer.h"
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
    app_weather_ui_handle_t controller;
} application;

/* Panel-brightness sink for the UI controller (System page slider and the
 * Auto Dim night window). Called on the GSP render task with the effective
 * percent (10..100); the BSP applies it to the panel backlight. */
static void brightness_sink(uint8_t percent)
{
    const esp_err_t err = bsp_display_brightness_set(percent);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "brightness set %u%% failed (0x%x)", (unsigned)percent, err);
    }
}

/* Scheduler ops: the composition root is the only place that knows every
 * dependency; the scheduler core itself stays component-agnostic (and
 * host-testable). No credentials pass through here. */
static int64_t scheduler_clock_now(void)
{
    return (int64_t)time(NULL);
}

/* Monotonic µs of the last accepted force sync (0 = none yet). Written only
 * in the button callback, read only there too. */
static int64_t s_force_sync_last_us;

static void scheduler_notify(pw_sched_state_t state, bool has_error, int64_t retry_delay_ms,
                             void *ctx)
{
    (void)ctx;
    ESP_LOGI(TAG, "scheduler: %s%s (next attempt in %lld ms)",
             pw_sched_state_name(state), has_error ? " [error]" : "",
             (long long)retry_delay_ms);
    /* Notify-callback context: the UI controller reads the scheduler snapshot
     * here (pw_scheduler_task_instance) and publishes it for the render task.
     * NULL-safe before the controller exists. */
    app_weather_ui_on_scheduler_state(application.controller, state, has_error,
                                      retry_delay_ms);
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

/* set_city RPC — application-defined service 0x1300, method 1. Chosen clear of
 * the reserved/catalogued ids (system 1, pointer 0x1001, job 0x1100, OTA
 * 0x1200, recovery-control 0x1202, recovery 0x7FFF). Host form:
 *   python mosaico.py iris rpc DEVICE_ID 4864 1 --payload "<code>"
 * Payload is the raw UTF-8 city code (numeric Open-Meteo id, "lat,lon", or a
 * city name). It is persisted to the app-private mirror, then queued to the
 * scheduler so its worker re-fetches; the next scheduled cycle applies it even
 * if the queue notify fails, so a notify failure is only a warning. */
#define PW_CITY_RPC_SERVICE_ID 0x1300U
#define PW_CITY_RPC_METHOD_ID  1U

static esp_err_t set_city_rpc(const esp_iris_rpc_request_t *request,
                              uint8_t *response, size_t response_capacity,
                              size_t *response_size, void *user_ctx)
{
    (void)response;
    (void)response_capacity;
    (void)user_ctx;
    *response_size = 0;
    if (request->payload == NULL || request->payload_size == 0 ||
        request->payload_size >= PW_SCHED_CITY_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    char code[PW_SCHED_CITY_CODE_MAX];
    memcpy(code, request->payload, request->payload_size);
    code[request->payload_size] = '\0';
    const esp_err_t stored = pw_city_code_set(code);
    if (stored != ESP_OK) {
        return stored;
    }
    const esp_err_t queued = pw_scheduler_task_set_city_code(code);
    if (queued != ESP_OK) {
        ESP_LOGW(TAG, "set_city: stored but scheduler notify failed (%s); "
                      "the next cycle applies it", esp_err_to_name(queued));
    }
    return ESP_OK;
}

/* ---------------------------------------------------------------------------
 * AI-button force sync (physical button on the board's top edge).
 *
 * A single click queues one scheduler cycle (pw_scheduler_task_retry_nowait,
 * safe from the button callback's esp_timer dispatch context). A 10-minute
 * cooldown then blocks further force syncs: each accepted click arms it for
 * the next 10 minutes, regardless of the scheduled 20-minute cadence (e.g.
 * force at minute 8 -> the button is dead until minute 18 even though the
 * regular cycle may run at minute 20). No UI indicator: while cooling down
 * the click simply does nothing; the successful sync's own state notify
 * remains the only observable effect.
 * ------------------------------------------------------------------------ */
#define PW_FORCE_SYNC_COOLDOWN_US (10LL * 60LL * 1000LL * 1000LL)

/* True when a force sync may run at `now_us` (monotonic µs); 0 means no
 * force has ever run, so nothing is cooling down. */
static bool force_sync_allowed(int64_t last_force_us, int64_t now_us)
{
    return last_force_us == 0 || now_us - last_force_us >= PW_FORCE_SYNC_COOLDOWN_US;
}

/* Runs in the button's esp_timer dispatch task context: never blocks. */
static void force_sync_button_cb(void *button_handle, void *user_data)
{
    (void)button_handle;
    (void)user_data;
    const int64_t now_us = esp_timer_get_time();
    if (!force_sync_allowed(s_force_sync_last_us, now_us)) {
        ESP_LOGI(TAG, "AI button: force sync on cooldown");
        return;
    }
    s_force_sync_last_us = now_us; /* Arm even when the queue is full: the
                                     * accepted click consumed the window. */
    const esp_err_t err = pw_scheduler_task_retry_nowait();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "AI button: force sync requested");
    } else {
        ESP_LOGW(TAG, "AI button: force sync not queued (%s)", esp_err_to_name(err));
    }
}

static esp_err_t force_sync_button_init(void)
{
    button_handle_t buttons[BSP_BUTTON_NUM] = {0};
    int button_count = 0;
    const esp_err_t err = bsp_iot_button_create(buttons, &button_count, BSP_BUTTON_NUM);
    if (err != ESP_OK) {
        return err;
    }
    return iot_button_register_cb(buttons[BSP_BUTTON_AI], BUTTON_SINGLE_CLICK, NULL,
                                  force_sync_button_cb, NULL);
}

void app_main(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
    ESP_ERROR_CHECK(nvs_flash_init());
    /* Recovery must remain reachable even when the UI bundle cannot be loaded. */
    iris_ota_support_start();
    /* Application RPC: set_city lets the host configure the city without the
     * device UI. Registered after Iris start; the handler table is scanned per
     * request, so late registration is safe. Failure is non-fatal (Recovery
     * stays reachable; the on-device System page city field remains). */
    const esp_err_t rpc_err = esp_iris_rpc_register(PW_CITY_RPC_SERVICE_ID,
                                                    PW_CITY_RPC_METHOD_ID,
                                                    set_city_rpc, NULL);
    if (rpc_err != ESP_OK) {
        ESP_LOGW(TAG, "set_city RPC unavailable (0x%x)", rpc_err);
    }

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
    const esp_gsp_err_t ui_ctrl_err =
        app_weather_ui_create(application.ui, &application.controller);
    if (ui_ctrl_err != ESP_GSP_OK) {
        ESP_LOGE(TAG, "Weather UI controller unavailable (0x%x); Recovery RPC remains active",
                 ui_ctrl_err);
        return;
    }
    /* The display is up, so the controller can push brightness now: the sink
     * also applies the boot prefilled value (vibe_prefs/brightness, fallback 80)
     * and every later slider/Auto Dim change. */
    app_weather_ui_set_brightness_sink(application.controller, brightness_sink);
    /* GSP retains the callback context. Device UI/controller live until reboot;
     * teardown requires quiescing GSP before app_weather_ui_destroy(), then closing UI. */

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
    /* AI-button force sync (cooldown above). Non-fatal: without the button
     * the scheduled 20-minute cadence keeps running. */
    const esp_err_t button_err = force_sync_button_init();
    if (button_err != ESP_OK) {
        ESP_LOGW(TAG, "AI button unavailable (0x%x); force sync disabled", button_err);
    }
    /* Auto-rotate to always-upright (design addendum 2026-12-21). Non-fatal and
     * independent of the UI/scheduler: if the IMU is unavailable the panel simply
     * stays at its boot rotation (ROTATE_0) and everything else keeps running. */
    const esp_err_t orient_err = app_orientation_start();
    if (orient_err != ESP_OK) {
        ESP_LOGW(TAG, "Orientation service unavailable (0x%x); panel stays at boot rotation",
                 orient_err);
    }
    ESP_LOGI(TAG, "Pixel Weather ready");
}
