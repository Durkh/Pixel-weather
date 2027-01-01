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
#include <time.h>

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

/* ---- Pinned preview wall clock (round 10) --------------------------------- */

/* The controller derives the skyline day/night variant and the auto-dim
 * window from the live wall clock (round 10); without a pin, scenario
 * outcomes would depend on the real time of day the preview happens to
 * run. time() is pinned to the seeded snapshot date (2026-12-22, São
 * Paulo = UTC-3) at the PW_SIM_HOUR local hour (default 14), so clock,
 * skyline and auto-dim all agree with the sample data. The initializer
 * matches the default hour so time() is valid even before seeding; the
 * seed re-pins it when PW_SIM_HOUR differs. The sim bridge paces frames
 * with CLOCK_MONOTONIC and never reads wall time, so the pin only affects
 * the previewed app. */
#define SIM_BASE_EPOCH 1797897600 /* 2026-12-22 00:00:00 UTC. */
static time_t s_sim_epoch = SIM_BASE_EPOCH + 17 * 3600 + 30 * 60; /* 14:30 local. */

time_t time(time_t *out)
{
    if (out != NULL) {
        *out = s_sim_epoch;
    }
    return s_sim_epoch;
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
    /* Preview injection hooks (host-only, read once at seed):
     *   PW_SIM_STALE=1    -> seed the stale scheduler state (Task 8 evidence)
     *   PW_SIM_HOUR=0..23 -> override the sample local hour (auto-dim window) */
    bool stale = false;
    const char *stale_env = getenv("PW_SIM_STALE");
    if (stale_env != NULL && stale_env[0] == '1') {
        stale = true;
    }
    int hour = 14;
    const char *hour_env = getenv("PW_SIM_HOUR");
    if (hour_env != NULL) {
        char *end = NULL;
        const long parsed = strtol(hour_env, &end, 10);
        if (end != hour_env && *end == '\0' && parsed >= 0 && parsed <= 23) {
            hour = (int)parsed;
        }
    }
    const bool is_day = hour >= 6 && hour < 18;
    /* Pin the preview wall clock to the seeded sample instant: 2026-12-22,
     * hour:30 city-local (São Paulo = UTC-3, so UTC = local + 3 h). */
    s_sim_epoch = SIM_BASE_EPOCH + (hour + 3) * 3600 + 30 * 60;
    /* A successful POLLING cycle in São Paulo: partly cloudy. */
    s_fake_sched.ops = NULL; /* The accessors never touch ops. */
    s_fake_sched.notify = NULL;
    s_fake_sched.state = stale ? PW_SCHED_STALE : PW_SCHED_POLLING;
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
    s_fake_sched.is_day = is_day;
    pw_weather_snapshot_t *s = &s_fake_sched.snapshot;
    memset(s, 0, sizeof(*s));
    snprintf(s->timezone, sizeof(s->timezone), "America/Sao_Paulo");
    s->utc_offset_seconds = -3 * 3600;
    s->year = 2026;
    s->month = 12;
    s->day = 22;
    s->hour = (int16_t)hour;
    s->minute = 30;
    s->is_day = is_day;
    s->weather_code = 2; /* partly cloudy */
    s->temperature_c = 27.4f;
    s->feels_like_c = 29.1f;
    s->humidity_pct = 64.0f;
    s->wind_speed_kmh = 11.0f;
    s->wind_direction_deg = 135.0f;
    s->pressure_hpa = 1014.0f;
    s->uv_index = 7.0f;
    s->visibility_m = 10000.0f;
    s->precipitation_mm = 0.0f;
    /* Hourly series (round-9): 8 points from the seed hour so the Details
     * gust bars / wind-history chart and the Hourly rows render real data
     * in the sim (the device fetch parses the same shape). */
    static const float seed_temp[8] = {27.0f, 27.5f, 28.0f, 27.5f,
                                       26.5f, 25.5f, 24.5f, 24.0f};
    static const float seed_precip[8] = {0.0f, 0.0f, 0.0f, 0.0f,
                                         0.0f, 0.4f, 0.2f, 0.0f};
    static const float seed_wind[8] = {9.0f, 12.0f, 14.0f, 13.0f,
                                       11.0f, 10.0f, 12.0f, 15.0f};
    static const float seed_gust[8] = {18.0f, 24.0f, 28.0f, 26.0f,
                                       21.0f, 19.0f, 23.0f, 30.0f};
    s->hourly_count = 8;
    for (int i = 0; i < 8; i++) {
        pw_hourly_point_t *hp = &s->hourly[i];
        hp->year = 2026;
        hp->month = 12;
        hp->day = (int16_t)(22 + (hour + i) / 24);
        hp->hour = (int16_t)((hour + i) % 24);
        hp->minute = 0;
        hp->is_day = is_day;
        hp->temperature_c = seed_temp[i];
        hp->precipitation_mm = seed_precip[i];
        hp->wind_speed_kmh = seed_wind[i];
        hp->wind_gusts_kmh = seed_gust[i];
        /* Index 3 exercises the WMO 0 (Clear sky) path: the condition
         * label and row icon must not fall into the absent-code fallback
         * (round-12 guard fix — wmo_condition/wmo_to_icon key on code < 0,
         * so 0 maps with the 1-3 clear group). */
        hp->weather_code = (i == 3) ? 0 : 2;
    }
    /* Today's daily point (round-9): exercises the Details "Precip. today"
     * chip and one Multi-Day row in the sim. */
    s->daily_count = 5;
    s->daily[0].year = 2026;
    s->daily[0].month = 12;
    s->daily[0].day = 22;
    s->daily[0].temperature_max_c = 31.7f;
    s->daily[0].temperature_min_c = 20.3f;
    s->daily[0].precipitation_sum_mm = 2.7f;
    s->daily[0].weather_code = 95;
    for (int i = 1; i < 5; ++i) {
        s->daily[i] = s->daily[0];
        s->daily[i].day += i;
        s->daily[i].temperature_max_c -= i;
        s->daily[i].temperature_min_c -= i * 0.6f;
        s->daily[i].precipitation_sum_mm = i * 2;
        s->daily[i].weather_code = i - 1;
    }
    /* Real São Paulo mid-summer sunrise/sunset (minutes since midnight,
     * timezone=auto) so the Details sun arc is exercised in the sim. */
    s->sunrise_min = 5 * 60 + 12;  /* 05:12 */
    s->sunset_min = 18 * 60 + 48;  /* 18:48 */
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
    {.ssid = "Studio", .rssi = -85, .authmode = 3},
    {.ssid = "Visitor", .rssi = -86, .authmode = 3},
};
#define FAKE_SCAN_COUNT (sizeof(FAKE_SCAN) / sizeof(FAKE_SCAN[0]))

static uint32_t s_scan_gen;
static bool s_scan_valid;
static struct timespec s_scan_due;
static bool s_scan_delayed;

static void finish_scan_if_due(void)
{
    struct timespec now;
    if (!s_scan_delayed || clock_gettime(CLOCK_MONOTONIC, &now) != 0 ||
        now.tv_sec < s_scan_due.tv_sec ||
        (now.tv_sec == s_scan_due.tv_sec && now.tv_nsec < s_scan_due.tv_nsec)) {
        return;
    }
    s_scan_delayed = false;
    ++s_scan_gen;
    s_scan_valid = true;
}

/* Preview is always "connected to the sample network" so the System page
 * Wi-Fi row renders its connected state, like the device after boot. */
static char s_ssid[PW_NET_SSID_MAX] = "Mosaico-Lab";

bool pw_net_is_connected(void)
{
    return true; /* The preview always shows the connected System state. */
}

void pw_net_ssid_get(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    snprintf(out, cap, "%s", s_ssid);
}

uint32_t pw_net_scan_generation(void)
{
    finish_scan_if_due();
    return s_scan_gen;
}

esp_err_t pw_net_scan_start(void)
{
    /* Exercise a cached selection while the second scan is still pending. */
    const char *slow = getenv("PW_SIM_SLOW_RESCAN");
    if (s_scan_valid && slow && strcmp(slow, "1") == 0) {
        if (!s_scan_delayed) {
            if (clock_gettime(CLOCK_MONOTONIC, &s_scan_due) != 0) {
                return ESP_ERR_INVALID_STATE;
            }
            s_scan_due.tv_sec += 6;
            s_scan_delayed = true;
        }
        return ESP_OK;
    }
    s_scan_gen++;
    s_scan_valid = true;
    return ESP_OK;
}

size_t pw_net_scan_copy(pw_net_scan_result_t *out, size_t cap)
{
    finish_scan_if_due();
    if (out == NULL || cap == 0 || !s_scan_valid) {
        return 0;
    }
    const size_t n = cap < FAKE_SCAN_COUNT ? cap : FAKE_SCAN_COUNT;
    memcpy(out, FAKE_SCAN, n * sizeof(FAKE_SCAN[0]));
    if (s_scan_gen > 1 && n == FAKE_SCAN_COUNT) {
        snprintf(out[n - 1].ssid, sizeof(out[n - 1].ssid), "Updated visitor");
    }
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

    snprintf(s_ssid, sizeof(s_ssid), "%s", ssid);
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

/* Boot brightness: the preview has no sysmeta NVS, so the controller's
 * prefill always takes its documented fallback (80). */
esp_err_t pw_brightness_get(uint32_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = PW_BRIGHTNESS_FALLBACK;
    return ESP_OK;
}

/* Auto Dim toggle: RAM mirror, off by default in the preview. */
static uint8_t s_autodim;

esp_err_t pw_autodim_get(uint8_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = s_autodim;
    return ESP_OK;
}

esp_err_t pw_autodim_set(uint8_t value)
{
    if (value > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    s_autodim = value;
    fprintf(stderr, "weather_backend: autodim %s\n", value ? "on" : "off");
    return ESP_OK;
}

/* Task 8 evidence: log the panel value the controller pushes so the auto-dim
 * window (half brightness 23:00-07:00 with the toggle on) is observable in
 * the live log. The device registers bsp_display_brightness_set instead. */
static void preview_brightness_sink(uint8_t percent)
{
    fprintf(stderr, "weather_backend: brightness sink: %u%%\n", (unsigned)percent);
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
    app_weather_ui_set_brightness_sink(backend.controller, preview_brightness_sink);
    /* Mimic the device scheduler notify so the home page renders the sample
     * snapshot instead of placeholders; the seeded state may be stale (the
     * PW_SIM_STALE hook), exactly like a device that lost its last fetch. */
    app_weather_ui_on_scheduler_state(backend.controller, s_fake_sched.state, false,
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