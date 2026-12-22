// SPDX-License-Identifier: Apache-2.0
/* Native preview backend for the weather UI controller (gsp-sim).
 *
 * The sim_bridge owns the render/poll loop; this adapter supplies:
 *  - the bridge entry points (init/deinit),
 *  - the pthread-backed FreeRTOS mutex the controller's publish path uses,
 *  - sample-data stubs for the device-only glue (scheduler worker task,
 *    Wi-Fi station, NVS settings) so every page and overlay can be
 *    exercised without a board.
 * The seeding below mimics what the device scheduler worker publishes after
 * a successful cycle; device code (board, FreeRTOS, Iris) stays out by design.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_network.h"
#include "app_scheduler.h"
#include "app_settings.h"
#include "app_weather_ui.h"
#include "freertos/semphr.h"
#include "gsp_sim_bridge.h"
#include "pw_wifi_connect.h"

/* ---- FreeRTOS mutex shim (controller publish path) ---------------------- */

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    pthread_mutex_t *mutex = malloc(sizeof(*mutex));
    if (mutex == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(mutex, NULL) != 0) {
        free(mutex);
        return NULL;
    }
    return mutex;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t mutex, TickType_t ticks_to_wait)
{
    (void)ticks_to_wait; /* The controller only ever passes portMAX_DELAY. */
    return pthread_mutex_lock(mutex) == 0 ? pdTRUE : pdFALSE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t mutex)
{
    return pthread_mutex_unlock(mutex) == 0 ? pdTRUE : pdFALSE;
}

/* ---- Scheduler worker-task stub (sample data) ---------------------------- */

static pw_scheduler_t s_fake_sched;

static void fake_sched_seed(void)
{
    static bool seeded;
    if (seeded) {
        return;
    }
    seeded = true;
    /* A successful POLLING cycle in São Paulo: daytime, partly cloudy. */
    s_fake_sched.ops = NULL; /* The accessors never touch ops. */
    s_fake_sched.notify = NULL;
    s_fake_sched.state = PW_SCHED_POLLING;
    s_fake_sched.has_error = false;
    s_fake_sched.retry_delay_ms = PW_SCHED_POLL_INTERVAL_MS;
    s_fake_sched.backoff_ms = PW_SCHED_BACKOFF_START_MS;
    snprintf(s_fake_sched.city_code, sizeof(s_fake_sched.city_code), "3478484");
    s_fake_sched.have_location = true;
    s_fake_sched.location.geocode_id = 3478484;
    s_fake_sched.location.latitude = -23.5505;
    s_fake_sched.location.longitude = -46.6333;
    snprintf(s_fake_sched.location.name, sizeof(s_fake_sched.location.name),
             "São Paulo");
    snprintf(s_fake_sched.location.timezone, sizeof(s_fake_sched.location.timezone),
             "America/Sao_Paulo");
    snprintf(s_fake_sched.location.country_code,
             sizeof(s_fake_sched.location.country_code), "BR");
    s_fake_sched.have_snapshot = true;
    s_fake_sched.is_day = true;
    pw_weather_snapshot_t *s = &s_fake_sched.snapshot;
    memset(s, 0, sizeof(*s));
    snprintf(s->timezone, sizeof(s->timezone), "America/Sao_Paulo");
    s->utc_offset_seconds = -3 * 3600;
    s->year = 2026;
    s->month = 12;
    s->day = 22;
    s->hour = 14;
    s->minute = 30;
    s->is_day = true;
    s->weather_code = 2; /* partly cloudy */
    s->temperature_c = 27.4f;
    s->feels_like_c = 29.1f;
    s->humidity_pct = 64.0f;
    s->wind_speed_kmh = 11.0f;
    s->wind_direction_deg = 135.0f;
    s->pressure_hpa = 1014.0f;
    s->visibility_m = 10000.0f;
    s->precipitation_mm = 0.0f;
    s->aqi_valid = true;
    s->pm25_ugm3 = 18.0f;
    s->pm10_ugm3 = 29.0f;
    s->aqi_european = 32;
    s->aqi_us = 58;
    s->fetched_at = 1766410200;
}

const pw_scheduler_t *pw_scheduler_task_instance(void)
{
    fake_sched_seed();
    return &s_fake_sched;
}

esp_err_t pw_scheduler_task_retry(void)
{
    return ESP_OK;
}

esp_err_t pw_scheduler_task_set_city_code(const char *code)
{
    if (code == NULL || code[0] == '\0' || strlen(code) >= PW_SCHED_CITY_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    fake_sched_seed();
    snprintf(s_fake_sched.city_code, sizeof(s_fake_sched.city_code), "%s", code);
    /* A device re-resolves the code and refreshes the snapshot; the preview
     * keeps the sample location so the pages stay populated. */
    fprintf(stderr, "weather_backend: set_city queued '%s'\n", code);
    return ESP_OK;
}

/* ---- Wi-Fi station stub (fake scan list) ---------------------------------- */

/* authmode values are not rendered by the preview list; 3 = WPA2_PSK and
 * 5 = WPA2_WPA3_PSK keep the sample data plausible. Pre-sorted by descending
 * RSSI, like the device handler. */
static const pw_net_scan_result_t FAKE_SCAN[] = {
    {.ssid = "Mosaico-Lab", .rssi = -47, .authmode = 5},
    {.ssid = "Vivo Fiber 5G", .rssi = -58, .authmode = 3},
    {.ssid = "Cafe Colonial", .rssi = -63, .authmode = 3},
    {.ssid = "NET Servicos", .rssi = -71, .authmode = 3},
    {.ssid = "Claro-WiFi", .rssi = -84, .authmode = 5},
};
#define FAKE_SCAN_COUNT (sizeof(FAKE_SCAN) / sizeof(FAKE_SCAN[0]))

static uint32_t s_scan_gen = 1; /* One "scan" already completed at boot. */
static bool s_scan_valid = true;
static bool s_connected;

uint32_t pw_net_scan_generation(void)
{
    return s_scan_gen;
}

esp_err_t pw_net_scan_start(void)
{
    if (s_connected) {
        return ESP_ERR_INVALID_ARG; /* Mirrors the device: no scan while associated. */
    }
    /* The preview completes scans instantly; the controller's 400 ms poll
     * still observes the generation change and refreshes the list. */
    s_scan_gen++;
    s_scan_valid = true;
    return ESP_OK;
}

size_t pw_net_scan_copy(pw_net_scan_result_t *out, size_t cap)
{
    if (out == NULL || cap == 0 || !s_scan_valid) {
        return 0;
    }
    const size_t n = cap < FAKE_SCAN_COUNT ? cap : FAKE_SCAN_COUNT;
    memcpy(out, FAKE_SCAN, n * sizeof(FAKE_SCAN[0]));
    return n;
}

esp_err_t pw_net_connect_blocking(const char *ssid, const char *password)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) >= PW_NET_SSID_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    if (password != NULL && strlen(password) >= 65) {
        return ESP_ERR_INVALID_ARG;
    }
    fprintf(stderr, "weather_backend: connected to '%s' (preview)\n", ssid);
    s_connected = true;
    s_scan_valid = false; /* Same as the device: a connection stales the cache. */
    return ESP_OK;
}

/* ---- Wi-Fi connect worker stub (instant-success preview) ------------------ */

/* The device worker (src/pw_wifi_connect.c) is FreeRTOS-only and stays out
 * of the preview. A request "connects" instantly here, mirroring a successful
 * attempt so the controller's status/close/resume path stays exercised; the
 * 400 ms connect poll consumes the result on the next tick. */
static pw_wifi_conn_state_t s_conn_state = PW_WIFI_CONN_IDLE;

esp_err_t pw_wifi_connect_init(void)
{
    return ESP_OK;
}

esp_err_t pw_wifi_connect_shutdown(void)
{
    s_conn_state = PW_WIFI_CONN_IDLE;
    return ESP_OK;
}

esp_err_t pw_wifi_connect_request(const char *ssid, const char *password)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) >= PW_NET_SSID_MAX ||
        password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_conn_state != PW_WIFI_CONN_IDLE) {
        return ESP_ERR_INVALID_STATE;
    }
    s_conn_state = PW_WIFI_CONN_OK;
    fprintf(stderr, "weather_backend: connect '%s' requested (preview)\n", ssid);
    return ESP_OK;
}

pw_wifi_conn_state_t pw_wifi_connect_state(void)
{
    return s_conn_state;
}

void pw_wifi_connect_consume(void)
{
    s_conn_state = PW_WIFI_CONN_IDLE;
}

/* ---- Settings stubs (RAM mirrors; nothing is persisted in the preview) --- */

static char s_city_code[PW_SCHED_CITY_CODE_MAX];

esp_err_t pw_city_code_set(const char *code)
{
    if (code == NULL || code[0] == '\0' || strlen(code) >= PW_SCHED_CITY_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(s_city_code, sizeof(s_city_code), "%s", code);
    return ESP_OK;
}

esp_err_t pw_wifi_prefs_set(const char *ssid, const char *password)
{
    (void)ssid;
    (void)password; /* The preview never stores credentials anywhere. */
    return ESP_OK;
}

/* ---- Bridge entry points --------------------------------------------------- */

/* The bridge ABI has no caller context; keep only the owned opaque handle. */
static struct {
    app_weather_ui_handle_t controller;
} backend;

esp_gsp_err_t gsp_bridge_app_init(esp_gsp_handle_t ui)
{
    fake_sched_seed();
    const esp_gsp_err_t err = app_weather_ui_create(ui, &backend.controller);
    if (err != ESP_GSP_OK) {
        fprintf(stderr, "weather_backend: controller create failed (%d)\n", (int)err);
        return err;
    }
    /* Mimic the device scheduler notify so the home page renders the sample
     * snapshot instead of placeholders. */
    app_weather_ui_on_scheduler_state(backend.controller, PW_SCHED_POLLING, false,
                                      PW_SCHED_POLL_INTERVAL_MS);
    fprintf(stderr, "weather_backend: ready (sample: São Paulo, partly cloudy)\n");
    return ESP_GSP_OK;
}

void gsp_bridge_app_deinit(esp_gsp_handle_t ui)
{
    (void)ui;
    app_weather_ui_snapshot_t snapshot;
    if (app_weather_ui_read(backend.controller, &snapshot) == ESP_GSP_OK) {
        fprintf(stderr,
                "weather_backend: frames=%u state=%u day=%d overlay=%u page=%u "
                "city='%s' last_error=%d\n",
                (unsigned)snapshot.frames_submitted, (unsigned)snapshot.skyline_state,
                snapshot.skyline_day ? 1 : 0, (unsigned)snapshot.overlay,
                (unsigned)snapshot.page, snapshot.city_code, (int)snapshot.last_error);
    }
    /* The bridge calls deinit after poll exits; no callbacks can use the state. */
    const esp_gsp_err_t err = app_weather_ui_destroy(&backend.controller);
    if (err != ESP_GSP_OK) {
        fprintf(stderr, "weather_backend: cleanup failed (%d)\n", (int)err);
    }
}