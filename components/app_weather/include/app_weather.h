// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Skyline states
 *
 * The enumerators are the manifest keys of
 * components/app_ui/assets/skyline/manifest.json (Task 4), in manifest order.
 * The wmo->state table in src/pw_wmo_table.h is GENERATED from that manifest
 * by tools/gen_wmo_table.py so the two can never drift; tests/test_app_weather.py
 * re-runs the generator and diffs the committed table.
 *
 * A state id does NOT encode day/night: the skyline sheets are day/night
 * paired, and Task 6 picks the sheet variant from its own is_day computation.
 * ------------------------------------------------------------------------ */
typedef enum {
    PW_STATE_CLEAR = 0,
    PW_STATE_MAINLY_CLEAR,
    PW_STATE_PARTLY_CLOUDY,
    PW_STATE_OVERCAST,
    PW_STATE_FOG,
    PW_STATE_HAZE,
    PW_STATE_DRIZZLE,
    PW_STATE_FREEZING_DRIZZLE,
    PW_STATE_LIGHT_RAIN,
    PW_STATE_RAIN,
    PW_STATE_HEAVY_RAIN,
    PW_STATE_FREEZING_RAIN,
    PW_STATE_LIGHT_SNOW,
    PW_STATE_SNOW,
    PW_STATE_HEAVY_SNOW,
    PW_STATE_SNOW_SHOWERS,
    PW_STATE_SHOWERS,
    PW_STATE_HEAVY_SHOWERS,
    PW_STATE_THUNDERSTORM,
    PW_STATE_THUNDERSTORM_HAIL,
    PW_STATE_COUNT
} pw_state_id_t;

/* Map a WMO interpretation code to a skyline state.
 *
 * Rules (pinned by tests/test_app_weather.py):
 *  - The wmo->state mapping is the committed manifest's (src/pw_wmo_table.h).
 *  - Fog codes (45, 48) always map to PW_STATE_FOG, regardless of visibility.
 *  - Haze: wmo codes 0..3 (the clear/partly-cloudy/overcast family) with
 *    visibility_m in [0, PW_HAZE_VISIBILITY_MAX_M) map to PW_STATE_HAZE;
 *    a negative or NaN visibility never triggers haze.
 *  - Any code not listed by the manifest (including invalid codes such as
 *    49, 52, 62, out-of-range values) falls back to PW_STATE_OVERCAST, the
 *    manifest's generic overcast sky. (The manifest has no distinct "cloudy"
 *    state; overcast is its cloudy-sky fallback.)
 *
 * `is_day` is accepted for API symmetry only (the sheets are day/night paired);
 * it does not influence the returned state id. */
#define PW_HAZE_VISIBILITY_MAX_M 4000.0f
pw_state_id_t pw_weather_state_from_code(int wmo_code, bool is_day, float visibility_m);

/* The manifest key string of a state id (e.g. "partly_cloudy"); NULL when the
 * id is out of range. Suitable for UI/asset-path composition and logs. */
const char *pw_state_name(pw_state_id_t state);

/* ---------------------------------------------------------------------------
 * Location (geocoding)
 * ------------------------------------------------------------------------ */
#define PW_LOCATION_NAME_MAX 64     /* bytes, including NUL */
#define PW_LOCATION_TIMEZONE_MAX 32 /* bytes, including NUL */

typedef struct {
    int32_t geocode_id; /* Open-Meteo geocoding id; -1 when not from a hit. */
    double latitude;
    double longitude;
    char name[PW_LOCATION_NAME_MAX]; /* Resolved display name; empty for a
                                      * "lat,lng" input until a later source
                                      * names it. */
    char timezone[PW_LOCATION_TIMEZONE_MAX]; /* IANA zone from the geocoding
                                              * hit; empty for "lat,lng" input
                                              * (the forecast response carries
                                              * the zone until then). */
    char country_code[3]; /* ISO 3166-1 alpha-2; empty when unknown. */
} pw_location_t;

/* Resolve a city code to a location. Accepted `code` formats:
 *  - a numeric Open-Meteo geocoding id (resolved through the geocoding API),
 *  - "latitude,longitude" decimal degrees (parsed directly, no HTTP),
 *  - a city name (geocoding search; Brazilian results are preferred, then
 *    the top result).
 *
 * On success fills `out` and caches the location in the app-private NVS
 * namespace `pixel_weather` (best effort: a cache-write failure does not fail
 * the resolve; the returned location is unaffected).
 *
 * Returns ESP_OK, or:
 *  - ESP_ERR_INVALID_ARG: NULL/empty `code` or `out`, or a "lat,lng" code
 *    whose values are out of range;
 *  - ESP_ERR_NOT_FOUND: an unknown geocoding id or a name search with no
 *    results;
 *  - other storage/transport errors propagate (e.g. ESP_ERR_NVS_*, ESP_FAIL).
 * `out` is zeroized on failure. Call from task context; no HTTP transport is
 * used for the "lat,lng" format. */
esp_err_t pw_geo_resolve(const char *code, pw_location_t *out);

/* Read the location cached by the last successful pw_geo_resolve().
 * ESP_OK with `out` filled, or ESP_ERR_NOT_FOUND when nothing is cached
 * (namespace missing, key absent or corrupt), or ESP_ERR_INVALID_ARG for a
 * NULL `out`. `out` is zeroized on failure. */
esp_err_t pw_geo_cached_location_get(pw_location_t *out);

/* ---------------------------------------------------------------------------
 * Weather snapshot
 * ------------------------------------------------------------------------ */
#define PW_HOURLY_SLOTS 8 /* >= 6 h required; upcoming hours from now. */
#define PW_DAILY_SLOTS 5  /* Today + 4 days. */

typedef struct {
    int16_t year;   /* City-local calendar fields (the API is queried with */
    int16_t month;  /* timezone=auto, so every timestamp is local wall time). */
    int16_t day;
    int16_t hour;
    int16_t minute;
    bool is_day;             /* Daylight flag for this hour. */
    float temperature_c;     /* NaN when the field was absent. */
    float precipitation_mm;  /* Hour precipitation total; NaN when absent. */
    float wind_speed_kmh;    /* Hour mean wind speed; NaN when absent
                              * (Details wind-history bars, round-9). */
    float wind_gusts_kmh;    /* Hour gust peak; NaN when absent (Details
                              * gust bars, round-9). */
    int16_t weather_code;    /* WMO code; -1 when absent. */
} pw_hourly_point_t;

typedef struct {
    int16_t year;  /* City-local date (hour/minute are always 0). */
    int16_t month;
    int16_t day;
    float temperature_max_c;    /* NaN when absent. */
    float temperature_min_c;    /* NaN when absent. */
    float precipitation_sum_mm; /* NaN when absent. */
    int16_t weather_code;       /* WMO code; -1 when absent. */
} pw_daily_point_t;

/* Everything the Task 7 pages render, in one instance-owned struct. Callers
 * own the memory (heap or static — it is larger than the 128 B stack-buffer
 * budget) and must not keep pointers into it after a later call. */
typedef struct {
    /* Forecast response metadata (timezone=auto). */
    char timezone[PW_LOCATION_TIMEZONE_MAX]; /* IANA zone; empty when absent. */
    int32_t utc_offset_seconds;              /* City offset from UTC. */

    /* Current conditions. */
    int16_t year;
    int16_t month;
    int16_t day;
    int16_t hour;   /* Observation time, city-local wall clock. */
    int16_t minute;
    bool is_day;
    int16_t weather_code; /* WMO code of the current block; -1 when absent. */
    float temperature_c;
    float feels_like_c;
    float humidity_pct;
    float wind_speed_kmh;
    float wind_direction_deg;
    float pressure_hpa;
    float uv_index; /* UV index of the current block; NaN when absent
                     * (Details UV chip value, round-9). */
    float visibility_m;  /* Meters; NaN when absent (haze detection skips it). */
    float precipitation_mm;

    /* Today's sunrise/sunset, city-local wall-clock minutes since midnight
     * (daily.sunrise/sunset, timezone=auto). NaN when absent (e.g. a cached
     * snapshot written before the fields existed). */
    float sunrise_min;
    float sunset_min;

    /* Air quality — best effort: a failed AQI fetch leaves aqi_valid false
     * and the snapshot otherwise usable. */
    bool aqi_valid;
    float pm25_ugm3; /* NaN when absent. */
    float pm10_ugm3; /* NaN when absent. */
    int32_t aqi_european; /* -1 when absent. */
    int32_t aqi_us;       /* -1 when absent. */

    /* Series: hourly starts at the current hour and runs forward (up to
     * PW_HOURLY_SLOTS); daily starts today (up to PW_DAILY_SLOTS). */
    pw_hourly_point_t hourly[PW_HOURLY_SLOTS];
    size_t hourly_count;
    pw_daily_point_t daily[PW_DAILY_SLOTS];
    size_t daily_count;

    /* Unix epoch seconds when the snapshot was assembled; only meaningful
     * after the device clock is synced (Task 6 NTP). 0 when unset. */
    int64_t fetched_at;
} pw_weather_snapshot_t;

/* ---------------------------------------------------------------------------
 * Calendar helpers (pw_time.c)
 *
 * Integer-only proleptic-Gregorian math shared by the UI clock and the
 * Multi-Day weekday labels; host- and firmware-safe (no timegm/timezone).
 * ------------------------------------------------------------------------ */

/* Days since 1970-01-01 (proleptic Gregorian; Hinnant's civil-from-days). */
int64_t pw_days_from_civil(int year, int month, int day);

/* Weekday of a calendar date, 0 = Monday .. 6 = Sunday. */
int pw_weekday_mon0(int year, int month, int day);

/* Unix epoch estimate for the snapshot's city-local observation time
 * (year/month/day/hour/minute + utc_offset_seconds, timezone=auto). Lets
 * the UI show a clock/date before the device clock has NTP sync.
 * 0 when the snapshot or its date fields are unusable (year < 1970). */
int64_t pw_snapshot_local_epoch(const pw_weather_snapshot_t *snap);

/* Fetch current + hourly + daily + air quality for `loc` into `out` in one
 * snapshot (two HTTPS requests: the forecast API and the air-quality API).
 * The AQI request is best effort: its failure leaves `aqi_valid` false and
 * does not fail the call. A malformed forecast response fails with
 * ESP_ERR_INVALID_RESPONSE; a missing `loc`, transport failure or non-200
 * status propagates the corresponding error. `out` is zeroized before parsing and
 * on failure. Call from task context; the HTTP transport uses a 10 s timeout. */
esp_err_t pw_forecast_fetch(const pw_location_t *loc, pw_weather_snapshot_t *out);

/* ---------------------------------------------------------------------------
 * Last-good snapshot cache (app-private NVS)
 * ------------------------------------------------------------------------ */

/* Persist `snapshot` as the last-good snapshot in the app-private NVS
 * namespace `pixel_weather` (blob key `weather_cache`). ESP_OK or the NVS
 * error. NULL `snapshot` is ESP_ERR_INVALID_ARG. */
esp_err_t pw_cache_store(const pw_weather_snapshot_t *snapshot);

/* Load the last-good snapshot. ESP_OK with `out` filled when a cache entry
 * exists and passes its version/size checks; ESP_ERR_NOT_FOUND when nothing
 * is cached (or the entry is corrupt — a corrupt entry is treated as absent);
 * ESP_ERR_INVALID_ARG for a NULL `out`. `out` is zeroized on failure. */
esp_err_t pw_cache_load(pw_weather_snapshot_t *out);

#ifdef __cplusplus
}
#endif