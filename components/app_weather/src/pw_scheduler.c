// SPDX-License-Identifier: Apache-2.0
/* Poll scheduler core (Task 6): the app's runtime state machine
 *
 *   IDLE -> NEEDS_WIFI -> NEEDS_CITY -> RESOLVING -> POLLING -> STALE
 *
 * The core is pure logic — every outside-world operation (settings, Wi-Fi,
 * geocoding, forecast fetch, last-good cache, clock) arrives through the
 * injected pw_scheduler_ops_t table, so host tests drive it with a virtual
 * clock and scripted fakes (tests/host/app_scheduler_host_test.c) and the
 * device glue (src/pw_scheduler_task.c) wires the real components from
 * main/. The core owns no globals, allocates nothing and never logs.
 *
 * Timing contract: a successful poll re-arms after PW_SCHED_POLL_INTERVAL_MS
 * (20 minutes); failures back off exponentially from PW_SCHED_BACKOFF_START_MS
 * (5 minutes), doubling and capped at PW_SCHED_BACKOFF_MAX_MS (60 minutes),
 * while the last-good snapshot stays on screen (STALE). The glue turns the
 * published retry delay into a one-shot esp_timer; esp_timer is monotonic, so
 * the cadence is stable across NTP clock jumps.
 *
 * Day/night: the snapshot's utc_offset_seconds (the Open-Meteo response's
 * timezone, carried by Task 5's parser) plus the synced device clock decide
 * the skyline sheet variant — never the device UTC hour. Before the first
 * NTP sync the flag the data already carries is kept. */
#include "app_scheduler.h"

#include <string.h>

#define PW_SCHED_USER_CODE_MAX (PW_SCHED_CITY_CODE_MAX - 1) /* Bytes excl. NUL. */

static const char *const STATE_NAMES[] = {
    [PW_SCHED_IDLE] = "idle",
    [PW_SCHED_NEEDS_WIFI] = "needs_wifi",
    [PW_SCHED_NEEDS_CITY] = "needs_city",
    [PW_SCHED_RESOLVING] = "resolving",
    [PW_SCHED_POLLING] = "polling",
    [PW_SCHED_STALE] = "stale",
};

const char *pw_sched_state_name(pw_sched_state_t state)
{
    if ((unsigned)state > (unsigned)PW_SCHED_STALE) {
        return NULL;
    }
    return STATE_NAMES[state];
}

int64_t pw_sched_local_unix(int64_t now_utc, int32_t utc_offset_seconds)
{
    return now_utc + (int64_t)utc_offset_seconds;
}

bool pw_sched_is_day(int64_t now_utc, int32_t utc_offset_seconds)
{
    const int64_t local = pw_sched_local_unix(now_utc, utc_offset_seconds);
    int64_t hour = (local / 3600) % 24;
    if (hour < 0) {
        hour += 24;
    }
    return hour >= PW_SCHED_DAY_START_HOUR && hour < PW_SCHED_DAY_END_HOUR;
}

/* ---- state plumbing -------------------------------------------------------- */

static void publish(pw_scheduler_t *sch, pw_sched_state_t state, bool has_error,
                    int64_t retry_delay_ms)
{
    sch->state = state;
    sch->has_error = has_error;
    sch->retry_delay_ms = retry_delay_ms;
    if (sch->notify != NULL) {
        sch->notify(state, has_error, retry_delay_ms, sch->notify_ctx);
    }
}

/* Exponential backoff: 5 -> 10 -> 20 -> 40 -> 60 -> 60 ... (capped). The
 * step doubles after each failure and resets on the first success. */
static int64_t next_backoff(pw_scheduler_t *sch)
{
    int64_t delay = (sch->backoff_ms > 0) ? sch->backoff_ms : PW_SCHED_BACKOFF_START_MS;
    if (delay > PW_SCHED_BACKOFF_MAX_MS) {
        delay = PW_SCHED_BACKOFF_MAX_MS;
    }
    const int64_t doubled = delay * 2;
    sch->backoff_ms = (doubled > PW_SCHED_BACKOFF_MAX_MS) ? PW_SCHED_BACKOFF_MAX_MS : doubled;
    return delay;
}

/* Recompute the day/night flag for the instance snapshot at the current
 * clock. An unsynchronized clock (epoch below PW_SCHED_CLOCK_MIN_EPOCH,
 * i.e. before NTP has run) keeps the flag the data already carries. */
static void stamp_is_day(pw_scheduler_t *sch)
{
    const int64_t now = sch->ops->now_unix();
    if (now < PW_SCHED_CLOCK_MIN_EPOCH) {
        sch->is_day = sch->snapshot.is_day;
        return;
    }
    sch->is_day = pw_sched_is_day(now, sch->snapshot.utc_offset_seconds);
    sch->snapshot.is_day = sch->is_day;
}

/* Failure routing shared by every non-code failure (Wi-Fi connect, resolve
 * transport, fetch): show the last-good snapshot in STALE when any exists
 * (in-memory first, then the cache), otherwise keep retrying from
 * RESOLVING. Both arms back off; neither tight-loops. The cache lands in the
 * instance-owned scratch snapshot — the ~470 B struct must never live on the
 * task stack (projects/AGENTS.md 128 B rule; the 8 KB worker also runs the
 * HTTP/TLS/JSON/NVS chain deeper in). */
static esp_err_t route_failure(pw_scheduler_t *sch)
{
    if (!sch->have_snapshot) {
        if (sch->ops->cache_load(&sch->scratch_snap) == ESP_OK) {
            sch->snapshot = sch->scratch_snap;
            sch->have_snapshot = true;
        }
    }
    if (sch->have_snapshot) {
        stamp_is_day(sch);
        publish(sch, PW_SCHED_STALE, true, next_backoff(sch));
        return ESP_OK;
    }
    publish(sch, PW_SCHED_RESOLVING, true, next_backoff(sch));
    return ESP_OK;
}

/* One full cycle: (re)connect when needed, resolve the city code, fetch the
 * snapshot, persist it as last-good, and publish the outcome. Always
 * returns ESP_OK when a cycle ran — the outcome lives in the state.
 *
 * Stack budget: the resolve/fetch landing zones are the instance-owned
 * scratch buffers, so the only aggregate local left here is the ~98 B Wi-Fi
 * prefs snapshot (under the 128 B rule) plus scalars/pointers — the ~120 B
 * location and ~470 B snapshot no longer ride the 8 KB worker stack. */
static esp_err_t run_cycle(pw_scheduler_t *sch)
{
    /* Reconnect when the station dropped. Credentials are re-read because
     * the user may have replaced them since boot; missing credentials mean
     * the Wi-Fi page again (NEEDS_WIFI waits for the user, no timer). */
    if (!sch->ops->wifi_is_connected()) {
        pw_wifi_prefs_t prefs;
        const esp_err_t prefs_err = sch->ops->wifi_prefs_get(&prefs);
        if (prefs_err != ESP_OK) {
            publish(sch, PW_SCHED_NEEDS_WIFI, false, 0);
            return ESP_OK;
        }
        const esp_err_t conn_err = sch->ops->wifi_connect(prefs.ssid, prefs.password);
        /* The prefs snapshot held a password copy; clear it. */
        memset(&prefs, 0, sizeof(prefs));
        if (conn_err != ESP_OK) {
            return route_failure(sch);
        }
    }

    publish(sch, PW_SCHED_RESOLVING, sch->has_error, 0);

    const esp_err_t geo_err =
        sch->ops->geo_resolve(sch->city_code, &sch->scratch_loc);
    if (geo_err == ESP_ERR_NOT_FOUND || geo_err == ESP_ERR_INVALID_ARG) {
        /* The code itself is unusable: no retry timer helps — the user must
         * enter a new one (set_city_code / the System page). */
        sch->have_location = false;
        publish(sch, PW_SCHED_NEEDS_CITY, true, 0);
        return ESP_OK;
    }
    if (geo_err != ESP_OK) {
        return route_failure(sch);
    }
    sch->location = sch->scratch_loc;
    sch->have_location = true;

    const esp_err_t fetch_err =
        sch->ops->forecast_fetch(&sch->location, &sch->scratch_snap);
    if (fetch_err != ESP_OK) {
        return route_failure(sch);
    }

    sch->snapshot = sch->scratch_snap;
    sch->have_snapshot = true;
    stamp_is_day(sch);
    /* Last-good persistence is best effort: a store failure must not tear
     * down a healthy poll (the in-memory snapshot still feeds the UI). */
    (void)sch->ops->cache_store(&sch->snapshot);
    sch->backoff_ms = 0;
    publish(sch, PW_SCHED_POLLING, false, PW_SCHED_POLL_INTERVAL_MS);
    return ESP_OK;
}

/* ---- public API ------------------------------------------------------------- */

esp_err_t pw_scheduler_init(pw_scheduler_t *sch, const pw_scheduler_ops_t *ops,
                            pw_scheduler_notify_fn notify, void *notify_ctx)
{
    if (sch == NULL || ops == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (ops->city_code_get == NULL || ops->wifi_prefs_get == NULL ||
        ops->wifi_is_connected == NULL || ops->wifi_connect == NULL ||
        ops->geo_resolve == NULL || ops->forecast_fetch == NULL ||
        ops->cache_store == NULL || ops->cache_load == NULL || ops->now_unix == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    sch->ops = ops;
    sch->notify = notify;
    sch->notify_ctx = notify_ctx;
    sch->state = PW_SCHED_IDLE;
    sch->has_error = false;
    sch->retry_delay_ms = 0;
    sch->backoff_ms = 0;
    sch->city_code[0] = '\0';
    sch->have_location = false;
    sch->have_snapshot = false;
    sch->is_day = false;
    /* Cycle scratch is instance working memory; start it zeroed so nothing
     * reads uninitialized bytes before the first cycle writes them. */
    memset(&sch->scratch_loc, 0, sizeof(sch->scratch_loc));
    memset(&sch->scratch_snap, 0, sizeof(sch->scratch_snap));
    return ESP_OK;
}

esp_err_t pw_scheduler_start(pw_scheduler_t *sch)
{
    if (sch == NULL || sch->ops == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (sch->state != PW_SCHED_IDLE) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Boot routing. Wi-Fi first: without credentials the Wi-Fi page is the
     * only actionable state even when a city code is already configured. */
    pw_wifi_prefs_t prefs;
    const esp_err_t wifi_err = sch->ops->wifi_prefs_get(&prefs);
    memset(&prefs, 0, sizeof(prefs)); /* Never keep a password copy. */
    if (wifi_err != ESP_OK) {
        publish(sch, PW_SCHED_NEEDS_WIFI, false, 0);
        return ESP_OK;
    }

    const esp_err_t city_err =
        sch->ops->city_code_get(sch->city_code, sizeof(sch->city_code));
    if (city_err == ESP_ERR_NOT_FOUND) {
        sch->city_code[0] = '\0';
        publish(sch, PW_SCHED_NEEDS_CITY, false, 0); /* No code yet: no error. */
        return ESP_OK;
    }
    if (city_err != ESP_OK) {
        /* Oversized or corrupt stored value: invalid input, not "missing". */
        sch->city_code[0] = '\0';
        publish(sch, PW_SCHED_NEEDS_CITY, true, 0);
        return ESP_OK;
    }

    /* Both configured: straight into the first poll cycle. */
    return run_cycle(sch);
}

esp_err_t pw_scheduler_on_timer(pw_scheduler_t *sch)
{
    if (sch == NULL || sch->ops == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (sch->state == PW_SCHED_IDLE) {
        return ESP_ERR_INVALID_STATE;
    }
    return run_cycle(sch);
}

esp_err_t pw_scheduler_set_city_code(pw_scheduler_t *sch, const char *code)
{
    if (sch == NULL || sch->ops == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (sch->state == PW_SCHED_IDLE) {
        return ESP_ERR_INVALID_STATE;
    }
    if (code == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Reject empty and whitespace-only codes before touching storage. */
    bool has_content = false;
    size_t length = 0;
    for (; code[length] != '\0'; ++length) {
        if (code[length] != ' ' && code[length] != '\t' && code[length] != '\n' &&
            code[length] != '\r') {
            has_content = true;
        }
    }
    if (!has_content || length > PW_SCHED_USER_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(sch->city_code, code, length + 1);
    sch->have_location = false; /* The new code needs a fresh resolve. */
    return run_cycle(sch);
}

esp_err_t pw_scheduler_stop(pw_scheduler_t *sch)
{
    if (sch == NULL || sch->ops == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    publish(sch, PW_SCHED_IDLE, false, 0);
    return ESP_OK;
}

pw_sched_state_t pw_scheduler_get_state(const pw_scheduler_t *sch)
{
    return (sch != NULL) ? sch->state : PW_SCHED_IDLE;
}

bool pw_scheduler_has_error(const pw_scheduler_t *sch)
{
    return (sch != NULL) && sch->has_error;
}

bool pw_scheduler_is_stale(const pw_scheduler_t *sch)
{
    return (sch != NULL) && sch->state == PW_SCHED_STALE;
}

bool pw_scheduler_get_is_day(const pw_scheduler_t *sch)
{
    return (sch != NULL) && sch->is_day;
}

int64_t pw_scheduler_retry_delay_ms(const pw_scheduler_t *sch)
{
    return (sch != NULL) ? sch->retry_delay_ms : 0;
}

const pw_weather_snapshot_t *pw_scheduler_get_snapshot(const pw_scheduler_t *sch)
{
    if (sch == NULL || !sch->have_snapshot) {
        return NULL;
    }
    return &sch->snapshot;
}

const pw_location_t *pw_scheduler_get_location(const pw_scheduler_t *sch)
{
    if (sch == NULL || !sch->have_location) {
        return NULL;
    }
    return &sch->location;
}

void pw_scheduler_city_name_get(const pw_scheduler_t *sch, char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (sch == NULL) {
        return;
    }
    const char *name = NULL;
    if (sch->have_location && sch->location.name[0] != '\0') {
        name = sch->location.name;
    } else if (sch->city_code[0] != '\0') {
        name = sch->city_code; /* Fallback: the configured code (e.g. lat,lng). */
    }
    if (name != NULL) {
        size_t i = 0;
        for (; name[i] != '\0' && i + 1 < cap; ++i) {
            out[i] = name[i];
        }
        out[i] = '\0';
    }
}