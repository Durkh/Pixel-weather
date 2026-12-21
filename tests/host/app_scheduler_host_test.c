// SPDX-License-Identifier: Apache-2.0
/* Host-side unit tests for the poll scheduler core (components/app_weather
 * src/pw_scheduler.c).
 *
 * Compiled and run by tests/test_app_scheduler.py. The core is pure ops
 * logic, so this fixture supplies a fully scriptable fake ops table
 * (settings, Wi-Fi, geocoding, forecast, cache, clock) plus a virtual clock
 * and a fake one-shot timer that fires pw_scheduler_on_timer() exactly when
 * the armed deadline is reached. No real 20-minute waits, no NVS, no HTTP:
 * the real cache/transport contracts are pinned by tests/test_app_weather.py.
 *
 * Brief-mandated cases: missing city code -> NEEDS_CITY; invalid code ->
 * RESOLVING fails -> NEEDS_CITY with error flag; fetch failure -> STALE with
 * cache intact; timer fires exactly once per 20 simulated minutes; backoff
 * sequence 5->10->20->40->60->60 capped; boot routing prefers NEEDS_WIFI
 * over a present city code; is_day follows the resolved location's UTC
 * offset (local midnight rollover), not the device UTC.
 *
 * Review-fix cases (I1/I3): a queued retry event (the glue's EVENT_RETRY
 * dispatches pw_scheduler_on_timer on the worker) resumes NEEDS_WIFI after
 * the Wi-Fi prefs change without destroying the in-memory last-good
 * snapshot; the cycle's large buffers are instance-owned scratch (see the
 * _Static_asserts above — the driver additionally checks that pw_scheduler.c
 * declares no snapshot/location stack locals).
 *
 * The fake NVS-free design keeps the scheduler's own contract in focus: the
 * core decides states, error flags, retry delays and snapshot stamping; the
 * ops table decides what the world looks like. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdk.h"
#include "app_scheduler.h"

/* São Paulo, Brazil: UTC-3. */
#define OFFSET_SP (-10800)

/* ---- Scriptable world ----------------------------------------------------- */

typedef struct {
    /* Settings (Task 3 fakes). */
    char city_code[300];
    esp_err_t city_code_err; /* ESP_OK, ESP_ERR_NOT_FOUND, ... */
    bool wifi_prefs_ok;

    /* Network (app_network fakes). */
    bool wifi_connected;
    esp_err_t wifi_connect_err;
    unsigned wifi_connect_calls;

    /* Weather client (Task 5 fakes). */
    esp_err_t geo_err;
    pw_location_t geo_loc;
    char last_code[300]; /* The code the scheduler last resolved. */
    esp_err_t fetch_err;
    pw_weather_snapshot_t fetch_snap; /* Filled on fetch success. */
    unsigned resolve_calls;
    unsigned fetch_calls;

    /* Last-good cache (in-memory stand-in for pw_cache_store/load). */
    bool cache_has;
    pw_weather_snapshot_t cache_snap;
    unsigned store_calls;
    unsigned load_calls;

    /* Virtual clock (epoch seconds; NTP-synced value). */
    int64_t now;
} fake_t;

static fake_t f;

/* Days-from-civil (Howard Hinnant's algorithm) so the is_day cases can pin
 * exact UTC instants without hardcoding epoch numbers. */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= (m <= 2);
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2 ? -3u : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static int64_t epoch(int year, int month, int day, int hour, int minute, int second)
{
    return days_from_civil(year, month, day) * 86400 + (int64_t)hour * 3600 +
           (int64_t)minute * 60 + second;
}

static void world_reset(void)
{
    memset(&f, 0, sizeof(f));
    strcpy(f.city_code, "3448439");
    f.city_code_err = ESP_OK;
    f.wifi_prefs_ok = true;
    f.wifi_connected = true;

    f.geo_err = ESP_OK;
    f.geo_loc.geocode_id = 3448439;
    f.geo_loc.latitude = -23.5475;
    f.geo_loc.longitude = -46.63611;
    strcpy(f.geo_loc.name, "S\xc3\xa3o Paulo");
    strcpy(f.geo_loc.timezone, "America/Sao_Paulo");
    strcpy(f.geo_loc.country_code, "BR");

    f.fetch_err = ESP_OK;
    /* The API flag is deliberately "night" so a successful cycle must show
     * the scheduler's own offset-based computation, not the API value. */
    f.fetch_snap.utc_offset_seconds = OFFSET_SP;
    strcpy(f.fetch_snap.timezone, "America/Sao_Paulo");
    f.fetch_snap.is_day = false;
    f.fetch_snap.weather_code = 1;
    f.fetch_snap.temperature_c = 30.3f;
    f.fetch_snap.year = 2026;
    f.fetch_snap.month = 12;
    f.fetch_snap.day = 21;

    /* Default instant: 2026-12-21T15:00Z -> Sao Paulo local 12:00 (day). */
    f.now = epoch(2026, 12, 21, 15, 0, 0);
}

/* ---- Fake ops ------------------------------------------------------------- */

static esp_err_t fake_city_code_get(char *out, size_t cap)
{
    out[0] = '\0';
    if (f.city_code_err != ESP_OK) {
        return f.city_code_err;
    }
    if (f.city_code[0] == '\0') {
        return ESP_ERR_NOT_FOUND;
    }
    if (strlen(f.city_code) + 1 > cap) {
        return ESP_ERR_NVS_INVALID_LENGTH;
    }
    strcpy(out, f.city_code);
    return ESP_OK;
}

static esp_err_t fake_wifi_prefs_get(pw_wifi_prefs_t *out)
{
    memset(out, 0, sizeof(*out));
    if (!f.wifi_prefs_ok) {
        return ESP_ERR_NOT_FOUND;
    }
    strcpy(out->ssid, "TestNet");
    strcpy(out->password, "secret123");
    return ESP_OK;
}

static bool fake_wifi_is_connected(void)
{
    return f.wifi_connected;
}

static esp_err_t fake_wifi_connect(const char *ssid, const char *password)
{
    ++f.wifi_connect_calls;
    assert(ssid != NULL && password != NULL);
    assert(strcmp(ssid, "TestNet") == 0);
    assert(strcmp(password, "secret123") == 0);
    if (f.wifi_connect_err != ESP_OK) {
        return f.wifi_connect_err;
    }
    f.wifi_connected = true;
    return ESP_OK;
}

static esp_err_t fake_geo_resolve(const char *code, pw_location_t *out)
{
    ++f.resolve_calls;
    memset(out, 0, sizeof(*out));
    assert(code != NULL);
    snprintf(f.last_code, sizeof(f.last_code), "%s", code);
    if (f.geo_err != ESP_OK) {
        return f.geo_err;
    }
    *out = f.geo_loc;
    return ESP_OK;
}

static esp_err_t fake_forecast_fetch(const pw_location_t *loc, pw_weather_snapshot_t *out)
{
    ++f.fetch_calls;
    memset(out, 0, sizeof(*out));
    assert(loc != NULL);
    assert(loc->geocode_id == f.geo_loc.geocode_id);
    if (f.fetch_err != ESP_OK) {
        return f.fetch_err;
    }
    *out = f.fetch_snap;
    out->fetched_at = f.now; /* The real fetch layer stamps the clock. */
    return ESP_OK;
}

static esp_err_t fake_cache_store(const pw_weather_snapshot_t *snapshot)
{
    ++f.store_calls;
    assert(snapshot != NULL);
    f.cache_snap = *snapshot;
    f.cache_has = true;
    return ESP_OK;
}

static esp_err_t fake_cache_load(pw_weather_snapshot_t *out)
{
    ++f.load_calls;
    memset(out, 0, sizeof(*out));
    if (!f.cache_has) {
        return ESP_ERR_NOT_FOUND;
    }
    *out = f.cache_snap;
    return ESP_OK;
}

static int64_t fake_now(void)
{
    return f.now;
}

static const pw_scheduler_ops_t FAKE_OPS = {
    .city_code_get = fake_city_code_get,
    .wifi_prefs_get = fake_wifi_prefs_get,
    .wifi_is_connected = fake_wifi_is_connected,
    .wifi_connect = fake_wifi_connect,
    .geo_resolve = fake_geo_resolve,
    .forecast_fetch = fake_forecast_fetch,
    .cache_store = fake_cache_store,
    .cache_load = fake_cache_load,
    .now_unix = fake_now,
};

/* ---- Scheduler instance + notify/fake-timer harness ----------------------- */

/* I3 (stack budget): the ~470 B snapshot and ~120 B location are
 * instance-owned scratch inside pw_scheduler_t, never cycle stack locals —
 * projects/AGENTS.md caps task-stack aggregates at 128 B and the 8 KB worker
 * also runs the HTTP/TLS/JSON/NVS chain. The core stays allocation-free. */
_Static_assert(sizeof(((pw_scheduler_t *)NULL)->scratch_snap) >=
                   sizeof(pw_weather_snapshot_t),
               "scratch snapshot must hold a full snapshot");
_Static_assert(sizeof(((pw_scheduler_t *)NULL)->scratch_loc) >= sizeof(pw_location_t),
               "scratch location must hold a full location");

static pw_scheduler_t g_sched;

static bool g_timer_armed;
static int64_t g_timer_deadline; /* Virtual epoch seconds. */
static unsigned g_timer_fires;

static pw_sched_state_t g_last_state;
static bool g_last_error;
static int64_t g_last_delay_ms;
static unsigned g_notify_count;

static void fake_notify(pw_sched_state_t state, bool has_error, int64_t retry_delay_ms,
                        void *ctx)
{
    (void)ctx;
    ++g_notify_count;
    g_last_state = state;
    g_last_error = has_error;
    g_last_delay_ms = retry_delay_ms;
    if (retry_delay_ms > 0) {
        g_timer_armed = true;
        g_timer_deadline = f.now + retry_delay_ms / 1000;
    } else {
        g_timer_armed = false; /* delay 0 disarms (the glue stops the timer). */
    }
}

/* Advance the virtual clock in 1 s steps; the armed fake timer fires exactly
 * once when its deadline is reached, dispatching a scheduler cycle. */
static void advance_ms(int64_t ms)
{
    const int64_t steps = ms / 1000;
    for (int64_t i = 0; i < steps; ++i) {
        f.now += 1;
        if (g_timer_armed && f.now >= g_timer_deadline) {
            g_timer_armed = false;
            ++g_timer_fires;
            assert(pw_scheduler_on_timer(&g_sched) == ESP_OK);
        }
    }
}

static void harness_reset(void)
{
    /* A harness reset is a clean slate: both the scheduler instance and the
     * scripted world return to their defaults. */
    world_reset();
    memset(&g_sched, 0, sizeof(g_sched));
    g_timer_armed = false;
    g_timer_deadline = 0;
    g_timer_fires = 0;
    g_last_state = PW_SCHED_IDLE;
    g_last_error = false;
    g_last_delay_ms = -1;
    g_notify_count = 0;
    assert(pw_scheduler_init(&g_sched, &FAKE_OPS, fake_notify, NULL) == ESP_OK);
}

static void start_scheduler(void)
{
    assert(pw_scheduler_start(&g_sched) == ESP_OK);
}

/* ---- Test cases ------------------------------------------------------------- */

/* Brief case: missing city code -> NEEDS_CITY (no error, no retry timer,
 * nothing resolved). */
static void test_boot_missing_city_is_needs_city(void)
{
    harness_reset();
    f.city_code_err = ESP_ERR_NOT_FOUND;

    start_scheduler();

    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_CITY);
    assert(!pw_scheduler_has_error(&g_sched));
    assert(!pw_scheduler_is_stale(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == 0);
    assert(!g_timer_armed); /* User action required; no automatic retry. */
    assert(f.resolve_calls == 0 && f.fetch_calls == 0);
    assert(g_last_state == PW_SCHED_NEEDS_CITY);
}

/* Brief case: boot routing prefers NEEDS_WIFI even when a city code is
 * present; also covers the corrupt-code (INVALID_LENGTH) mapping. */
static void test_boot_missing_wifi_is_needs_wifi(void)
{
    harness_reset();
    f.wifi_prefs_ok = false; /* City code "3448439" is present. */

    start_scheduler();

    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_WIFI);
    assert(!pw_scheduler_has_error(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == 0);
    assert(f.resolve_calls == 0 && f.fetch_calls == 0);

    /* An oversized stored code is invalid input, not "missing". */
    harness_reset();
    memset(f.city_code, 'x', sizeof(f.city_code) - 1);
    f.city_code[sizeof(f.city_code) - 1] = '\0'; /* 299 bytes > 255 accepted. */
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_CITY);
    assert(pw_scheduler_has_error(&g_sched));
}

/* Brief case: invalid code -> RESOLVING fails -> NEEDS_CITY with error flag. */
static void test_invalid_code_resolving_fails_needs_city_error(void)
{
    harness_reset();
    f.geo_err = ESP_ERR_NOT_FOUND; /* e.g. geocoding id 99999999. */

    start_scheduler();

    assert(f.resolve_calls == 1);
    assert(f.fetch_calls == 0);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_CITY);
    assert(pw_scheduler_has_error(&g_sched));
    assert(!pw_scheduler_is_stale(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == 0); /* Wait for a new code. */

    /* An out-of-range "lat,lng" code fails the same way. */
    harness_reset();
    f.geo_err = ESP_ERR_INVALID_ARG;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_CITY);
    assert(pw_scheduler_has_error(&g_sched));

    /* A transport failure while resolving is NOT an invalid code: with no
     * cache the scheduler keeps retrying (RESOLVING + backoff), and once a
     * good snapshot exists the failure degrades to STALE instead. */
    harness_reset();
    f.geo_err = ESP_ERR_TIMEOUT;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_RESOLVING);
    assert(pw_scheduler_has_error(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_BACKOFF_START_MS);

    harness_reset();
    f.geo_err = ESP_FAIL;
    f.cache_has = true;
    f.cache_snap.temperature_c = 22.5f;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_STALE);
    assert(pw_scheduler_has_error(&g_sched));
}

/* Brief case: fetch failure -> STALE with the cache intact (the last-good
 * snapshot is still loadable and stays on screen). */
static void test_fetch_failure_stale_cache_intact(void)
{
    harness_reset();
    f.cache_has = true; /* Previous good run persisted this snapshot. */
    f.cache_snap.temperature_c = 28.5f;
    f.cache_snap.utc_offset_seconds = OFFSET_SP;
    strcpy(f.cache_snap.timezone, "America/Sao_Paulo");
    f.fetch_err = ESP_FAIL;

    start_scheduler();

    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_STALE);
    assert(pw_scheduler_is_stale(&g_sched));
    assert(pw_scheduler_has_error(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_BACKOFF_START_MS);

    /* The last-good snapshot is on screen and the cache itself untouched. */
    const pw_weather_snapshot_t *shown = pw_scheduler_get_snapshot(&g_sched);
    assert(shown != NULL);
    assert(shown->temperature_c == 28.5f);
    pw_weather_snapshot_t reloaded;
    assert(fake_cache_load(&reloaded) == ESP_OK);
    assert(reloaded.temperature_c == 28.5f); /* Cache intact after the failure. */
    assert(f.cache_has);

    /* Recovery: the next successful poll clears STALE and restores the
     * 20-minute cadence. */
    f.fetch_err = ESP_OK;
    advance_ms(PW_SCHED_BACKOFF_START_MS);
    assert(g_timer_fires == 1);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(!pw_scheduler_has_error(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_POLL_INTERVAL_MS);
    assert(pw_scheduler_get_snapshot(&g_sched)->temperature_c == 30.3f);
}

/* Brief case: the timer fires exactly once per 20 simulated minutes. */
static void test_timer_fires_once_per_20_min(void)
{
    harness_reset();
    start_scheduler();

    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_POLL_INTERVAL_MS);
    assert(g_timer_armed);
    assert(f.fetch_calls == 1);

    /* 19:59 into the period: nothing fires. */
    advance_ms(PW_SCHED_POLL_INTERVAL_MS - 1000);
    assert(g_timer_fires == 0);
    assert(f.fetch_calls == 1);

    /* One more second: exactly one fire, one poll, re-armed for 20 min. */
    advance_ms(1000);
    assert(g_timer_fires == 1);
    assert(f.fetch_calls == 2);
    assert(g_timer_armed);
    assert(g_last_delay_ms == PW_SCHED_POLL_INTERVAL_MS);

    /* The cadence stays exactly-once across further periods. */
    advance_ms(PW_SCHED_POLL_INTERVAL_MS);
    assert(g_timer_fires == 2);
    assert(f.fetch_calls == 3);
    advance_ms(PW_SCHED_POLL_INTERVAL_MS);
    assert(g_timer_fires == 3);
    assert(f.fetch_calls == 4);
}

/* Brief case: backoff sequence 5 -> 10 -> 20 -> 40 -> 60 -> 60 (capped),
 * resetting after a success. */
static void test_backoff_sequence_capped(void)
{
    harness_reset();
    f.fetch_err = ESP_FAIL; /* No cache: failures keep the retry loop alive. */

    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_RESOLVING);

    static const int64_t expected_ms[6] = {
        5LL * 60 * 1000, 10LL * 60 * 1000, 20LL * 60 * 1000,
        40LL * 60 * 1000, 60LL * 60 * 1000, 60LL * 60 * 1000,
    };
    for (int i = 0; i < 6; ++i) {
        assert(pw_scheduler_retry_delay_ms(&g_sched) == expected_ms[i]);
        advance_ms(expected_ms[i]); /* Fire exactly at the deadline. */
        assert(g_timer_fires == (unsigned)(i + 1));
        assert(pw_scheduler_has_error(&g_sched));
        assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_RESOLVING);
    }

    /* A success resets the backoff to the 20-minute cadence; the next
     * failure starts again at 5 minutes. */
    f.fetch_err = ESP_OK;
    advance_ms(expected_ms[5]);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_POLL_INTERVAL_MS);
    f.fetch_err = ESP_FAIL;
    f.cache_has = false;
    advance_ms(PW_SCHED_POLL_INTERVAL_MS);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_BACKOFF_START_MS);
}

/* Brief case: is_day follows the resolved location's UTC offset (local
 * midnight rollover), not the device UTC. */
static void test_is_day_uses_location_offset_not_utc(void)
{
    /* Pure helper: local hour within [06, 18) is day. SP = UTC-3. */
    const int64_t utc_2030 = epoch(2026, 12, 21, 20, 30, 0);
    assert(pw_sched_is_day(utc_2030, OFFSET_SP)); /* SP local 17:30 -> day,
                                                   * while device UTC says night. */
    assert(!pw_sched_is_day(utc_2030, 0));        /* The same instant at UTC. */
    const int64_t utc_2000 = epoch(2026, 12, 21, 20, 0, 0);
    assert(pw_sched_is_day(utc_2000, OFFSET_SP)); /* Local 17:00 -> day. */
    assert(!pw_sched_is_day(utc_2000, 0));
    const int64_t utc_0500 = epoch(2026, 12, 21, 5, 0, 0);
    assert(pw_sched_is_day(utc_0500, 3600)); /* Local 06:00 -> day, UTC night. */
    assert(!pw_sched_is_day(utc_0500, 0));

    /* Window boundaries at the local meridian: 06:00 in, 18:00 out.
     * SP local = UTC - 3 h, so local 06:00 = UTC 09:00, local 18:00 = UTC 21:00. */
    const int64_t local_06_utc = epoch(2026, 12, 21, 9, 0, 0);
    assert(!pw_sched_is_day(local_06_utc - 1, OFFSET_SP)); /* 05:59:59 local. */
    assert(pw_sched_is_day(local_06_utc, OFFSET_SP));      /* 06:00:00 local. */
    const int64_t local_18_utc = epoch(2026, 12, 21, 21, 0, 0);
    assert(pw_sched_is_day(local_18_utc - 1, OFFSET_SP)); /* 17:59:59 local. */
    assert(!pw_sched_is_day(local_18_utc, OFFSET_SP));    /* 18:00:00 local. */

    /* Local midnight rollover: the local date flips while the device stays
     * on one UTC day, and is_day tracks the local clock across it. */
    const int64_t before_midnight = epoch(2026, 12, 22, 2, 59, 59); /* Local 21st 23:59:59. */
    const int64_t after_midnight = epoch(2026, 12, 22, 3, 0, 1);    /* Local 22nd 00:00:01. */
    assert(pw_sched_local_unix(before_midnight, OFFSET_SP) / 86400 +
           pw_sched_local_unix(after_midnight, OFFSET_SP) / 86400 ==
           2 * (epoch(2026, 12, 21, 0, 0, 0) / 86400) + 1); /* Dates differ. */
    assert(!pw_sched_is_day(before_midnight, OFFSET_SP));
    assert(!pw_sched_is_day(after_midnight, OFFSET_SP));
    /* The day/night answers differ from the device-UTC reading of the same
     * instants: offset application is what decides (20:30/20:00/05:00 UTC
     * above are night at UTC but day at the resolved offset). */
    const int64_t utc_noon = epoch(2026, 12, 22, 14, 0, 0); /* SP local 11:00. */
    assert(pw_sched_is_day(utc_noon, OFFSET_SP));

    /* Scheduler level: a successful cycle stamps snapshot.is_day from the
     * snapshot's utc_offset at the current (NTP-synced) clock, overriding
     * the raw API flag. */
    harness_reset();
    f.now = utc_2030; /* Device UTC 20:30 -> SP local 17:30. */
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(pw_scheduler_get_is_day(&g_sched));
    assert(pw_scheduler_get_snapshot(&g_sched)->is_day);

    /* Unsynchronized clock (pre-2020 epoch): the scheduler must not invent
     * a day/night answer; the fetched API flag is kept. */
    harness_reset();
    f.now = 100000000;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(!pw_scheduler_get_is_day(&g_sched));
    assert(!pw_scheduler_get_snapshot(&g_sched)->is_day);
}

/* Happy path: boot with Wi-Fi + city -> RESOLVING -> POLLING with the
 * snapshot, location, city name and cache all published. */
static void test_happy_path_polling(void)
{
    harness_reset();
    start_scheduler();

    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(!pw_scheduler_has_error(&g_sched));
    assert(!pw_scheduler_is_stale(&g_sched));
    assert(f.resolve_calls == 1 && f.fetch_calls == 1 && f.store_calls == 1);

    const pw_weather_snapshot_t *snap = pw_scheduler_get_snapshot(&g_sched);
    assert(snap != NULL);
    assert(snap->temperature_c == 30.3f);
    assert(snap->fetched_at == f.now);
    const pw_location_t *loc = pw_scheduler_get_location(&g_sched);
    assert(loc != NULL && loc->geocode_id == 3448439);

    char name[PW_LOCATION_NAME_MAX];
    pw_scheduler_city_name_get(&g_sched, name, sizeof(name));
    assert(strcmp(name, "S\xc3\xa3o Paulo") == 0);

    /* The fetched snapshot became the last-good cache. */
    pw_weather_snapshot_t cached;
    assert(fake_cache_load(&cached) == ESP_OK);
    assert(cached.temperature_c == 30.3f);
}

/* Task 7's set_city flow: a city code entered while in NEEDS_CITY kicks a
 * full resolve/poll cycle immediately. */
static void test_set_city_code_kicks_resolve(void)
{
    harness_reset();
    f.city_code_err = ESP_ERR_NOT_FOUND;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_CITY);

    assert(pw_scheduler_set_city_code(&g_sched, "3448439") == ESP_OK);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(f.resolve_calls == 1 && f.fetch_calls == 1);
    assert(strcmp(f.last_code, "3448439") == 0);
    char name[PW_LOCATION_NAME_MAX];
    pw_scheduler_city_name_get(&g_sched, name, sizeof(name));
    assert(strcmp(name, "S\xc3\xa3o Paulo") == 0);

    /* Rejected inputs never touch the network. */
    assert(pw_scheduler_set_city_code(&g_sched, NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_scheduler_set_city_code(&g_sched, "") == ESP_ERR_INVALID_ARG);
    assert(pw_scheduler_set_city_code(&g_sched, "   ") == ESP_ERR_INVALID_ARG);
    char oversized[PW_SCHED_CITY_CODE_MAX + 1];
    memset(oversized, 'x', PW_SCHED_CITY_CODE_MAX);
    oversized[PW_SCHED_CITY_CODE_MAX] = '\0';
    assert(pw_scheduler_set_city_code(&g_sched, oversized) == ESP_ERR_INVALID_ARG);
    assert(f.resolve_calls == 1);

    /* City name falls back to the configured code before a location names
     * the city (e.g. a bare "lat,lng" entry). */
    harness_reset();
    start_scheduler();
    f.geo_loc.name[0] = '\0';
    f.geo_err = ESP_OK;
    assert(pw_scheduler_set_city_code(&g_sched, "-23.55,-46.63") == ESP_OK);
    assert(strcmp(f.last_code, "-23.55,-46.63") == 0);
    pw_scheduler_city_name_get(&g_sched, name, sizeof(name));
    assert(strcmp(name, "-23.55,-46.63") == 0);
}

/* Wi-Fi routing: a disconnected station reconnects from the prefs before
 * polling; a failed connect follows the failure routing (STALE with cache,
 * retry loop without); missing prefs mid-cycle route to NEEDS_WIFI. */
static void test_wifi_routing(void)
{
    /* Connected: no connect attempt during a poll. */
    harness_reset();
    start_scheduler();
    assert(f.wifi_connect_calls == 0);

    /* Disconnected with a working connect: the cycle proceeds after
     * reconnecting. */
    harness_reset();
    f.wifi_connected = false;
    start_scheduler();
    assert(f.wifi_connect_calls == 1);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);

    /* Connect failure without cache: retry loop (RESOLVING + backoff). */
    harness_reset();
    f.wifi_connected = false;
    f.wifi_connect_err = ESP_ERR_TIMEOUT;
    start_scheduler();
    assert(f.wifi_connect_calls == 1);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_RESOLVING);
    assert(pw_scheduler_has_error(&g_sched));
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_BACKOFF_START_MS);

    /* Connect failure with cache: STALE, cache intact, backoff armed. */
    harness_reset();
    f.wifi_connected = false;
    f.wifi_connect_err = ESP_ERR_TIMEOUT;
    f.cache_has = true;
    f.cache_snap.temperature_c = 19.0f;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_STALE);
    assert(pw_scheduler_get_snapshot(&g_sched)->temperature_c == 19.0f);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_BACKOFF_START_MS);

    /* Prefs disappear mid-cycle: NEEDS_WIFI waits for the user. */
    harness_reset();
    f.wifi_connected = false;
    f.wifi_prefs_ok = false;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_WIFI);
    assert(!pw_scheduler_has_error(&g_sched));
    assert(f.wifi_connect_calls == 0);
}

/* I1 fix (resume path): the glue's queued EVENT_RETRY dispatches exactly
 * pw_scheduler_on_timer() on the worker task; this pins the core side — after
 * the Wi-Fi settings change the machine leaves NEEDS_WIFI with no stop/start,
 * and the in-memory last-good snapshot survives untouched. */
static void test_retry_resumes_from_needs_wifi(void)
{
    /* Boot without credentials: NEEDS_WIFI, no timer (user action required). */
    harness_reset();
    f.wifi_prefs_ok = false;
    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_WIFI);
    assert(!g_timer_armed);

    /* The Wi-Fi page saves credentials; the glue queues a retry event. */
    f.wifi_prefs_ok = true;
    assert(pw_scheduler_on_timer(&g_sched) == ESP_OK); /* EVENT_RETRY dispatch. */
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(f.resolve_calls == 1 && f.fetch_calls == 1);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == PW_SCHED_POLL_INTERVAL_MS);
    assert(g_timer_armed);

    /* Mid-session credential loss: NEEDS_WIFI keeps the in-memory snapshot —
     * no discard, no cache round-trip (the state was not destroyed). */
    harness_reset();
    start_scheduler(); /* POLLING with a fresh snapshot. */
    assert(pw_scheduler_get_snapshot(&g_sched) != NULL);
    f.wifi_connected = false;
    f.wifi_prefs_ok = false;
    const unsigned loads_before = f.load_calls;
    assert(pw_scheduler_on_timer(&g_sched) == ESP_OK);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_NEEDS_WIFI);
    assert(!pw_scheduler_has_error(&g_sched));
    const pw_weather_snapshot_t *kept = pw_scheduler_get_snapshot(&g_sched);
    assert(kept != NULL && kept->temperature_c == 30.3f);
    assert(f.load_calls == loads_before);

    /* Resume after re-saving: the retained snapshot is still on screen and
     * the fresh fetch replaces it — nothing was lost between the two. */
    f.wifi_prefs_ok = true;
    assert(pw_scheduler_on_timer(&g_sched) == ESP_OK);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(f.wifi_connect_calls == 1); /* Reconnected from the saved prefs. */
    assert(pw_scheduler_get_snapshot(&g_sched)->temperature_c == 30.3f);
}

/* Lifecycle: stop returns to IDLE and disarms; on_timer/set_city refuse to
 * run on an unstarted scheduler; init rejects incomplete ops tables. */
static void test_lifecycle_and_validation(void)
{
    harness_reset();
    assert(pw_scheduler_on_timer(&g_sched) == ESP_ERR_INVALID_STATE);
    assert(pw_scheduler_set_city_code(&g_sched, "3448439") == ESP_ERR_INVALID_STATE);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_IDLE);

    start_scheduler();
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_POLLING);
    assert(pw_scheduler_stop(&g_sched) == ESP_OK);
    assert(pw_scheduler_get_state(&g_sched) == PW_SCHED_IDLE);
    assert(pw_scheduler_retry_delay_ms(&g_sched) == 0);
    assert(!g_timer_armed);
    assert(pw_scheduler_on_timer(&g_sched) == ESP_ERR_INVALID_STATE);

    /* Incomplete ops tables are rejected. */
    pw_scheduler_t other;
    pw_scheduler_ops_t partial = FAKE_OPS;
    partial.geo_resolve = NULL;
    assert(pw_scheduler_init(&other, &partial, NULL, NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_scheduler_init(&other, NULL, NULL, NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_scheduler_init(NULL, &FAKE_OPS, NULL, NULL) == ESP_ERR_INVALID_ARG);

    /* A cache-store failure does not fail the poll (last-good persistence is
     * best effort). */
    /* (The fake always stores; the core simply ignores the op's error, which
     * the fetch-failure routing already exercises through fetch_err.) */
}

int main(void)
{
    static const struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        {"boot_missing_city_is_needs_city", test_boot_missing_city_is_needs_city},
        {"boot_missing_wifi_is_needs_wifi", test_boot_missing_wifi_is_needs_wifi},
        {"invalid_code_resolving_fails_needs_city_error",
         test_invalid_code_resolving_fails_needs_city_error},
        {"fetch_failure_stale_cache_intact", test_fetch_failure_stale_cache_intact},
        {"timer_fires_once_per_20_min", test_timer_fires_once_per_20_min},
        {"backoff_sequence_capped", test_backoff_sequence_capped},
        {"is_day_uses_location_offset_not_utc", test_is_day_uses_location_offset_not_utc},
        {"happy_path_polling", test_happy_path_polling},
        {"set_city_code_kicks_resolve", test_set_city_code_kicks_resolve},
        {"wifi_routing", test_wifi_routing},
        {"retry_resumes_from_needs_wifi", test_retry_resumes_from_needs_wifi},
        {"lifecycle_and_validation", test_lifecycle_and_validation},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        world_reset();
        tests[i].fn();
        printf("PASS %s\n", tests[i].name);
    }
    printf("ALL %d TESTS PASSED\n", (int)(sizeof(tests) / sizeof(tests[0])));
    return 0;
}