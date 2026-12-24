// SPDX-License-Identifier: Apache-2.0
/* Pixel Weather UI controller (Task 7b). See include/app_weather_ui.h for the
 * public contract and ../README.md for responsibilities/threading.
 *
 * Design:
 *  - The skyline animates through ONE full-screen image object bound to
 *    "skyline". A 500 ms GSP timer submits the next pre-encoded PNG frame
 *    (embedded in firmware rodata by tools/build_frame_blob.py ->
 *    assets/skyline/frames.bin, indexed by pw_state_id_t x day/night) through
 *    esp_gsp_set_image(). Zero compiled animations: the scene stays inside
 *    the default platform resource profile (4 players / 2 MiB).
 *  - The scheduler snapshot is read ONLY from the notify-callback context
 *    (pw_scheduler_task_instance) and published through UI-owned atomics;
 *    every other thread sees that published copy (app_scheduler.h contract).
 *  - Overlays/details/system are full-screen layers toggled through their
 *    generated set_visible helpers; the shared keyboard is attached to the
 *    active input bind (wifi_pass or city_input) and detached with
 *    ESP_GSP_KEYBOARD_NONE.
 *  - Horizontal paging (Home / Hourly / Multi-Day) is the framework's
 *    page_flow swipe; the controller only tracks the settled page. Vertical
 *    navigation is gesture-driven (user instruction 2026-12-22: no ▲/▼ chips,
 *    no page dots): a pointer observer detects vertical-dominant swipes —
 *    Home swipe up opens Details, swipe down opens System; Details dismisses
 *    either way; System swipe up swaps to Details, swipe down returns.
 *    Hourly/Multi-Day keep vertical exits disabled (approved navigation
 *    model).
 *  - The Wi-Fi connect attempt runs on the pw_wifi_connect worker task, never
 *    on the render task: it can block up to PW_NET_CONNECT_TIMEOUT_MS, which
 *    would freeze rendering, touch and timers. The render task shows a
 *    "Connecting..." status and consumes the result from a 400 ms poll
 *    (connect_tick); the worker persists credentials only after success.
 */
#include <math.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_weather_ui.h"

#include "app_network.h"
#include "app_scheduler.h"
#include "app_settings.h"
#include "app_weather.h"
#include "pw_wifi_connect.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_gsp.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include <time.h>

#define GSP_BUNDLE_ENABLE_RAW_IDS
#include "bundle_gsp.h"

static const char *TAG = "pw_ui";

/* Skyline frame blob embedded by components/app_ui/CMakeLists.txt via
 * target_add_binary_data(); the symbols are derived from the file's base
 * name (frames.bin -> _binary_frames_bin_*), not its path. */
extern const uint8_t _binary_frames_bin_start[] asm("_binary_frames_bin_start");
extern const uint8_t _binary_frames_bin_end[] asm("_binary_frames_bin_end");

/* The blob layout is owned by tools/build_frame_blob.py; keep in sync. */
#define PWSF_MAGIC 0x46535750u
#define PWSF_HEADER_SIZE 16u
#define PWSF_ENTRY_SIZE 8u
#define PWSF_VARIANTS 2u
#define PWSF_FRAMES 8u

/* Forecast icon blob (tools/build_icons.py): five 12x12 mockup grids at
 * 2 px/cell (24x24 RGBA PNG), white-accent set first, row-accent set after.
 * The controller submits one PNG per hourly/multi-day row image bind. */
extern const uint8_t _binary_icons_bin_start[] asm("_binary_icons_bin_start");
extern const uint8_t _binary_icons_bin_end[] asm("_binary_icons_bin_end");

#define PWIC_MAGIC 0x43495750u
#define PWIC_HEADER_SIZE 12u
#define PWIC_ENTRY_SIZE 8u
#define PWIC_COUNT 16u
/* Blob order: 0-4 white-accent (sun, cloud, rain, snow, storm),
 * 5-9 row-accent variants of the same five, 10-12 Home metric-row glyphs
 * (drop/wind/gauge, round-6), 13-15 Details chip glyphs (eye/uv/raindrop,
 * round-8). Indices are append-only so earlier slots stay stable. */
#define PWIC_SUN 0u
#define PWIC_CLOUD 1u
#define PWIC_RAIN 2u
#define PWIC_SNOW 3u
#define PWIC_STORM 4u
#define PWIC_ROW_BASE 5u
#define PWIC_EYE 13u
#define PWIC_UV 14u
#define PWIC_RAINDROP 15u

/* UI-owned published state (copied in the notify callback; read by the UI
 * task and the skyline timer). A single mutex guards the small structs;
 * copies are short and never block on I/O. */
typedef struct {
    bool has_snapshot;      /* A snapshot has been published. */
    bool stale;             /* Show the stale indicator. */
    bool has_error;         /* Last attempt failed. */
    bool is_day;            /* Day variant of the skyline. */
    pw_state_id_t state;    /* Skyline state id. */
    char condition[32];     /* Condition text (e.g. "Light rain"). */
    char city[64];          /* City display name (resolved or code). */
    pw_weather_snapshot_t snapshot; /* Published copy (only read when valid). */
} ui_published_t;

static ui_published_t s_published;
static SemaphoreHandle_t s_publish_lock;

struct app_weather_ui {
    esp_gsp_handle_t ui;
    /* Skyline playback. */
    void *skyline_timer;
    uint32_t frame_index;   /* Next frame to submit within the variant. */
    uint32_t frames_submitted;
    uint8_t last_state;     /* Last submitted state (0xFF = none). */
    bool last_day;
    /* Overlay / navigation state. */
    uint8_t overlay;        /* 0 none, 1 wifi, 2 city, 3 details, 4 system. */
    uint8_t wind_variant;   /* 0 compass, 1 gusts, 2 history. */
    uint16_t page;
    /* Vertical swipe detection (pointer observer; render task only). */
    bool swipe_tracking;
    int32_t swipe_x0, swipe_y0;
    int32_t swipe_x, swipe_y;
    /* Brightness (System page). `brightness` is the session value shown by
     * the slider (boot prefilled from vibe_prefs/brightness, fallback 80);
     * the applied panel value also folds in Auto Dim at Night (23:00-07:00
     * local) and is pushed through the sink registered at create. The dim
     * itself is session-only and never persisted (spec). */
    uint8_t brightness;
    bool autodim_on;
    bool night_dim;         /* Last applied night-dim state (edge-detect). */
    void (*brightness_sink)(uint8_t percent); /* NULL in sim/device-unset. */
    /* Wi-Fi scan results (copied from app_network when the overlay opens). */
    void *scan_timer;       /* Render-task poll for a completed scan. */
    void *connect_timer;    /* Render-task poll for the connect result. */
    esp_gsp_list_t scan_list; /* Wi-Fi scan list handle (bound once at create). */
    pw_net_scan_result_t scan[PW_NET_SCAN_MAX];
    size_t scan_count;
    uint16_t scan_selected; /* SSID index selected for password entry. */
    bool password_entered;  /* Keyboard attached to wifi_pass. */
    bool scan_pending;      /* A scan is in flight; poll for its generation. */
    uint32_t scan_gen_shown; /* Last scan generation rendered into the list. */
    uint8_t scan_poll_ticks; /* Poll budget before giving up on a scan. */
    char city_code[64];     /* City code most recently applied. */
    /* Forecast icon submission cache (render task): the icon slot of the
     * last submitted row per page, so a 2 Hz tick only re-submits on change. */
    uint8_t hourly_icon_slot;  /* Last hourly row submitted (0xFF = none). */
    uint8_t daily_icon_slot;   /* Last multi-day row submitted (0xFF = none). */
    /* Details sun arc (round-8): the marker position is driven by the
     * snapshot's real sunrise/sunset (daily.sunrise/sunset, city-local
     * minutes). `sun_last_min` memoizes the last minute-of-day the
     * marker/labels were rendered so the 2 Hz tick only re-renders on a
     * change (INT_MIN = never rendered). */
    int sun_last_min;
    /* Clock keep-alive (round-7): on ESP-IDF an unsynced time(NULL) still
     * advances with uptime, so the round-6 "time(NULL) stationary" detection
     * never fired on the device. The displayed time is now driven by the
     * last anchored wall time plus monotonic elapsed whenever the device
     * clock is unsynced. `clock_anchor_ms` is the esp_timer_get_time() at
     * the last anchor; `clock_anchor_epoch_ms` the wall-clock epoch (ms)
     * at that anchor; `clock_frozen_ms` the elapsed ms since the anchor. */
    uint64_t clock_anchor_ms;        /* esp_timer_get_time() at the last anchor. */
    int64_t clock_anchor_epoch_ms;   /* Wall-clock epoch (ms) at the last anchor. */
    int year, month, day, hour, minute; /* Last shown wall-clock components. */
    uint32_t clock_frozen_ms;        /* Elapsed ms since the last anchor. */
    bool clock_valid;                /* A wall-clock time has been shown at least once. */
    esp_gsp_err_t last_error;
};

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static void remember_error(struct app_weather_ui *ui, esp_gsp_err_t err)
{
    if (err != ESP_GSP_OK) {
        ui->last_error = err;
    }
}

/* Wi-Fi overlay status line ("Connecting...", "Connect failed", "" = idle).
 * Sits beside the overlay title so it stays visible while the keyboard is
 * shown. Shared by the connect kick, the result poll and overlay_open. */
static void wifi_status_set(struct app_weather_ui *app, const char *text)
{
    remember_error(app, gsp_weather_wifi_status_set_text(app->ui, text));
}

/* ------------------------------------------------------------------ */
/* brightness / auto dim (System page)                                 */
/* ------------------------------------------------------------------ */

/* Auto Dim window: 23:00-07:00 local (spec). The snapshot carries the local
 * hour; without a snapshot the night dim stays off. */
static bool night_hour(int hour)
{
    return hour >= 23 || hour < 7;
}

/* Re-derive the slider label and push the panel value (session brightness,
 * dimmed at night when the toggle is on). Render task only: called from the
 * slider handler and the skyline tick. The sink may be NULL (sim preview, or
 * device before main.c registers one) — the label still updates. */
static void brightness_apply(struct app_weather_ui *app, bool night)
{
    char label[8];
    snprintf(label, sizeof(label), "%u%%", (unsigned)app->brightness);
    remember_error(app, gsp_weather_system_brightness_set_text(app->ui, label));
    const uint8_t applied =
        (app->autodim_on && night) ? (uint8_t)(app->brightness / 2) : app->brightness;
    if (app->brightness_sink != NULL) {
        app->brightness_sink(applied);
    }
}

/* Slider commit: the slider widget delivers the authored value (10..100) in
 * `arg` on release/value events; clamp and apply. The widget is the single
 * source of the track position, so no geometry mapping is needed here. */
static void brightness_commit(struct app_weather_ui *app, int32_t value)
{
    if (value < 10 || value > 100) {
        return;
    }
    const uint8_t pct = (uint8_t)value;
    if (pct == app->brightness) {
        return;
    }
    app->brightness = pct;
    brightness_apply(app, app->night_dim);
}

/* Auto Dim toggle: the widget owns the checked state (the framework flips it
 * on click); read it back, persist it and re-derive the panel value. */
static void autodim_toggle(struct app_weather_ui *app)
{
    bool checked = false;
    if (gsp_weather_autodim_toggle_widget_get_checked(app->ui, &checked) != ESP_GSP_OK) {
        return; /* Widget unavailable: keep the previous state. */
    }
    app->autodim_on = checked;
    (void)pw_autodim_set(checked ? 1 : 0); /* The toggle persists; the dim is session-only. */
    remember_error(app, gsp_weather_autodim_label_set_text(app->ui, checked ? "ON" : "OFF"));
    brightness_apply(app, app->night_dim);
}

/* The blob header is little-endian on every supported target. */
static uint32_t pwsf_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint16_t pwsf_u16(const uint8_t *p)
{
    return (uint16_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8));
}

static const uint8_t *frames_blob(void)
{
    const uint8_t *blob = _binary_frames_bin_start;
    if (pwsf_u32(blob) != PWSF_MAGIC || blob[4] != 1) {
        return NULL;
    }
    return blob;
}

/* Copy frame (state, day, i) out of the blob. Returns false when the blob
 * is malformed or the index is out of range. */
static bool frame_copy(const struct app_weather_ui *ui, pw_state_id_t state,
                       bool day, uint32_t i, uint8_t *out, size_t cap,
                       size_t *out_size)
{
    const uint8_t *blob = frames_blob();
    if (blob == NULL || state >= PW_STATE_COUNT || i >= PWSF_FRAMES) {
        return false;
    }
    const uint16_t states = pwsf_u16(blob + 6);
    const uint16_t variants = pwsf_u16(blob + 8);
    const uint16_t frames = pwsf_u16(blob + 10);
    if (states != PW_STATE_COUNT || variants != PWSF_VARIANTS ||
        frames != PWSF_FRAMES) {
        ESP_LOGE(TAG, "frame blob geometry mismatch");
        return false;
    }
    /* Blob contract (tools/build_frame_blob.py): variant slot 0 = day,
     * slot 1 = night. Round-10 shipped this inverted (night art at noon);
     * tests/test_skyline_blob.py pins both sides of the contract. */
    const uint32_t entry = ((uint32_t)state * variants + (day ? 0 : 1)) * frames + i;
    const uint32_t base = PWSF_HEADER_SIZE + entry * PWSF_ENTRY_SIZE;
    const uint32_t offset = pwsf_u32(blob + base);
    const uint32_t size = pwsf_u16(blob + base + 4);
    if (offset + size > (uint32_t)(_binary_frames_bin_end - _binary_frames_bin_start)) {
        return false;
    }
    if (size > cap) {
        return false;
    }
    memcpy(out, blob + offset, size);
    *out_size = size;
    return true;
}

/* Submit one frame to the skyline image bind. */
static void skyline_submit(struct app_weather_ui *ui, pw_state_id_t state,
                           bool day, uint32_t i)
{
    /* Sized for an uncompressed 480x480 RGB565 frame plus PNG overhead; the
     * blob holds small PNGs, but the generous cap stays in external RAM so
     * internal .dram0.bss is never at risk (PSRAM is a hard requirement of
     * this product's GSP configuration). */
    static EXT_RAM_BSS_ATTR uint8_t frame[480 * 480 * 2 + 4096];
    size_t size = 0;
    if (!frame_copy(ui, state, day, i, frame, sizeof(frame), &size)) {
        return;
    }
    const esp_gsp_err_t err =
        esp_gsp_set_image(ui->ui, GSP_WEATHER_BIND_SKYLINE, frame, size);
    remember_error(ui, err);
    if (err == ESP_GSP_OK) {
        ui->frame_index = i + 1;
        ui->frames_submitted++;
        ui->last_state = (uint8_t)state;
        ui->last_day = day;
    }
}

/* ------------------------------------------------------------------ */
/* forecast icons                                                      */
/* ------------------------------------------------------------------ */

static const uint8_t *icons_blob(void)
{
    const uint8_t *blob = _binary_icons_bin_start;
    if (pwsf_u32(blob) != PWIC_MAGIC || blob[4] != 1 ||
        pwsf_u16(blob + 6) != PWIC_COUNT) {
        return NULL;
    }
    return blob;
}

/* Copy icon `idx` out of the blob. Returns false when the blob is malformed
 * or the index is out of range. */
static bool icon_copy(uint32_t idx, uint8_t *out, size_t cap, size_t *out_size)
{
    const uint8_t *blob = icons_blob();
    if (blob == NULL || idx >= PWIC_COUNT) {
        return false;
    }
    const uint32_t base = PWIC_HEADER_SIZE + idx * PWIC_ENTRY_SIZE;
    const uint32_t offset = pwsf_u32(blob + base);
    const uint16_t size = pwsf_u16(blob + base + 4);
    if (offset + size > (uint32_t)(_binary_icons_bin_end - _binary_icons_bin_start)) {
        return false;
    }
    if (size > cap) {
        return false;
    }
    memcpy(out, blob + offset, size);
    *out_size = size;
    return true;
}

/* Map a WMO weather code onto the icon set. The five mockup families cover
 * the WMO groups used by the forecast client (see state_condition());
 * -1/unknown falls back to cloud. */
static uint32_t wmo_to_icon(int16_t code)
{
    if (code < 0) { /* Only absent/unknown falls back; 0 is clear (round-12
                     * guard fix, mirrors wmo_condition). */
        return PWIC_CLOUD;
    }
    if (code <= 3) {
        return PWIC_SUN;      /* clear / mainly clear */
    }
    if (code <= 48) {
        return PWIC_CLOUD;    /* overcast, fog, haze, drizzle */
    }
    if (code <= 67) {
        return PWIC_RAIN;     /* rain, freezing rain */
    }
    if (code <= 77) {
        return PWIC_SNOW;     /* snow, snow grains */
    }
    if (code <= 82) {
        return PWIC_RAIN;     /* rain showers */
    }
    if (code <= 86) {
        return PWIC_SNOW;     /* snow showers */
    }
    return PWIC_STORM;        /* thunder */
}

/* Submit one icon PNG to a row image bind. `bind` is the generated
 * GSP_WEATHER_BIND_<name> id of the slot. */
static void icon_submit(struct app_weather_ui *app, uint16_t bind, uint32_t icon)
{
    static EXT_RAM_BSS_ATTR uint8_t png[512];
    size_t size = 0;
    if (!icon_copy(icon, png, sizeof(png), &size)) {
        return;
    }
    remember_error(app, esp_gsp_set_image(app->ui, bind, png, size));
}

static void publish_read(ui_published_t *out);

/* Refresh the six hourly and five multi-day row icons from the published
 * snapshot. Called from the 2 Hz tick; only the row whose icon changed is
 * re-submitted (a row keeps one image bind per slot). */
static void forecast_icons_tick(struct app_weather_ui *app)
{
    ui_published_t pub;
    publish_read(&pub);
    if (!pub.has_snapshot) {
        return;
    }
    const size_t hn = pub.snapshot.hourly_count;
    const uint8_t hslot = (uint8_t)(hn > 0 ? hn - 1 : 0);
    if (hslot != app->hourly_icon_slot) {
        app->hourly_icon_slot = hslot;
        static const uint16_t binds[6] = {
            GSP_WEATHER_BIND_HOURLY_ICON_0, GSP_WEATHER_BIND_HOURLY_ICON_1, GSP_WEATHER_BIND_HOURLY_ICON_2,
            GSP_WEATHER_BIND_HOURLY_ICON_3, GSP_WEATHER_BIND_HOURLY_ICON_4, GSP_WEATHER_BIND_HOURLY_ICON_5,
        };
        for (uint8_t i = 0; i < 6; i++) {
            const uint32_t icon = i < hn
                                      ? wmo_to_icon(pub.snapshot.hourly[i].weather_code) + PWIC_ROW_BASE
                                      : PWIC_CLOUD + PWIC_ROW_BASE;
            icon_submit(app, binds[i], icon);
        }
    }
    const size_t dn = pub.snapshot.daily_count;
    const uint8_t dslot = (uint8_t)(dn > 0 ? dn - 1 : 0);
    if (dslot != app->daily_icon_slot) {
        app->daily_icon_slot = dslot;
        static const uint16_t binds[5] = {
            GSP_WEATHER_BIND_DAILY_ICON_0, GSP_WEATHER_BIND_DAILY_ICON_1, GSP_WEATHER_BIND_DAILY_ICON_2,
            GSP_WEATHER_BIND_DAILY_ICON_3, GSP_WEATHER_BIND_DAILY_ICON_4,
        };
        for (uint8_t i = 0; i < 5; i++) {
            const uint32_t icon = i < dn
                                      ? wmo_to_icon(pub.snapshot.daily[i].weather_code) + PWIC_ROW_BASE
                                      : PWIC_CLOUD + PWIC_ROW_BASE;
            icon_submit(app, binds[i], icon);
        }
    }
}

/* Submit the three Details chip glyphs (round-8). Called once from create():
 * the scene placeholders are white, the runtime submits the accent glyphs.
 * The glyphs are static (visibility/UV/precipitation), not snapshot-driven,
 * so there is nothing to re-render on a data update. */
static void chip_icons_submit(struct app_weather_ui *app)
{
    static const uint16_t binds[3] = {
        GSP_WEATHER_BIND_CHIP_ICON_DETAILS_VIS,
        GSP_WEATHER_BIND_CHIP_ICON_DETAILS_UV,
        GSP_WEATHER_BIND_CHIP_ICON_DETAILS_PRECIP,
    };
    static const uint32_t icons[3] = {PWIC_EYE, PWIC_UV, PWIC_RAINDROP};
    for (uint8_t i = 0; i < 3; i++) {
        icon_submit(app, binds[i], icons[i]);
    }
}

/* ------------------------------------------------------------------ */
/* Details sun arc (round-8)                                          */
/* ------------------------------------------------------------------ */

/* Format a minute-of-day as "HH:MM" into `out` (size `cap`). */
static void format_hhmm(char *out, size_t cap, int minute_of_day)
{
    if (minute_of_day < 0) {
        minute_of_day = 0;
    }
    if (minute_of_day > 23 * 60 + 59) {
        minute_of_day = 23 * 60 + 59;
    }
    snprintf(out, cap, "%02d:%02d", minute_of_day / 60, minute_of_day % 60);
}

/* Render the sun arc for the snapshot's current time: the sunrise/sunset
 * labels, the daylight duration and the marker position along the arc.
 *
 * The arc geometry mirrors gen_scene.py build_details(): a semicircle of
 * pixel dots around the panel-local center (104, 140) with radii 78x66,
 * deg 0 at the east horizon and 180 at the west horizon. The day fraction
 * is (now - sunrise) / (sunset - sunrise) clamped to [0, 1]; before sunrise
 * or after sunset the marker parks at the corresponding horizon end (the
 * skyline art carries the night look then).
 *
 * Without usable sunrise/sunset (NaN — e.g. a cached snapshot written
 * before the fields existed) the arc keeps its scene defaults and this is
 * a no-op. `minute` is the shown city-local minute-of-day; the caller only
 * calls this when the minute changed. */
static void sun_arc_render(struct app_weather_ui *app,
                           const pw_weather_snapshot_t *s, int minute)
{
    if (isnan(s->sunrise_min) || isnan(s->sunset_min)) {
        return; /* No real data: keep the authored defaults. */
    }
    const float rise = s->sunrise_min;
    const float set = s->sunset_min;
    if (set - rise < 1.0f) {
        return; /* Degenerate day: nothing meaningful to place. */
    }
    char buf[16];
    format_hhmm(buf, sizeof(buf), (int)lroundf(rise));
    remember_error(app, gsp_weather_sun_rise_set_text(app->ui, buf));
    format_hhmm(buf, sizeof(buf), (int)lroundf(set));
    remember_error(app, gsp_weather_sun_set_set_text(app->ui, buf));
    const int daylight = (int)lroundf(set - rise);
    snprintf(buf, sizeof(buf), "%dh %02dm", daylight / 60, daylight % 60);
    remember_error(app, gsp_weather_sun_duration_set_text(app->ui, buf));

    /* Marker position: fraction along the day, clamped to the arc ends. */
    float frac = ((float)minute - rise) / (set - rise);
    if (frac < 0.0f) {
        frac = 0.0f;
    }
    if (frac > 1.0f) {
        frac = 1.0f;
    }
    const float deg = frac * 180.0f;
    const float rad = (float)deg * 3.14159265358979f / 180.0f;
    /* Same ellipse as the arc dots: x = 104 - 78 cos, y = 140 - 66 sin. */
    const int ax = 104 - (int)lroundf(78.0f * cosf(rad));
    const int ay = 140 - (int)lroundf(66.0f * sinf(rad));
    /* The marker is authored as a 14x14 container at the 110-deg position;
     * center it on (ax, ay) like the generator does (sx - 7, sy - 7). */
    remember_error(app, esp_gsp_component_set_position(app->ui,
                                                        GSP_WEATHER_OBJ_KEY_SUN_MARKER,
                                                        ax - 7, ay - 7));
}

/* Publish the published copy under the lock (notify-callback context). */
static void publish(struct app_weather_ui *ui, const ui_published_t *next)
{
    (void)ui;
    if (s_publish_lock == NULL) {
        s_publish_lock = xSemaphoreCreateMutex();
    }
    if (s_publish_lock != NULL) {
        xSemaphoreTake(s_publish_lock, portMAX_DELAY);
    }
    s_published = *next;
    if (s_publish_lock != NULL) {
        xSemaphoreGive(s_publish_lock);
    }
}

/* Copy the published state (any task). */
static void publish_read(ui_published_t *out)
{
    if (s_publish_lock != NULL) {
        xSemaphoreTake(s_publish_lock, portMAX_DELAY);
    }
    *out = s_published;
    if (s_publish_lock != NULL) {
        xSemaphoreGive(s_publish_lock);
    }
}

/* The controller's city code is written by the render task (city_save_code)
 * and read by the notify context (on_scheduler_state); the publish lock
 * guards it like the published structs (AGENTS.md cross-task rule). The lock
 * exists from the first publish() in create(), before any other task can
 * reach these paths. Callers keep the existing size contracts: writes fit
 * city_code[64], reads cap at `cap`. */
static void city_code_write(struct app_weather_ui *ui, const char *code)
{
    if (s_publish_lock != NULL) {
        xSemaphoreTake(s_publish_lock, portMAX_DELAY);
    }
    memcpy(ui->city_code, code, strlen(code) + 1);
    if (s_publish_lock != NULL) {
        xSemaphoreGive(s_publish_lock);
    }
}

static void city_code_read(const struct app_weather_ui *ui, char *out, size_t cap)
{
    if (s_publish_lock != NULL) {
        xSemaphoreTake(s_publish_lock, portMAX_DELAY);
    }
    snprintf(out, cap, "%s", ui->city_code);
    if (s_publish_lock != NULL) {
        xSemaphoreGive(s_publish_lock);
    }
}

/* ------------------------------------------------------------------ */
/* text formatting                                                     */
/* ------------------------------------------------------------------ */

static const char *state_condition(pw_state_id_t state, bool is_day)
{
    (void)is_day;
    /* The manifest descriptions are the condition text; keep them short. */
    static const char *const conditions[PW_STATE_COUNT] = {
        "Clear sky", "Mainly clear", "Partly cloudy", "Overcast", "Fog",
        "Haze", "Drizzle", "Freezing drizzle", "Light rain", "Rain",
        "Heavy rain", "Freezing rain", "Light snow", "Snow", "Heavy snow",
        "Snow showers", "Rain showers", "Heavy rain showers", "Thunderstorm",
        "Thunderstorm, hail",
    };
    if (state >= PW_STATE_COUNT) {
        return "";
    }
    return conditions[state];
}

/* ------------------------------------------------------------------ */
/* skyline tick                                                        */
/* ------------------------------------------------------------------ */

/* ASCII-uppercase a copied string into `out` (size `cap`). The date line's
 * city suffix follows the scene's uppercase style; non-ASCII bytes (e.g.
 * "ã") pass through so UTF-8 names stay renderable by the font charset. */
static void str_upper_ascii(char *out, const char *in, size_t cap)
{
    size_t i = 0;
    for (; in[i] != '\0' && i + 1 < cap; i++) {
        out[i] = (char)((in[i] >= 'a' && in[i] <= 'z') ? in[i] - 32 : in[i]);
    }
    out[i] = '\0';
}

/* Refresh the Home clock/date/updated labels. Time source (round-5 fix):
 * the NTP-synced device clock when it is past PW_SCHED_CLOCK_MIN_EPOCH,
 * otherwise the snapshot's city-local observation time (timezone=auto, so
 * the API timestamps are local wall time). Before ANY snapshot exists the
 * labels keep their scene defaults instead of showing a wrong date. The
 * date line carries the resolved city, so a city change updates it (the
 * old code only ever wrote the date from the frozen default). The 2 Hz
 * skyline tick is the only clock available in the controller. */
static void clock_tick(struct app_weather_ui *app)
{
    ui_published_t pub;
    publish_read(&pub);

    /* Round-7 keep-alive: on ESP-IDF an unsynced time(NULL) still advances
     * with uptime, so the display is driven by the last anchored wall time
     * plus monotonic elapsed whenever the device clock is unsynced. A real
     * NTP sync (time(NULL) past PW_SCHED_CLOCK_MIN_EPOCH) re-anchors and
     * wins. */
    const uint64_t now_ms = (uint64_t)esp_timer_get_time() / 1000;
    const time_t now = time(NULL);
    const bool synced = now >= PW_SCHED_CLOCK_MIN_EPOCH;

    int year, month, day, hour, minute, wday;
    struct tm tm_local;
    bool have_time = false;
    if (synced) {
        /* Round-9 fix: the firmware never sets TZ (no tz database), so the
         * old localtime_r() rendered UTC — the device showed a clock hours
         * off from the configured city (the host sim masked it because the
         * host TZ matched the city). Convert with the city's
         * utc_offset_seconds (the forecast runs with timezone=auto) using
         * UTC-civil math — deterministic on host and device alike. Without
         * a snapshot the offset is unknown; 0 (UTC) matches the old
         * best-effort fallback. */
        const time_t local_t = (time_t)((int64_t)now +
                                        (pub.has_snapshot
                                             ? pub.snapshot.utc_offset_seconds
                                             : 0));
        if (gmtime_r(&local_t, &tm_local) != NULL) {
            year = tm_local.tm_year + 1900;
            month = tm_local.tm_mon + 1;
            day = tm_local.tm_mday;
            hour = tm_local.tm_hour;
            minute = tm_local.tm_min;
            wday = tm_local.tm_wday; /* Sunday-indexed; the table below matches. */
            have_time = true;
            /* Synced clock: keep the anchor aligned with the real wall clock so
             * a later loss of sync continues from the true time. */
            app->clock_anchor_ms = now_ms;
            app->clock_anchor_epoch_ms = (int64_t)now * 1000;
            app->clock_frozen_ms = 0;
        }
    } else if (app->clock_valid) {
        /* Unsynced: advance the last anchored wall time by the monotonic
         * elapsed delta since that anchor (integer calendar math, no tz
         * database). */
        app->clock_frozen_ms += (uint32_t)(now_ms - app->clock_anchor_ms);
        app->clock_anchor_ms = now_ms;
        int64_t epoch = app->clock_anchor_epoch_ms / 1000 +
                        (int64_t)(app->clock_frozen_ms / 1000);
        int64_t days = epoch / 86400;
        int64_t rem = epoch % 86400;
        if (rem < 0) {
            rem += 86400;
            days -= 1;
        }
        /* Civil-from-days inverse (Hinnant). */
        days += 719468;
        const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
        const int64_t doe = days - era * 146097;
        const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        const int64_t y = yoe + era * 400;
        const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const int64_t mp = (5 * doy + 2) / 153;
        const int64_t d = doy - (153 * mp + 2) / 5 + 1;
        const int64_t m = mp + (mp < 10 ? 3 : -9);
        year = (int)(y + (m <= 2 ? 1 : 0));
        month = (int)m;
        day = (int)d;
        hour = (int)(rem / 3600);
        minute = (int)((rem % 3600) / 60);
        wday = (int)((pw_days_from_civil(year, month, day) + 3) % 7);
        have_time = true;
    } else if (pub.has_snapshot) {
        /* Unsynced clock: fall back to the snapshot's city-local
         * observation time (timezone=auto) and derive the weekday with the
         * shared helper (Monday-indexed). */
        year = pub.snapshot.year;
        month = pub.snapshot.month;
        day = pub.snapshot.day;
        hour = pub.snapshot.hour;
        minute = pub.snapshot.minute;
        static const int mon0_to_sun[] = {1, 2, 3, 4, 5, 6, 0};
        wday = mon0_to_sun[pw_weekday_mon0(year, month, day)];
        have_time = year >= 1970;
    }
    if (!have_time) {
        return; /* No time source yet: keep the scene defaults. */
    }
    /* Remember the shown time as the keep-alive anchor. The synced branch
     * above already anchored; the snapshot path anchors the shown
     * city-local time so the unsynced keep-alive advances from it. */
    app->year = year;
    app->month = month;
    app->day = day;
    app->hour = hour;
    app->minute = minute;
    if (!synced && !app->clock_valid) {
        app->clock_anchor_ms = now_ms;
        app->clock_anchor_epoch_ms =
            (int64_t)pw_days_from_civil(year, month, day) * 86400000 +
            (int64_t)hour * 3600000 + (int64_t)minute * 60000;
        app->clock_frozen_ms = 0;
    }
    app->clock_valid = true;

    char buf[64];
    snprintf(buf, sizeof(buf), "%02d:%02d", hour, minute);
    remember_error(app, gsp_weather_home_clock_set_text(app->ui, buf));

    static const char *const wdays[] = {"SUN", "MON", "TUE", "WED", "THU",
                                        "FRI", "SAT"};
    static const char *const months[] = {"JAN", "FEB", "MAR", "APR", "MAY",
                                         "JUN", "JUL", "AUG", "SEP", "OCT",
                                         "NOV", "DEC"};
    if (pub.city[0] != '\0') {
        /* Date line buffer: 3+2+3+1+2+2+3 (fixed) + city (<= 63) + NUL. */
        char date[96];
        char city_up[PW_LOCATION_NAME_MAX];
        str_upper_ascii(city_up, pub.city, sizeof(city_up));
        snprintf(date, sizeof(date), "%s, %s %02d  ·  %s", wdays[wday],
                 months[(month - 1) % 12], day, city_up);
        remember_error(app, gsp_weather_home_date_set_text(app->ui, date));
    } else {
        snprintf(buf, sizeof(buf), "%s, %s %02d", wdays[wday],
                 months[(month - 1) % 12], day);
        remember_error(app, gsp_weather_home_date_set_text(app->ui, buf));
    }

    /* "Updated": prefer the wall-clock fetch stamp (meaningful only once
     * the device clock is synced), else the snapshot's own observation
     * time. The snapshot path needs no timezone math: its fields are
     * already city-local (same values as the clock/date above). */
    if (pub.has_snapshot && pub.snapshot.fetched_at >= PW_SCHED_CLOCK_MIN_EPOCH) {
        /* Round-9: same TZ fix as the clock above — fetched_at is a real
         * UTC epoch, so add the city offset and use UTC-civil math
         * (localtime_r() rendered UTC because TZ is never set). */
        struct tm tm_fetched;
        const time_t local_t =
            (time_t)(pub.snapshot.fetched_at + pub.snapshot.utc_offset_seconds);
        if (gmtime_r(&local_t, &tm_fetched) != NULL) {
            snprintf(buf, sizeof(buf), "Updated %02d:%02d", tm_fetched.tm_hour,
                     tm_fetched.tm_min);
            remember_error(app, gsp_weather_home_updated_set_text(app->ui, buf));
        }
    } else if (pub.has_snapshot) {
        /* The snapshot's own observation stamp (city-local), NOT the live
         * shown time: "Updated" must stay at the fetch time while the clock
         * keeps ticking past it. */
        snprintf(buf, sizeof(buf), "Updated %02d:%02d", pub.snapshot.hour,
                 pub.snapshot.minute);
        remember_error(app, gsp_weather_home_updated_set_text(app->ui, buf));
    }
}

static void skyline_tick(esp_gsp_handle_t ui, void *user_ctx)
{
    struct app_weather_ui *app = user_ctx;
    ui_published_t pub;
    publish_read(&pub);
    clock_tick(app);
    forecast_icons_tick(app);
    if (!pub.has_snapshot) {
        return;
    }
    /* Round-10: day/night comes from the LIVE city-local clock, not the
     * snapshot flag. The scheduler restamps the flag only on fetch
     * boundaries, and a stalled poll froze the whole screen on a 01:40
     * night snapshot at 08:00 (device round 10). While the wall clock is
     * synced, recompute with the scheduler's own window helper (the single
     * source of truth for [06:00, 18:00)); while unsynced, keep the flag
     * the data already carries — exactly like the scheduler core. */
    const bool synced = time(NULL) >= PW_SCHED_CLOCK_MIN_EPOCH;
    const bool day = synced
                         ? pw_sched_is_day((int64_t)time(NULL),
                                           pub.snapshot.utc_offset_seconds)
                         : pub.is_day;
    /* Auto Dim edge: re-derive the panel value only when the night window
     * flips (the 2 Hz tick is the only clock available in the controller).
     * Round-10: the live day flag and shown local hour replace the frozen
     * snapshot pair, so a stale snapshot cannot dim the panel at 08:00. */
    const bool night = day ? false : night_hour(app->hour);
    if (night != app->night_dim) {
        app->night_dim = night;
        brightness_apply(app, night);
    }
    /* The state id is day/night-aware (clear-sky art differs); recompute it
     * from the live flag so the skyline variant and its art always agree. */
    const pw_state_id_t state = (pw_state_id_t)pw_weather_state_from_code(
        pub.snapshot.weather_code, day, pub.snapshot.visibility_m);
    if (app->last_state != (uint8_t)state || app->last_day != day) {
        /* State changed: restart at frame 0 of the new variant. */
        app->frame_index = 0;
    }
    skyline_submit(app, state, day, app->frame_index % PWSF_FRAMES);
    /* Sun arc (round-8): re-render only when the shown city-local minute
     * changes (the 2 Hz tick is the only clock here; clock_tick already
     * resolved the shown time into app->hour/minute). */
    const int minute_of_day = app->hour * 60 + app->minute;
    if (minute_of_day != app->sun_last_min) {
        app->sun_last_min = minute_of_day;
        sun_arc_render(app, &pub.snapshot, minute_of_day);
    }
}

/* ------------------------------------------------------------------ */
/* overlay handling                                                    */
/* ------------------------------------------------------------------ */

#define OVERLAY_NONE 0
#define OVERLAY_WIFI 1
#define OVERLAY_CITY 2
#define OVERLAY_DETAILS 3
#define OVERLAY_SYSTEM 4

/* Defined below (page-flow paging toggle used by overlay_open/close). */
static void flow_set_paging(struct app_weather_ui *app, bool enabled);

/* Show or hide the shared on-screen keyboard. The keyboard composite itself
 * carries no runtime visibility property (gspc rejects dynamic visible for
 * keyboards), so it lives inside the kb_layer container, which is toggled
 * here — the same pattern the component benchmarks use. The keyboard is
 * attached to an input bind only while an overlay is open. */
static void keyboard_set_visible(struct app_weather_ui *app, bool visible)
{
    remember_error(app, gsp_weather_kb_layer_set_visible(app->ui, visible));
}

static void overlay_close(struct app_weather_ui *app)
{
    switch (app->overlay) {
    case OVERLAY_WIFI:
        remember_error(app, gsp_weather_wifi_overlay_set_visible(app->ui, false));
        break;
    case OVERLAY_CITY:
        remember_error(app, gsp_weather_city_overlay_set_visible(app->ui, false));
        break;
    case OVERLAY_DETAILS:
        remember_error(app, gsp_weather_details_set_visible(app->ui, false));
        /* Details closed: hand horizontal swipes back to the page_flow. */
        flow_set_paging(app, true);
        break;
    case OVERLAY_SYSTEM:
        remember_error(app, gsp_weather_system_set_visible(app->ui, false));
        break;
    default:
        break;
    }
    app->overlay = OVERLAY_NONE;
    /* Detach the keyboard whenever an overlay closes. */
    remember_error(app, esp_gsp_keyboard_attach(app->ui,
                                                GSP_WEATHER_ACT_ID_ONSCREEN_KEYBOARD_KEY,
                                                ESP_GSP_KEYBOARD_NONE));
    keyboard_set_visible(app, false);
    app->password_entered = false;
}

/* Row binder for the Wi-Fi scan list (render-task context). Fills each
 * recycled row with "SSID  (rssi dBm)" from the controller's scan cache; the
 * cache is only mutated by wifi_scan_refresh on the UI task, so the binder
 * reads it without additional locking (list reconciliation is render-task
 * owned, per esp_gsp.h). */
static gsp_err_t wifi_scan_row_bind(esp_gsp_handle_t gsp, esp_gsp_row_t row,
                                    uint32_t item_index, void *user_ctx)
{
    struct app_weather_ui *app = (struct app_weather_ui *)user_ctx;
    if (item_index >= app->scan_count) {
        return GSP_ERR_INVALID_ARG;
    }
    const pw_net_scan_result_t *r = &app->scan[item_index];
    char text[56];
    snprintf(text, sizeof(text), "%s  (%d dBm)", r->ssid, (int)r->rssi);
    return esp_gsp_row_text(gsp, row, text) == ESP_GSP_OK ? GSP_OK
                                                          : GSP_ERR_UNSUPPORTED;
}

static void wifi_scan_refresh(struct app_weather_ui *app)
{
    app->scan_count = pw_net_scan_copy(app->scan, PW_NET_SCAN_MAX);
    app->scan_selected = 0;
    /* The list handle is bound once at create and stays valid until the UI
     * is destroyed; data changes go through set_total/refresh, never a
     * rebind (esp_gsp.h list contract). */
    remember_error(app, esp_gsp_list_set_total(app->ui, app->scan_list,
                                               (uint32_t)app->scan_count));
    remember_error(app, esp_gsp_list_refresh(app->ui, app->scan_list));
    if (app->scan_count > 0) {
        remember_error(app, gsp_weather_wifi_scan_set_selected(app->ui, 0));
    }
}

/* Kick an async scan and arm the render-task poll. The generation is sampled
 * before starting so a completion (gen++) is distinguishable from cached
 * results. No-op beyond the sample when the station cannot scan (e.g. it is
 * currently associated): the cached list simply stays. */
static void wifi_scan_kick(struct app_weather_ui *app)
{
    app->scan_gen_shown = pw_net_scan_generation();
    if (pw_net_scan_start() == ESP_OK) {
        app->scan_pending = true;
        app->scan_poll_ticks = 0;
    }
}

/* Render-task poll: refresh the scan list when a new scan completes (the
 * generation advanced), or stop after a bounded budget. Gated to the Wi-Fi
 * overlay, so it is inert the rest of the time. */
static void scan_tick(esp_gsp_handle_t ui, void *user_ctx)
{
    struct app_weather_ui *app = user_ctx;
    (void)ui;
    if (app->overlay != OVERLAY_WIFI || !app->scan_pending) {
        return;
    }
    if (pw_net_scan_generation() != app->scan_gen_shown) {
        wifi_scan_refresh(app);
        app->scan_gen_shown = pw_net_scan_generation();
        app->scan_pending = false;
    } else if (++app->scan_poll_ticks >= 30) { /* ~12 s at 400 ms */
        app->scan_pending = false;
    }
}

/* Render-task poll for the Wi-Fi connect result (pw_wifi_connect.h): on
 * success the worker already persisted the credentials, so close the overlay
 * and resume the scheduler; on failure show a retryable status (the overlay
 * and keyboard stay open for a corrected retry). Runs regardless of the
 * overlay state: a connect may succeed after the user closed the overlay. */
static void connect_tick(esp_gsp_handle_t ui, void *user_ctx)
{
    struct app_weather_ui *app = user_ctx;
    (void)ui;
    switch (pw_wifi_connect_state()) {
    case PW_WIFI_CONN_OK:
        pw_wifi_connect_consume();
        wifi_status_set(app, "");
        if (app->overlay == OVERLAY_WIFI) {
            overlay_close(app);
        }
        (void)pw_scheduler_task_retry();
        break;
    case PW_WIFI_CONN_FAIL:
        pw_wifi_connect_consume();
        if (app->overlay == OVERLAY_WIFI) {
            wifi_status_set(app, "Connect failed");
        }
        break;
    default:
        break; /* IDLE/PENDING/RUNNING: the kick already showed the status. */
    }
}

/* Page-flow paging is disabled while Details is open so a horizontal swipe
 * there cycles the wind variant without also paging the flow behind it
 * (round-6). The flow authors `enabled: true` (gen_scene.py), which exposes
 * the runtime enabled property esp_gsp_component_set_enabled toggles. */
static void flow_set_paging(struct app_weather_ui *app, bool enabled)
{
    remember_error(app, esp_gsp_component_set_enabled(app->ui,
                                                       GSP_WEATHER_OBJ_KEY_FLOW,
                                                       enabled));
}

static void overlay_open(struct app_weather_ui *app, uint8_t overlay)
{
    overlay_close(app);
    switch (overlay) {
    case OVERLAY_WIFI:
        remember_error(app, gsp_weather_wifi_overlay_set_visible(app->ui, true));
        /* Clear any status left by a previous attempt; reflect an attempt
         * that is still in flight from a previous overlay session. While
         * the station is associated no scan can run (driver limitation),
         * so say so instead of showing a silently empty list (round-5). */
        if (pw_wifi_connect_state() != PW_WIFI_CONN_IDLE) {
            wifi_status_set(app, "Connecting...");
        } else if (pw_net_is_connected()) {
            wifi_status_set(app, "Connected — scan needs disconnect");
        } else {
            wifi_status_set(app, "");
        }
        wifi_scan_refresh(app);   /* Show any cached results immediately. */
        wifi_scan_kick(app);      /* Start a fresh scan; poll refreshes it. */
        break;
    case OVERLAY_CITY:
        remember_error(app, gsp_weather_city_overlay_set_visible(app->ui, true));
        /* Attach the shared keyboard to the city field: one keyboard instance
         * bound to the active input context (ledger ruling). */
        remember_error(app, esp_gsp_keyboard_attach(app->ui,
                                                     GSP_WEATHER_ACT_ID_ONSCREEN_KEYBOARD_KEY,
                                                     GSP_WEATHER_BIND_CITY_INPUT));
        keyboard_set_visible(app, true);
        break;
    case OVERLAY_DETAILS:
        remember_error(app, gsp_weather_details_set_visible(app->ui, true));
        /* Details owns horizontal swipes (wind-variant cycle); stop the
         * page_flow behind it from paging too (round-6). */
        flow_set_paging(app, false);
        break;
    case OVERLAY_SYSTEM:
        remember_error(app, gsp_weather_system_set_visible(app->ui, true));
        break;
    default:
        break;
    }
    app->overlay = overlay;
}

/* ------------------------------------------------------------------ */
/* events                                                              */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* vertical swipe navigation (pointer observer)                        */
/* ------------------------------------------------------------------ */

/* Defined below (wind panel section); the Details swipe cycle calls it. */
static void wind_variant_set(struct app_weather_ui *app, uint8_t variant);

/* A vertical gesture must travel at least a fifth of the screen and clearly
 * dominate the horizontal axis, so taps, slider drags and page_flow swipes
 * never trigger a page exit. */
#define PW_SWIPE_MIN_PX 96
/* Horizontal gesture minimum on Details (wind-variant cycling). The Details
 * layer blocks scene swipes (gen_scene.py), so a horizontal-dominant
 * release there can only mean the wind panel cycle (DESIGN-NOTES decision
 * 2: compass -> gusts -> history, in place). Direction mapping (round-9,
 * device-verified): left-swipe (dx < 0) = next, matching the paging flow's
 * swipe convention; the round-5 assumption was inverted on the device. */
#define PW_SWIPE_H_MIN_PX 64

/* Release evaluation for a tracked pointer sequence (render task). */
static void vertical_swipe_nav(struct app_weather_ui *app, int32_t dy, int32_t dx)
{
    /* Details: a horizontal-dominant swipe cycles the wind variants. The
     * vertical rules below still dismiss the page (unchanged behavior). */
    if (app->overlay == OVERLAY_DETAILS && abs(dx) >= PW_SWIPE_H_MIN_PX &&
        abs(dx) * 2 >= abs(dy) * 3) {
        const uint8_t next = (uint8_t)((app->wind_variant + (dx < 0 ? 1u : 2u)) % 3);
        wind_variant_set(app, next);
        return;
    }
    if (abs(dy) < PW_SWIPE_MIN_PX || abs(dy) * 2 < abs(dx) * 3) {
        return;
    }
    /* Device-observed: the pointer Y axis runs opposite to physical up here, so
     * a physical up-swipe yields dy > 0. Invert to keep the intended mapping
     * (up -> Details, down -> System). Re-verify across screen rotations. */
    const bool up = dy > 0;
    switch (app->overlay) {
    case OVERLAY_NONE: {
        /* PageFlow page changes emit no event, so the cached app->page goes
         * stale (sim-observed: it stayed 0 while the hourly page was showing,
         * which let a vertical swipe open Details from a non-Home page). Query
         * the live page at decision time and fail closed if it cannot be
         * confirmed; sync the read snapshot on success. */
        uint16_t live_page;
        if (esp_gsp_page_flow_get_page(app->ui, GSP_WEATHER_OBJ_KEY_FLOW,
                                       &live_page) != ESP_GSP_OK) {
            return;
        }
        app->page = live_page;
        /* Vertical exits live on Home only (approved navigation model:
         * Hourly/Multi-Day stay horizontal). */
        if (live_page != 0) {
            return;
        }
        overlay_open(app, up ? OVERLAY_DETAILS : OVERLAY_SYSTEM);
        break;
    }
    case OVERLAY_DETAILS:
        overlay_close(app); /* Either direction dismisses, as the old chips did. */
        break;
    case OVERLAY_SYSTEM:
        /* User ruling 2026-12-23 (supersedes the 2026-12-21 design note
         * "System swipe up -> Details"): both vertical swipes on System
         * return Home; Details is reached from Home only. */
        overlay_close(app);
        break;
    default:
        break; /* Wi-Fi/City: the overlay and keyboard own the gesture. */
    }
}

/* Pointer observer (render task, immediately before gesture routing): track
 * one pointer sequence and evaluate it on release. destroy() clears it. */
static void pointer_sample(esp_gsp_handle_t ui, int32_t x, int32_t y, bool pressed,
                           void *user_ctx)
{
    struct app_weather_ui *app = user_ctx;
    (void)ui;
    if (!pressed) {
        if (!app->swipe_tracking) {
            return;
        }
        app->swipe_tracking = false;
        vertical_swipe_nav(app, app->swipe_y - app->swipe_y0,
                           app->swipe_x - app->swipe_x0);
        return;
    }
    if (!app->swipe_tracking) {
        app->swipe_tracking = true;
        app->swipe_x0 = app->swipe_x = x;
        app->swipe_y0 = app->swipe_y = y;
        return;
    }
    app->swipe_x = x;
    app->swipe_y = y;
}

static void wind_variant_set(struct app_weather_ui *app, uint8_t variant)
{
    remember_error(app, gsp_weather_wind_compass_set_visible(app->ui, variant == 0));
    remember_error(app, gsp_weather_wind_gusts_set_visible(app->ui, variant == 1));
    remember_error(app, gsp_weather_wind_history_set_visible(app->ui, variant == 2));
    static const uint32_t active = 0x22D3EE;
    static const uint32_t inactive = 0x465060;
    for (uint8_t i = 0; i < 3; i++) {
        const uint32_t color = (i == variant) ? active : inactive;
        switch (i) {
        case 0:
            remember_error(app, gsp_weather_wind_dot_0_set_color_rgb888(app->ui, color));
            break;
        case 1:
            remember_error(app, gsp_weather_wind_dot_1_set_color_rgb888(app->ui, color));
            break;
        default:
            remember_error(app, gsp_weather_wind_dot_2_set_color_rgb888(app->ui, color));
            break;
        }
    }
    app->wind_variant = variant;
}

/* Kick the selected scan entry's connection on the worker task. Shared by the
 * Wi-Fi connect button and the keyboard's DONE key. The blocking attempt
 * (up to PW_NET_CONNECT_TIMEOUT_MS) must never run on the render task; the
 * worker persists the credentials only after success and connect_tick
 * consumes the result. */
static void wifi_connect_selected(struct app_weather_ui *app)
{
    char password[65];
    if (app->scan_selected >= app->scan_count) {
        return;
    }
    if (pw_wifi_connect_state() != PW_WIFI_CONN_IDLE) {
        return; /* An attempt is in flight; the status line shows it. */
    }
    if (esp_gsp_keyboard_text(app->ui, password, sizeof(password)) != ESP_GSP_OK) {
        return;
    }
    const esp_err_t err =
        pw_wifi_connect_request(app->scan[app->scan_selected].ssid, password);
    memset(password, 0, sizeof(password)); /* The worker owns the copy now. */
    if (err != ESP_OK) {
        return; /* Busy or invalid: a visible retry path stays open. */
    }
    wifi_status_set(app, "Connecting...");
}

/* Persist a non-empty city code from the keyboard buffer. Shared by the city
 * save button and the keyboard's DONE key. */
static void city_save_code(struct app_weather_ui *app)
{
    char code[64];
    if (esp_gsp_keyboard_text(app->ui, code, sizeof(code)) != ESP_GSP_OK ||
        code[0] == '\0') {
        return;
    }
    (void)pw_city_code_set(code);
    city_code_write(app, code);
    overlay_close(app);
    (void)pw_scheduler_task_set_city_code(code);
}

static void event_call(struct app_weather_ui *app, const esp_gsp_event_t *event)
{
    switch (event->action_id) {
    case GSP_WEATHER_ACT_ID_OPEN_WIFI:
        overlay_open(app, OVERLAY_WIFI);
        break;
    case GSP_WEATHER_ACT_ID_OPEN_CITY:
        overlay_open(app, OVERLAY_CITY);
        break;
    case GSP_WEATHER_ACT_ID_NAV_DETAILS:
        overlay_open(app, OVERLAY_DETAILS);
        break;
    case GSP_WEATHER_ACT_ID_WIFI_RESCAN:
        /* A scan cannot run while associated; mirror the overlay-open
         * status so RESCAN is never a silent no-op (round-5). */
        if (pw_net_is_connected() &&
            pw_wifi_connect_state() == PW_WIFI_CONN_IDLE) {
            wifi_status_set(app, "Connected — scan needs disconnect");
        } else {
            wifi_scan_kick(app);
        }
        break;
    case GSP_WEATHER_ACT_ID_WIFI_CANCEL:
        overlay_close(app);
        break;
    case GSP_WEATHER_ACT_ID_CITY_CANCEL:
        overlay_close(app);
        break;
    case GSP_WEATHER_ACT_ID_WIFI_CONNECT:
        wifi_connect_selected(app);
        break;
    case GSP_WEATHER_ACT_ID_WIFI_SELECT: {
        /* A scan row was tapped: select it and attach the keyboard. */
        if (event->item < app->scan_count) {
            app->scan_selected = (uint16_t)event->item;
            remember_error(app, gsp_weather_wifi_scan_set_selected(app->ui,
                                                                   event->item));
            /* Round-9: name the tapped network in the password box (the
             * authored "SSID" placeholder never identified it). */
            remember_error(app, gsp_weather_wifi_ssid_label_set_text(
                                    app->ui, app->scan[event->item].ssid));
            remember_error(app, gsp_weather_wifi_pass_box_set_visible(app->ui, true));
            remember_error(app, esp_gsp_keyboard_attach(app->ui,
                                                        GSP_WEATHER_ACT_ID_ONSCREEN_KEYBOARD_KEY,
                                                        GSP_WEATHER_BIND_WIFI_PASS));
            keyboard_set_visible(app, true);
            app->password_entered = true;
        }
        break;
    }
    case GSP_WEATHER_ACT_ID_CITY_SAVE:
        city_save_code(app);
        break;
    case GSP_WEATHER_ACT_ID_ONSCREEN_KEYBOARD_KEY:
        /* The framework routes only the keyboard's DONE key here (character
         * keys and DEL stay in the edit buffer); DONE confirms whichever
         * input context is active (ledger ruling). */
        if (app->overlay == OVERLAY_WIFI && app->password_entered) {
            wifi_connect_selected(app);
        } else if (app->overlay == OVERLAY_CITY) {
            city_save_code(app);
        }
        break;
    case GSP_WEATHER_ACT_ID_AUTODIM_TOGGLE:
        autodim_toggle(app);
        break;
    case GSP_WEATHER_ACT_ID_BRIGHTNESS_TOUCH:
        brightness_commit(app, (int32_t)event->arg);
        break;
    case GSP_WEATHER_ACT_ID_WIND_V0:
        wind_variant_set(app, 0);
        break;
    case GSP_WEATHER_ACT_ID_WIND_V1:
        wind_variant_set(app, 1);
        break;
    case GSP_WEATHER_ACT_ID_WIND_V2:
        wind_variant_set(app, 2);
        break;
    default:
        break;
    }
}

static void event_handler(esp_gsp_handle_t ui, const esp_gsp_event_t *event,
                          void *user_ctx)
{
    struct app_weather_ui *app = user_ctx;
    if (event == NULL) {
        return;
    }
    if (event->type == ESP_GSP_EVENT_CALL) {
        event_call(app, event);
        return;
    }
    if (event->type == ESP_GSP_EVENT_SCENE_CHANGED) {
        /* Navigation settled: remember the page for swipe gating. */
        uint16_t page = app->page;
        if (esp_gsp_page_flow_get_page(ui, GSP_WEATHER_OBJ_KEY_FLOW, &page) == ESP_GSP_OK) {
            app->page = page;
        }
        return;
    }
}

/* ------------------------------------------------------------------ */
/* lifecycle                                                           */
/* ------------------------------------------------------------------ */

esp_gsp_err_t app_weather_ui_create(esp_gsp_handle_t ui,
                                    app_weather_ui_handle_t *out_handle)
{
    if (!out_handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    *out_handle = NULL;
    if (!ui) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_weather_ui *app = calloc(1, sizeof(*app));
    if (!app) {
        return ESP_GSP_ERR_NO_MEM;
    }
    app->ui = ui;
    app->last_state = 0xFF;
    app->hourly_icon_slot = 0xFF; /* force the first forecast_icons_tick submit */
    app->daily_icon_slot = 0xFF;
    app->sun_last_min = INT_MIN; /* force the first sun-arc render */
    /* Brightness: session value prefilled from the Vibe preference (fallback
     * 80); the Auto Dim toggle restores its persisted state. The panel sink
     * is registered by the composition root (main.c) after display init. */
    uint32_t pref = PW_BRIGHTNESS_FALLBACK;
    (void)pw_brightness_get(&pref);
    app->brightness = (uint8_t)(pref > 100u ? 100u : pref);
    uint8_t autodim = 0;
    (void)pw_autodim_get(&autodim);
    app->autodim_on = (autodim == 1);
    /* Details chip glyphs (round-8): submit the accent icons once at create
     * so they are live from the first frame (the scene placeholders are
     * white). */
    chip_icons_submit(app);
    /* The connect worker owns the blocking station attempt; it must exist
     * before any Wi-Fi event can request a connection. */
    if (pw_wifi_connect_init() != ESP_OK) {
        free(app);
        return ESP_GSP_ERR_NO_MEM;
    }
    app->skyline_timer = esp_gsp_timer_create(ui, 500, skyline_tick, app);
    if (!app->skyline_timer) {
        free(app);
        return ESP_GSP_ERR_NO_MEM;
    }
    app->scan_timer = esp_gsp_timer_create(ui, 400, scan_tick, app);
    if (!app->scan_timer) {
        (void)esp_gsp_timer_delete(ui, app->skyline_timer);
        free(app);
        return ESP_GSP_ERR_NO_MEM;
    }
    app->connect_timer = esp_gsp_timer_create(ui, 400, connect_tick, app);
    if (!app->connect_timer) {
        (void)esp_gsp_timer_delete(ui, app->scan_timer);
        (void)esp_gsp_timer_delete(ui, app->skyline_timer);
        free(app);
        return ESP_GSP_ERR_NO_MEM;
    }
    /* Bind the Wi-Fi scan list once; the handle stays valid until the UI is
     * destroyed (a list without a runtime row template cannot be bound —
     * the scene authors more items than visible rows for this reason). */
    app->scan_list = esp_gsp_list_bind_component(ui, GSP_WEATHER_OBJ_KEY_WIFI_SCAN,
                                                 wifi_scan_row_bind, app);
    if (app->scan_list == ESP_GSP_LIST_NONE) {
        (void)esp_gsp_timer_delete(ui, app->connect_timer);
        (void)esp_gsp_timer_delete(ui, app->scan_timer);
        (void)esp_gsp_timer_delete(ui, app->skyline_timer);
        (void)pw_wifi_connect_shutdown();
        free(app);
        return ESP_GSP_ERR_NOT_SUPPORTED;
    }
    esp_gsp_err_t err = esp_gsp_on_event(ui, event_handler, app);
    if (err != ESP_GSP_OK) {
        (void)esp_gsp_timer_delete(ui, app->connect_timer);
        (void)esp_gsp_timer_delete(ui, app->scan_timer);
        (void)esp_gsp_timer_delete(ui, app->skyline_timer);
        (void)pw_wifi_connect_shutdown();
        free(app);
        return err;
    }
    /* Vertical swipe navigation observes every pointer sample before gesture
     * routing; it only acts on vertical-dominant releases (see pointer_sample). */
    err = esp_gsp_set_pointer_observer(ui, pointer_sample, app);
    if (err != ESP_GSP_OK) {
        (void)esp_gsp_on_event(ui, NULL, NULL);
        (void)esp_gsp_timer_delete(ui, app->connect_timer);
        (void)esp_gsp_timer_delete(ui, app->scan_timer);
        (void)esp_gsp_timer_delete(ui, app->skyline_timer);
        (void)pw_wifi_connect_shutdown();
        free(app);
        return err;
    }
    /* Initial published state: no snapshot yet; the placeholder skyline
     * (clear_day frame 0) is compiled into the bundle. */
    publish(app, &(ui_published_t){0});
    /* Sync the slider widget, the Auto Dim pill and the panel value to the
     * restored state (the widget value bind carries the track position). */
    remember_error(app, gsp_weather_system_brightness_slider_set_value(app->ui,
                                                                       (int32_t)app->brightness));
    remember_error(app, gsp_weather_autodim_toggle_widget_set_checked(app->ui,
                                                                      app->autodim_on));
    remember_error(app, gsp_weather_autodim_label_set_text(app->ui,
                                                           app->autodim_on ? "ON" : "OFF"));
    brightness_apply(app, false);
    *out_handle = app;
    return ESP_GSP_OK;
}

esp_gsp_err_t app_weather_ui_read(app_weather_ui_handle_t handle,
                                  app_weather_ui_snapshot_t *out_snapshot)
{
    if (!handle || !out_snapshot) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    *out_snapshot = (app_weather_ui_snapshot_t){
        .frames_submitted = handle->frames_submitted,
        .skyline_state = handle->last_state,
        .skyline_day = handle->last_day,
        .overlay = handle->overlay,
        .page = handle->page,
        .last_error = handle->last_error,
    };
    memcpy(out_snapshot->city_code, handle->city_code, sizeof(out_snapshot->city_code));
    return ESP_GSP_OK;
}

void app_weather_ui_set_brightness_sink(app_weather_ui_handle_t handle,
                                        void (*sink)(uint8_t percent))
{
    if (!handle) {
        return;
    }
    handle->brightness_sink = sink;
}

esp_gsp_err_t app_weather_ui_destroy(app_weather_ui_handle_t *handle)
{
    if (!handle) {
        return ESP_GSP_ERR_INVALID_ARG;
    }
    struct app_weather_ui *app = *handle;
    if (!app) {
        return ESP_GSP_OK;
    }
    esp_gsp_err_t err = esp_gsp_on_event(app->ui, NULL, NULL);
    if (err != ESP_GSP_OK) {
        return err;
    }
    /* Detach the swipe observer before the controller state it references
     * is freed (same hygiene as the event callback). */
    err = esp_gsp_set_pointer_observer(app->ui, NULL, NULL);
    if (err != ESP_GSP_OK) {
        return err;
    }
    if (app->connect_timer) {
        err = esp_gsp_timer_delete(app->ui, app->connect_timer);
        if (err != ESP_GSP_OK) {
            return err;
        }
        app->connect_timer = NULL;
    }
    if (app->scan_timer) {
        err = esp_gsp_timer_delete(app->ui, app->scan_timer);
        if (err != ESP_GSP_OK) {
            return err;
        }
        app->scan_timer = NULL;
    }
    if (app->skyline_timer) {
        err = esp_gsp_timer_delete(app->ui, app->skyline_timer);
        if (err != ESP_GSP_OK) {
            return err;
        }
        app->skyline_timer = NULL;
    }
    /* Best effort: events are detached and the polls are gone, so no new
     * request can start; the worker never references this controller and may
     * still be draining an attempt (see pw_wifi_connect.h). */
    (void)pw_wifi_connect_shutdown();
    free(app);
    *handle = NULL;
    return ESP_GSP_OK;
}

/* Normalize an angle in degrees into [0, 360). Plain arithmetic (no libm) so
 * the same source links in both the ESP-IDF firmware and the sim native
 * backend, which does not link libm. */
static float normalize_deg(float deg)
{
    while (deg >= 360.0f) {
        deg -= 360.0f;
    }
    while (deg < 0.0f) {
        deg += 360.0f;
    }
    return deg;
}

/* 8-point compass abbreviation for a meteorological (FROM) direction in
 * degrees. Returns NULL for NaN so callers can skip the update. */
static const char *wind_direction_label(float deg)
{
    static const char *const kPoints[] = {"N", "NE", "E", "SE",
                                          "S", "SW", "W", "NW"};
    if (isnan(deg)) {
        return NULL;
    }
    int idx = (int)(normalize_deg(deg + 22.5f) / 45.0f);
    if (idx >= 8) {
        idx = 0; /* Rounding edge at exactly 360°. */
    }
    return kPoints[idx];
}

/* Short condition text for a forecast point's WMO code (Hourly/Multi-Day
 * rows). Mirrors the WMO grouping of wmo_to_icon(); "" for absent codes.
 * Round-9: the clear family reads "Clear" at night — "Sunny" made no sense
 * on the night hours the user reported. */
static const char *wmo_condition(int16_t code, bool is_day)
{
    if (code < 0) { /* Only the absent sentinel (-1) is blank; 0 is Clear
                     * sky and maps with 1-3 (round-12 guard fix). */
        return "";
    }
    if (code <= 3) {
        return is_day ? "Sunny" : "Clear";
    }
    if (code <= 48) {
        return "Cloudy";
    }
    if (code <= 67) {
        return "Rain";
    }
    if (code <= 77) {
        return "Snow";
    }
    if (code <= 82) {
        return "Showers";
    }
    if (code <= 86) {
        return "Snow showers";
    }
    return "Storm";
}

/* 0-100 precipitation probability from a mm/hour rate (Hourly rows): the
 * mockup shows chunky precip bars, so a light 0.1 mm/h rate maps to ~10%. */
static int precip_pop_percent(float mm_per_hour)
{
    if (isnan(mm_per_hour) || mm_per_hour <= 0.0f) {
        return 0;
    }
    int pct = (int)(mm_per_hour * 100.0f);
    if (pct > 100) {
        pct = 100;
    }
    return pct;
}

void app_weather_ui_on_scheduler_state(app_weather_ui_handle_t handle,
                                       pw_sched_state_t state, bool has_error,
                                       int64_t retry_delay_ms)
{
    (void)retry_delay_ms;
    struct app_weather_ui *app = handle;
    if (!app) {
        return;
    }
    /* Notify-callback context: read the scheduler snapshot here (the only
     * safe context) and publish a copy for the UI task. */
    const pw_scheduler_t *sch = pw_scheduler_task_instance();
    if (sch == NULL) {
        return;
    }
    ui_published_t pub = {0};
    pub.has_error = has_error;
    pub.stale = pw_scheduler_is_stale(sch);
    const pw_weather_snapshot_t *snap = pw_scheduler_get_snapshot(sch);
    if (snap != NULL) {
        pub.has_snapshot = true;
        pub.is_day = pw_scheduler_get_is_day(sch);
        pub.state = pw_weather_state_from_code(snap->weather_code, pub.is_day,
                                               snap->visibility_m);
        snprintf(pub.condition, sizeof(pub.condition), "%s",
                 state_condition(pub.state, pub.is_day));
        /* Display city (round-5 fix): prefer the RESOLVED location name so
         * the home date line and System row follow a city change; the raw
         * code (e.g. "lat,lng") is only a fallback while resolving. */
        char name[PW_LOCATION_NAME_MAX]; /* 64 = city_code size. */
        pw_scheduler_city_name_get(sch, name, sizeof(name));
        if (name[0] == '\0') {
            city_code_read(app, name, sizeof(name));
        }
        snprintf(pub.city, sizeof(pub.city), "%s", name);
        pub.snapshot = *snap;
    }
    publish(app, &pub);

    /* Render the published copy (cheap text setters; the render task queues
     * them). The skyline timer picks up the new state on its next tick. */
    if (pub.has_snapshot) {
        const pw_weather_snapshot_t *s = &pub.snapshot;
        char buf[64]; /* Sized for the widest copied field (pub.city). */
        if (!isnan(s->temperature_c)) {
            snprintf(buf, sizeof(buf), "%.0f°", (double)s->temperature_c);
            remember_error(app, gsp_weather_home_temp_set_text(app->ui, buf));
        }
        snprintf(buf, sizeof(buf), "%s", pub.condition);
        remember_error(app, gsp_weather_home_condition_set_text(app->ui, buf));
        /* Round-9: keep the shadow duplicate in sync (a stale shadow
         * peeked out when the text length changed). */
        remember_error(app,
                       gsp_weather_home_condition_shadow_set_text(app->ui, buf));
        if (!isnan(s->feels_like_c)) {
            snprintf(buf, sizeof(buf), "Feels like %.0f°",
                     (double)s->feels_like_c);
            remember_error(app, gsp_weather_home_feels_set_text(app->ui, buf));
            remember_error(app,
                           gsp_weather_home_feels_shadow_set_text(app->ui, buf));
        }
        /* User ruling 2026-12-23: the metric row carries a legend label
         * under each value, so the value never repeats the metric name
         * ("Wind 10 km/h" -> "10 km/h"); the humidity cell is 90 px wide
         * and clipped with the prefix. NaN keeps the scene default. */
        if (!isnan(s->humidity_pct)) {
            snprintf(buf, sizeof(buf), "%.0f%%", (double)s->humidity_pct);
            remember_error(app, gsp_weather_home_humidity_set_text(app->ui, buf));
        }
        if (!isnan(s->wind_speed_kmh)) {
            snprintf(buf, sizeof(buf), "%.0f km/h", (double)s->wind_speed_kmh);
            remember_error(app, gsp_weather_home_wind_set_text(app->ui, buf));
        }
        /* Details compass: the needle points downwind (where the wind blows
         * TO); wind_direction_deg is meteorological (FROM), so add 180°.
         * Round-7: the needle is a raster-line image rotated around the ring
         * center (image rotation property, 0 deg = up/north, clockwise,
         * range [-180, 180]); the native needle widget did not align with
         * the ring on the device. */
        if (!isnan(s->wind_direction_deg)) {
            float downwind = normalize_deg(s->wind_direction_deg + 180.0f);
            int32_t rot = (int32_t)(downwind + 0.5f);
            if (rot > 180) {
                rot -= 360;
            }
            remember_error(app, gsp_weather_wind_needle_set_rotation(
                                  app->ui, rot));
            const char *dir = wind_direction_label(s->wind_direction_deg);
            if (dir != NULL) {
                remember_error(app, gsp_weather_details_wind_dir_set_text(
                                     app->ui, dir));
            }
        }
        if (!isnan(s->wind_speed_kmh)) {
            snprintf(buf, sizeof(buf), "%.0f km/h", (double)s->wind_speed_kmh);
            remember_error(app, gsp_weather_details_wind_set_text(app->ui, buf));
        }
        if (!isnan(s->pressure_hpa)) {
            snprintf(buf, sizeof(buf), "%.0f hPa", (double)s->pressure_hpa);
            remember_error(app, gsp_weather_home_pressure_set_text(app->ui, buf));
        }
        /* Live Wi-Fi state for the System row (round-5 fix: the scene's
         * dummy "Connected · MosaicoNet" string was never replaced).
         * Round-9: the row's status dot follows the same state. */
        const bool net_up = pw_net_is_connected();
        if (net_up) {
            char ssid[PW_NET_SSID_MAX];
            pw_net_ssid_get(ssid, sizeof(ssid));
            if (ssid[0] != '\0') {
                snprintf(buf, sizeof(buf), "Connected · %s", ssid);
            } else {
                snprintf(buf, sizeof(buf), "Connected");
            }
        } else {
            snprintf(buf, sizeof(buf), "Disconnected");
        }
        remember_error(app, gsp_weather_system_wifi_set_text(app->ui, buf));
        remember_error(app, gsp_weather_wifi_dot_set_color_rgb888(
                                app->ui, net_up ? 0x4ADE80 : 0x465060));
        snprintf(buf, sizeof(buf), "%s", pub.city);
        remember_error(app, gsp_weather_system_city_set_text(app->ui, buf));
        /* AQI chip (round-9): the design's promised runtime color is real
         * now. Label fg_color is not runtime-mutable in GSP, so three
         * stacked category labels carry the colors — the controller shows
         * the matching one and hides the others — and the chip background
         * tints to match. European-AQI bands map onto the design's three
         * buckets: <= 20 GOOD (green), 21-60 MODERATE (orange), > 60 POOR
         * (red). An invalid/absent AQI falls back to the green "AQI --"
         * placeholder so the chip never goes blank before the first fetch
         * (no fake numbers). All three labels start hidden in the scene:
         * gspc only emits set_visible for objects authored hidden:true.
         * Round-10 user ruling: the chip text is just "AQI XX" — the
         * category word overflowed the box; the bucket stays encoded in
         * the label color and the chip tint. */
        {
            static const uint32_t aqi_bgs[3] = {0x00321E, 0x332200, 0x33000A};
            static esp_err_t (*const aqi_text[3])(esp_gsp_handle_t,
                                                  const char *) = {
                gsp_weather_home_aqi_good_set_text,
                gsp_weather_home_aqi_moderate_set_text,
                gsp_weather_home_aqi_poor_set_text};
            static esp_err_t (*const aqi_vis[3])(esp_gsp_handle_t, bool) = {
                gsp_weather_home_aqi_good_set_visible,
                gsp_weather_home_aqi_moderate_set_visible,
                gsp_weather_home_aqi_poor_set_visible};
            const bool have_aqi = s->aqi_valid && s->aqi_european >= 0;
            const int bucket = !have_aqi   ? 0
                               : s->aqi_european <= 20 ? 0
                               : s->aqi_european <= 60 ? 1
                                                       : 2;
            if (have_aqi) {
                snprintf(buf, sizeof(buf), "AQI %d", (int)s->aqi_european);
            } else {
                snprintf(buf, sizeof(buf), "AQI --");
            }
            for (int i = 0; i < 3; i++) {
                remember_error(app, aqi_vis[i](app->ui, i == bucket));
                if (i == bucket) {
                    remember_error(app, aqi_text[i](app->ui, buf));
                }
            }
            remember_error(app, gsp_weather_aqi_btn_set_color_rgb888(
                                    app->ui, aqi_bgs[bucket]));
        }
        /* Details bottom chips (round-9): the value labels finally carry
         * their binds — real visibility (km), UV index and today's
         * precipitation sum replace the static mockup numbers. NaN keeps
         * the "--" placeholder. */
        if (!isnan(s->visibility_m)) {
            snprintf(buf, sizeof(buf), "%.0f km",
                     (double)s->visibility_m / 1000.0);
            remember_error(app, gsp_weather_details_vis_set_text(app->ui, buf));
        }
        if (!isnan(s->uv_index)) {
            snprintf(buf, sizeof(buf), "%.1f", (double)s->uv_index);
            remember_error(app, gsp_weather_details_uv_set_text(app->ui, buf));
        }
        if (s->daily_count > 0 && !isnan(s->daily[0].precipitation_sum_mm)) {
            snprintf(buf, sizeof(buf), "%.1f mm",
                     (double)s->daily[0].precipitation_sum_mm);
            remember_error(app,
                           gsp_weather_details_precip_set_text(app->ui, buf));
        }
        /* Details wind variants (round-9): the gust bars and the
         * wind-history chart are real data now (they were static mockup
         * art). Gusts: +1H/+2H/+3H on the 130 px track, full scale
         * 45 km/h (hourly[1..3]; hourly[0] is the current hour, already
         * shown by the details_wind readout). History: the next 8 hourly
         * wind speeds on the columns, full scale 50 km/h, growing up from
         * the y=122 baseline; an absent value collapses its bar (h=0). */
        {
            static esp_err_t (*const gust_w[3])(esp_gsp_handle_t, int32_t) = {
                gsp_weather_gust_bar_0_set_w, gsp_weather_gust_bar_1_set_w,
                gsp_weather_gust_bar_2_set_w};
            static esp_err_t (*const gust_text[3])(esp_gsp_handle_t,
                                                   const char *) = {
                gsp_weather_gust_label_0_set_text,
                gsp_weather_gust_label_1_set_text,
                gsp_weather_gust_label_2_set_text};
            static esp_err_t (*const hist_y[8])(esp_gsp_handle_t, int32_t) = {
                gsp_weather_hist_bar_0_set_y, gsp_weather_hist_bar_1_set_y,
                gsp_weather_hist_bar_2_set_y, gsp_weather_hist_bar_3_set_y,
                gsp_weather_hist_bar_4_set_y, gsp_weather_hist_bar_5_set_y,
                gsp_weather_hist_bar_6_set_y, gsp_weather_hist_bar_7_set_y};
            static esp_err_t (*const hist_h[8])(esp_gsp_handle_t, int32_t) = {
                gsp_weather_hist_bar_0_set_h, gsp_weather_hist_bar_1_set_h,
                gsp_weather_hist_bar_2_set_h, gsp_weather_hist_bar_3_set_h,
                gsp_weather_hist_bar_4_set_h, gsp_weather_hist_bar_5_set_h,
                gsp_weather_hist_bar_6_set_h, gsp_weather_hist_bar_7_set_h};
            const size_t gn = s->hourly_count > 1
                                  ? (s->hourly_count - 1 < 3 ? s->hourly_count - 1
                                                             : 3)
                                  : 0;
            for (size_t i = 0; i < gn; i++) {
                const float gust = s->hourly[i + 1].wind_gusts_kmh;
                if (isnan(gust)) {
                    continue; /* Keep the placeholder bar/label. */
                }
                int32_t w = (int32_t)(gust * 130.0f / 45.0f + 0.5f);
                if (w < 8) {
                    w = 8;
                }
                if (w > 130) {
                    w = 130;
                }
                remember_error(app, gust_w[i](app->ui, w));
                snprintf(buf, sizeof(buf), "%.0f km/h", (double)gust);
                remember_error(app, gust_text[i](app->ui, buf));
            }
            const size_t hn = s->hourly_count < PW_HOURLY_SLOTS
                                  ? s->hourly_count
                                  : PW_HOURLY_SLOTS;
            for (size_t i = 0; i < hn; i++) {
                const float spd = s->hourly[i].wind_speed_kmh;
                int32_t hgt = 0;
                if (!isnan(spd)) {
                    hgt = (int32_t)(spd * 90.0f / 50.0f + 0.5f);
                    if (hgt < 3) {
                        hgt = 3;
                    }
                    if (hgt > 90) {
                        hgt = 90;
                    }
                }
                remember_error(app, hist_y[i](app->ui, 122 - hgt));
                remember_error(app, hist_h[i](app->ui, hgt));
            }
        }
        /* Hourly rows: time / condition / precip bar+% / temp. hourly_count
         * starts at the current hour and runs forward (app_weather.h). */
        {
            static const uint16_t h_time[6] = {
                GSP_WEATHER_BIND_HOURLY_TIME_0, GSP_WEATHER_BIND_HOURLY_TIME_1, GSP_WEATHER_BIND_HOURLY_TIME_2,
                GSP_WEATHER_BIND_HOURLY_TIME_3, GSP_WEATHER_BIND_HOURLY_TIME_4, GSP_WEATHER_BIND_HOURLY_TIME_5};
            static const uint16_t h_cond[6] = {
                GSP_WEATHER_BIND_HOURLY_COND_0, GSP_WEATHER_BIND_HOURLY_COND_1, GSP_WEATHER_BIND_HOURLY_COND_2,
                GSP_WEATHER_BIND_HOURLY_COND_3, GSP_WEATHER_BIND_HOURLY_COND_4, GSP_WEATHER_BIND_HOURLY_COND_5};
            static const uint16_t h_pop[6] = {
                GSP_WEATHER_BIND_HOURLY_POP_0, GSP_WEATHER_BIND_HOURLY_POP_1, GSP_WEATHER_BIND_HOURLY_POP_2,
                GSP_WEATHER_BIND_HOURLY_POP_3, GSP_WEATHER_BIND_HOURLY_POP_4, GSP_WEATHER_BIND_HOURLY_POP_5};
            static const uint16_t h_temp[6] = {
                GSP_WEATHER_BIND_HOURLY_TEMP_0, GSP_WEATHER_BIND_HOURLY_TEMP_1, GSP_WEATHER_BIND_HOURLY_TEMP_2,
                GSP_WEATHER_BIND_HOURLY_TEMP_3, GSP_WEATHER_BIND_HOURLY_TEMP_4, GSP_WEATHER_BIND_HOURLY_TEMP_5};
            static esp_err_t (*const h_bar_set_w[6])(
                esp_gsp_handle_t, int32_t) = {
                gsp_weather_hourly_popbar_0_set_w, gsp_weather_hourly_popbar_1_set_w,
                gsp_weather_hourly_popbar_2_set_w, gsp_weather_hourly_popbar_3_set_w,
                gsp_weather_hourly_popbar_4_set_w, gsp_weather_hourly_popbar_5_set_w};
            const size_t n = s->hourly_count > 6 ? 6 : s->hourly_count;
            for (size_t i = 0; i < n; i++) {
                const pw_hourly_point_t *hp = &s->hourly[i];
                snprintf(buf, sizeof(buf), "%02d:00", (int)hp->hour);
                remember_error(app, esp_gsp_set_text(app->ui, h_time[i], buf));
                snprintf(buf, sizeof(buf), "%s",
                         wmo_condition(hp->weather_code, hp->is_day));
                remember_error(app, esp_gsp_set_text(app->ui, h_cond[i], buf));
                const int pct = precip_pop_percent(hp->precipitation_mm);
                snprintf(buf, sizeof(buf), "%d%%", pct);
                remember_error(app, esp_gsp_set_text(app->ui, h_pop[i], buf));
                if (!isnan(hp->temperature_c)) {
                    snprintf(buf, sizeof(buf), "%.0f°", (double)hp->temperature_c);
                    remember_error(app, esp_gsp_set_text(app->ui, h_temp[i], buf));
                }
                if (!isnan(hp->precipitation_mm)) {
                    remember_error(app, h_bar_set_w[i](app->ui, 150 * pct / 100));
                }
            }
        }
        /* Multi-Day rows: weekday / precip% / week-range bar / min-max labels.
         * daily_count starts today (app_weather.h). Weekdays come from the
         * shared pw_time.c helper (MON-indexed table); no timegm/timezone
         * dependency, host- and firmware-safe. */
        {
            static const char *const wdays[] = {"MON", "TUE", "WED", "THU",
                                                "FRI", "SAT", "SUN"};
            static const uint16_t d_day[5] = {
                GSP_WEATHER_BIND_DAILY_DAY_0, GSP_WEATHER_BIND_DAILY_DAY_1, GSP_WEATHER_BIND_DAILY_DAY_2,
                GSP_WEATHER_BIND_DAILY_DAY_3, GSP_WEATHER_BIND_DAILY_DAY_4};
            static const uint16_t d_pop[5] = {
                GSP_WEATHER_BIND_DAILY_POP_0, GSP_WEATHER_BIND_DAILY_POP_1, GSP_WEATHER_BIND_DAILY_POP_2,
                GSP_WEATHER_BIND_DAILY_POP_3, GSP_WEATHER_BIND_DAILY_POP_4};
            static const uint16_t d_lo[5] = {
                GSP_WEATHER_BIND_DAILY_LO_0, GSP_WEATHER_BIND_DAILY_LO_1, GSP_WEATHER_BIND_DAILY_LO_2,
                GSP_WEATHER_BIND_DAILY_LO_3, GSP_WEATHER_BIND_DAILY_LO_4};
            static const uint16_t d_hi[5] = {
                GSP_WEATHER_BIND_DAILY_HI_0, GSP_WEATHER_BIND_DAILY_HI_1, GSP_WEATHER_BIND_DAILY_HI_2,
                GSP_WEATHER_BIND_DAILY_HI_3, GSP_WEATHER_BIND_DAILY_HI_4};
            static esp_err_t (*const d_range_x[5])(esp_gsp_handle_t, int32_t) = {
                gsp_weather_daily_range_0_set_x, gsp_weather_daily_range_1_set_x,
                gsp_weather_daily_range_2_set_x, gsp_weather_daily_range_3_set_x,
                gsp_weather_daily_range_4_set_x};
            static esp_err_t (*const d_range_w[5])(esp_gsp_handle_t, int32_t) = {
                gsp_weather_daily_range_0_set_w, gsp_weather_daily_range_1_set_w,
                gsp_weather_daily_range_2_set_w, gsp_weather_daily_range_3_set_w,
                gsp_weather_daily_range_4_set_w};
            const size_t n = s->daily_count > 5 ? 5 : s->daily_count;
            /* Week range: map each day's min/max across the 5-day window.
             * The 120 px track starts at row-x 262; the bar keeps a 12 px
             * minimum so a single-day window stays visible. */
            float week_lo = NAN, week_hi = NAN;
            for (size_t i = 0; i < n; i++) {
                if (!isnan(s->daily[i].temperature_min_c) &&
                    (isnan(week_lo) || s->daily[i].temperature_min_c < week_lo)) {
                    week_lo = s->daily[i].temperature_min_c;
                }
                if (!isnan(s->daily[i].temperature_max_c) &&
                    (isnan(week_hi) || s->daily[i].temperature_max_c > week_hi)) {
                    week_hi = s->daily[i].temperature_max_c;
                }
            }
            const float span = (!isnan(week_lo) && !isnan(week_hi) &&
                                (week_hi - week_lo) > 0.5f)
                                   ? (week_hi - week_lo)
                                   : 1.0f;
            for (size_t i = 0; i < n; i++) {
                const pw_daily_point_t *dp = &s->daily[i];
                /* Shared proleptic-Gregorian weekday helper (pw_time.c;
                 * round-5 fix: the inlined formula here was wrong for
                 * every date — bad epoch constant, missing leap shift). */
                const int wday = pw_weekday_mon0(dp->year, dp->month, dp->day);
                snprintf(buf, sizeof(buf), "%s", wdays[wday]);
                remember_error(app, esp_gsp_set_text(app->ui, d_day[i], buf));
                /* Precipitation: sum mm/day -> a coarse 0-100% label. The
                 * forecast API does not return a daily probability; the
                 * mockup's % column is a scan aid, so map >=1 mm to a
                 * 10%-per-mm scale capped at 100%. */
                int pct = 0;
                if (!isnan(dp->precipitation_sum_mm)) {
                    pct = (int)(dp->precipitation_sum_mm * 10.0f);
                    if (pct > 100) {
                        pct = 100;
                    }
                }
                snprintf(buf, sizeof(buf), "%d%%", pct);
                remember_error(app, esp_gsp_set_text(app->ui, d_pop[i], buf));
                if (!isnan(dp->temperature_min_c)) {
                    snprintf(buf, sizeof(buf), "%.0f°",
                             (double)dp->temperature_min_c);
                    remember_error(app, esp_gsp_set_text(app->ui, d_lo[i], buf));
                }
                if (!isnan(dp->temperature_max_c)) {
                    snprintf(buf, sizeof(buf), "%.0f°",
                             (double)dp->temperature_max_c);
                    remember_error(app, esp_gsp_set_text(app->ui, d_hi[i], buf));
                }
                if (!isnan(dp->temperature_min_c) && !isnan(dp->temperature_max_c)) {
                    int off = (int)((dp->temperature_min_c - week_lo) / span * 120.0f + 0.5f);
                    int w = (int)((dp->temperature_max_c - dp->temperature_min_c) / span * 120.0f + 0.5f);
                    if (w < 12) {
                        w = 12;
                    }
                    if (off < 0) {
                        w += off;
                        off = 0;
                    }
                    if (off + w > 120) {
                        w = 120 - off;
                    }
                    remember_error(app, d_range_x[i](app->ui, 262 + off));
                    remember_error(app, d_range_w[i](app->ui, w));
                }
            }
        }
        remember_error(app, gsp_weather_home_stale_set_visible(app->ui, pub.stale));
    } else {
        remember_error(app, gsp_weather_home_temp_set_text(app->ui, "--°"));
        remember_error(app, gsp_weather_home_condition_set_text(app->ui, "--"));
    }
}
