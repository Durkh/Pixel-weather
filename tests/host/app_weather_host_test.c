// SPDX-License-Identifier: Apache-2.0
/* Host-side unit tests for components/app_weather (fake SDK + test cases).
 *
 * Compiled and run by tests/test_app_weather.py against the real component
 * sources (pw_json.c, pw_parse.c, pw_geo.c, pw_forecast.c, pw_cache.c,
 * pw_state.c) and the committed fixtures in tests/fixtures/ (real Open-Meteo
 * captures; provenance in tests/fixtures/README.md). pw_http.c is the ONLY
 * file excluded: this fixture supplies a fake pw_http_get(), so the tests
 * exercise URL building, classification, parsing, caching and the state
 * selector without any network.
 *
 * Brief-mandated cases: valid forecast JSON -> snapshot fields; empty /
 * malformed JSON -> error; geocode "São Paulo" -> Brazil-prioritized pick;
 * geocode "lat,lng" -> direct parse with no HTTP; invalid geocoding id ->
 * ESP_ERR_NOT_FOUND. Plus the controller ruling's state-selector rules
 * (manifest-derived mapping, haze, fog, unknown-code fallback) and the
 * NVS cache contracts. The counting allocator interposer below additionally
 * guards the review fixes: JSON DOM peak allocation is O(document) (C1),
 * allocation failures report ESP_ERR_NO_MEM (M1), and an oversized cached
 * blob (NVS INVALID_LENGTH) reads as absent (M2).
 *
 * The fake NVS enforces the storage contract: app_weather may only open the
 * app-private `pixel_weather` namespace (any other namespace trips an
 * assert), and every handle must be closed before each test ends. */
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "sdk.h"
#include "app_weather.h"
#include "pw_http.h"
#include "pw_json.h"
#include "pw_parse.h"

/* UTF-8 "São Paulo" as the APIs return/store it. */
#define NAME_SAO_PAULO "S\xc3\xa3o Paulo"

/* ---- Counting allocator interposer ----------------------------------------
 * This binary defines malloc/calloc/realloc/free, so every heap allocation
 * from the test fixture AND the component sources flows through here (the
 * executable's definitions win over libc's for static objects; libc-internal
 * allocations such as stdio buffers use glibc's own and are unaffected).
 * Blocks are carved from a static pool with a size header immediately before
 * each payload; free() retires a block without reusing it — the pool is
 * sized far above the whole run's footprint — which still tracks exact
 * live/peak bytes. That gives the C1 regression guard a real peak-heap
 * measurement of the JSON DOM, plus failure injection for the OOM contract
 * (M1). */
#define TEST_POOL_SIZE (16u * 1024u * 1024u)

typedef struct {
    size_t size; /* Requested payload bytes; header sits before the payload. */
} alloc_header_t;

static uint8_t g_test_pool[TEST_POOL_SIZE];
static size_t g_pool_used;
static size_t g_alloc_live; /* Bytes currently held (fixtures + live DOMs). */
static size_t g_alloc_peak; /* Peak of g_alloc_live since the last baseline. */
static bool g_alloc_fail;   /* Failure injection for the OOM contract test. */

void *malloc(size_t size)
{
    if (g_alloc_fail) {
        return NULL;
    }
    const size_t payload = (size != 0) ? size : 1;
    const size_t offset = (g_pool_used + sizeof(alloc_header_t) + 15u) & ~(size_t)15u;
    if (offset + sizeof(alloc_header_t) + payload > TEST_POOL_SIZE) {
        fprintf(stderr, "test allocator: pool exhausted\n");
        abort();
    }
    alloc_header_t *header = (alloc_header_t *)(g_test_pool + offset);
    header->size = size;
    g_pool_used = offset + sizeof(alloc_header_t) + payload;
    g_alloc_live += size;
    if (g_alloc_live > g_alloc_peak) {
        g_alloc_peak = g_alloc_live;
    }
    return g_test_pool + offset + sizeof(alloc_header_t);
}

void *calloc(size_t count, size_t size)
{
    if (size != 0 && count > SIZE_MAX / size) {
        return NULL;
    }
    void *ptr = malloc(count * size);
    if (ptr != NULL) {
        memset(ptr, 0, count * size);
    }
    return ptr;
}

void *realloc(void *ptr, size_t size)
{
    if (ptr == NULL) {
        return malloc(size);
    }
    const alloc_header_t *old_header =
        (const alloc_header_t *)((uint8_t *)ptr - sizeof(alloc_header_t));
    void *grown = malloc(size);
    if (grown == NULL) {
        return NULL; /* The caller's block stays valid. */
    }
    memcpy(grown, ptr, old_header->size < size ? old_header->size : size);
    g_alloc_live -= old_header->size; /* The old block retires; the pool
                                       * never reclaims (bump allocator). */
    return grown;
}

void free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }
    const alloc_header_t *header =
        (const alloc_header_t *)((uint8_t *)ptr - sizeof(alloc_header_t));
    g_alloc_live -= header->size;
}

/* ---- Fake NVS store (blob-capable; app-private namespace only) ----------- */

fake_entry_t g_entries[FAKE_MAX_ENTRIES];
size_t g_entry_count;
fake_handle_t g_handles[FAKE_MAX_HANDLES];
unsigned g_open_count, g_close_count, g_commit_count;
esp_err_t g_open_error, g_commit_error;

static fake_entry_t *find_entry(const char *ns, const char *key);

void fake_reset(void)
{
    memset(g_entries, 0, sizeof(g_entries));
    memset(g_handles, 0, sizeof(g_handles));
    g_entry_count = 0;
    g_open_count = g_close_count = g_commit_count = 0;
    g_open_error = g_commit_error = ESP_OK;
}

static fake_entry_t *find_or_create_entry(const char *ns, const char *key)
{
    fake_entry_t *entry = find_entry(ns, key);
    if (entry == NULL) {
        assert(g_entry_count < FAKE_MAX_ENTRIES);
        entry = &g_entries[g_entry_count++];
        strcpy(entry->ns, ns);
        strcpy(entry->key, key);
    }
    return entry;
}

static fake_entry_t *find_entry(const char *ns, const char *key)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (strcmp(g_entries[i].ns, ns) == 0 && strcmp(g_entries[i].key, key) == 0) {
            return &g_entries[i];
        }
    }
    return NULL;
}

static fake_handle_t *handle_of(nvs_handle_t handle)
{
    assert(handle >= 1 && handle <= FAKE_MAX_HANDLES);
    assert(g_handles[handle - 1].live);
    return &g_handles[handle - 1];
}

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    assert(ns != NULL && out != NULL);
    /* The storage contract: app_weather touches the app-private namespace
     * only — never a Vibe namespace, never another partition. */
    assert(strcmp(ns, "pixel_weather") == 0);
    if (g_open_error != ESP_OK) {
        return g_open_error;
    }
    if (mode == NVS_READONLY) {
        bool ns_exists = false;
        for (size_t i = 0; i < g_entry_count; ++i) {
            if (strcmp(g_entries[i].ns, ns) == 0) {
                ns_exists = true;
                break;
            }
        }
        if (!ns_exists) {
            return ESP_ERR_NVS_NOT_FOUND; /* Real NVS semantics. */
        }
    }
    for (size_t i = 0; i < FAKE_MAX_HANDLES; ++i) {
        if (!g_handles[i].live) {
            g_handles[i].live = true;
            strcpy(g_handles[i].ns, ns);
            g_handles[i].mode = mode;
            *out = (nvs_handle_t)(i + 1);
            ++g_open_count;
            return ESP_OK;
        }
    }
    return ESP_ERR_NO_MEM;
}

esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t length)
{
    fake_handle_t *h = handle_of(handle);
    assert(h->mode != NVS_READONLY);
    assert(data != NULL && length <= FAKE_BLOB_MAX);
    fake_entry_t *entry = find_or_create_entry(h->ns, key);
    entry->type = FAKE_TYPE_BLOB;
    memcpy(entry->blob, data, length);
    entry->blob_len = length;
    return ESP_OK;
}

esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *length)
{
    const fake_entry_t *entry = find_entry(handle_of(handle)->ns, key);
    if (entry == NULL) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (entry->type != FAKE_TYPE_BLOB) {
        return ESP_ERR_NVS_TYPE_MISMATCH;
    }
    if (*length < entry->blob_len) {
        return ESP_ERR_NVS_INVALID_LENGTH; /* Real NVS never truncates. */
    }
    memcpy(out, entry->blob, entry->blob_len);
    *length = entry->blob_len;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle_of(handle);
    if (g_commit_error != ESP_OK) {
        return g_commit_error;
    }
    ++g_commit_count;
    return ESP_OK;
}

void nvs_close(nvs_handle_t handle)
{
    g_handles[handle - 1].live = false;
    ++g_close_count;
}

unsigned fake_live_handles(void)
{
    unsigned live = 0;
    for (size_t i = 0; i < FAKE_MAX_HANDLES; ++i) {
        live += g_handles[i].live;
    }
    return live;
}

bool fake_find_blob(const char *ns, const char *key, const void **data, size_t *length)
{
    const fake_entry_t *entry = find_entry(ns, key);
    if (entry == NULL || entry->type != FAKE_TYPE_BLOB) {
        return false;
    }
    *data = entry->blob;
    *length = entry->blob_len;
    return true;
}

/* ---- Fake HTTP transport (stands in for pw_http.c) ------------------------ */

static long g_http_status;
static const char *g_http_body;
/* Optional scripted body for the SECOND request (NULL: repeat g_http_body).
 * pw_forecast_fetch() issues two requests (forecast, then air quality), so
 * this lets a test script the AQI response independently. */
static const char *g_http_body_second;
static esp_err_t g_http_error;
static unsigned g_http_calls;
static char g_http_last_url[1024];

static void http_reset(void)
{
    g_http_status = 200;
    g_http_body = "";
    g_http_body_second = NULL;
    g_http_error = ESP_OK;
    g_http_calls = 0;
    g_http_last_url[0] = '\0';
}

esp_err_t pw_http_get(const char *url, long *status_out, char **body_out)
{
    assert(url != NULL && status_out != NULL && body_out != NULL);
    ++g_http_calls;
    snprintf(g_http_last_url, sizeof(g_http_last_url), "%s", url);
    *status_out = 0;
    *body_out = NULL;
    if (g_http_error != ESP_OK) {
        return g_http_error;
    }
    *status_out = g_http_status;
    const char *response = (g_http_calls == 2 && g_http_body_second != NULL)
                               ? g_http_body_second
                               : g_http_body;
    const size_t length = strlen(response);
    char *body = malloc(length + 1);
    if (body == NULL) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(body, response, length + 1);
    *body_out = body;
    return ESP_OK;
}

/* ---- Fixtures -------------------------------------------------------------- */

static char *fx_forecast;
static char *fx_forecast_empty;
static char *fx_forecast_malformed;
static char *fx_geocode_sp;
static char *fx_geocode_br_priority;
static char *fx_geocode_id;
static char *fx_geocode_empty;
static char *fx_geocode_error;
static char *fx_air;

static char *read_fixture(const char *dir, const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "missing fixture: %s\n", path);
        exit(2);
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    assert(size >= 0);
    char *text = malloc((size_t)size + 1);
    assert(text != NULL);
    const size_t read = fread(text, 1, (size_t)size, file);
    fclose(file);
    assert(read == (size_t)size);
    text[read] = '\0';
    return text;
}

static void load_fixtures(const char *dir)
{
    fx_forecast = read_fixture(dir, "forecast_sao_paulo.json");
    fx_forecast_empty = read_fixture(dir, "forecast_empty.json");
    fx_forecast_malformed = read_fixture(dir, "forecast_malformed.json");
    fx_geocode_sp = read_fixture(dir, "geocode_sao_paulo.json");
    fx_geocode_br_priority = read_fixture(dir, "geocode_brazil_priority.json");
    fx_geocode_id = read_fixture(dir, "geocode_id_sao_paulo.json");
    fx_geocode_empty = read_fixture(dir, "geocode_empty.json");
    fx_geocode_error = read_fixture(dir, "geocode_error.json");
    fx_air = read_fixture(dir, "air_quality_sao_paulo.json");
}

/* ---- Test cases ------------------------------------------------------------- */

static bool near(float value, float expected)
{
    return fabsf(value - expected) < 0.001f;
}

static void snapshot_zeroed(const pw_weather_snapshot_t *snap)
{
    static const pw_weather_snapshot_t zero;
    assert(memcmp(snap, &zero, sizeof(*snap)) == 0);
}

/* Brief case 1: valid forecast JSON -> snapshot fields parsed correctly. */
static void test_forecast_valid_parses_snapshot(void)
{
    pw_weather_snapshot_t snap;
    memset(&snap, 0xCD, sizeof(snap));
    assert(pw_parse_forecast(fx_forecast, &snap) == ESP_OK);

    /* Current block (fixture: 2026-12-21T11:30, America/Sao_Paulo). */
    assert(snap.year == 2026 && snap.month == 12 && snap.day == 21);
    assert(snap.hour == 11 && snap.minute == 30);
    assert(snap.is_day == true);
    assert(snap.weather_code == 1);
    assert(near(snap.temperature_c, 30.3f));
    assert(near(snap.feels_like_c, 36.2f));
    assert(near(snap.humidity_pct, 54.0f));
    assert(near(snap.wind_speed_kmh, 5.8f));
    assert(near(snap.wind_direction_deg, 277.0f));
    assert(near(snap.pressure_hpa, 933.6f));
    assert(near(snap.uv_index, 7.6f));
    assert(near(snap.visibility_m, 25680.0f));
    assert(near(snap.precipitation_mm, 0.0f));
    assert(strcmp(snap.timezone, "America/Sao_Paulo") == 0);
    assert(snap.utc_offset_seconds == -10800);
    assert(snap.aqi_valid == false); /* Forecast parsing never claims AQI. */
    assert(snap.fetched_at == 0);    /* The pure parser sets no clock value. */

    /* Hourly series: 8 slots starting at the current hour (11:00), values
     * cross-checked against the fixture arrays at index 11..18. */
    assert(snap.hourly_count == PW_HOURLY_SLOTS);
    static const float expected_temps[8] = {29.7f, 30.9f, 31.7f, 31.7f, 31.3f, 28.1f, 27.9f,
                                            27.0f};
    static const float expected_precip[8] = {0.0f, 0.0f, 0.0f, 0.0f, 0.2f, 1.3f, 0.9f, 0.1f};
    /* Round-9 synthetic wind columns (tests/fixtures/README.md): the
     * Details histogram/gust wiring parses these per-index. */
    static const float expected_winds[8] = {10.7f, 14.4f, 3.1f,  6.8f,
                                            10.5f, 14.2f, 2.9f,  6.6f};
    static const float expected_gusts[8] = {22.8f, 29.4f, 9.1f,  15.7f,
                                            22.4f, 29.1f, 8.7f,  15.4f};
    static const int16_t expected_codes[8] = {1, 0, 1, 3, 95, 80, 53, 51};
    for (size_t i = 0; i < PW_HOURLY_SLOTS; ++i) {
        const pw_hourly_point_t *point = &snap.hourly[i];
        assert(point->year == 2026 && point->month == 12 && point->day == 21);
        assert(point->hour == (int16_t)(11 + (int)i));
        assert(point->minute == 0);
        assert(near(point->temperature_c, expected_temps[i]));
        assert(near(point->precipitation_mm, expected_precip[i]));
        assert(near(point->wind_speed_kmh, expected_winds[i]));
        assert(near(point->wind_gusts_kmh, expected_gusts[i]));
        assert(point->weather_code == expected_codes[i]);
        /* The capture has no hourly is_day column (the device request adds
         * it); an absent column must degrade to false, not garbage. */
        assert(point->is_day == false);
    }

    /* Daily series: the first 5 of the fixture's 7 days. */
    assert(snap.daily_count == PW_DAILY_SLOTS);
    static const int16_t expected_days[5] = {21, 22, 23, 24, 25};
    static const int16_t expected_daily_codes[5] = {95, 95, 3, 51, 53};
    for (size_t i = 0; i < PW_DAILY_SLOTS; ++i) {
        const pw_daily_point_t *point = &snap.daily[i];
        assert(point->year == 2026 && point->month == 12);
        assert(point->day == expected_days[i]);
        assert(point->weather_code == expected_daily_codes[i]);
    }
    assert(near(snap.daily[0].temperature_max_c, 31.7f));
    assert(near(snap.daily[0].temperature_min_c, 20.3f));
    assert(near(snap.daily[0].precipitation_sum_mm, 2.7f));

    /* Today's sunrise/sunset (fixture: 05:12 / 18:48 local) as minutes
     * since midnight. */
    assert(near(snap.sunrise_min, 5 * 60 + 12));
    assert(near(snap.sunset_min, 18 * 60 + 48));

    /* AQI merge into the same snapshot (real air-quality capture). */
    assert(pw_parse_air_quality(fx_air, &snap) == ESP_OK);
    assert(snap.aqi_valid == true);
    assert(near(snap.pm25_ugm3, 14.8f));
    assert(near(snap.pm10_ugm3, 15.2f));
    assert(snap.aqi_european == 90);
    assert(snap.aqi_us == 72);
    /* The merge leaves the rest of the snapshot untouched. */
    assert(near(snap.temperature_c, 30.3f));
    assert(snap.daily_count == PW_DAILY_SLOTS);

    /* A malformed AQI response is reported, not merged. */
    assert(pw_parse_air_quality("{\"error\":true}", &snap) == ESP_ERR_INVALID_RESPONSE);

    /* Sunrise/sunset absent or malformed degrade to NaN, never fake zeros
     * (the UI keeps its scene defaults instead of showing 00:00). The
     * round-9 wind/UV columns degrade to NaN the same way. */
    assert(pw_parse_forecast(
               "{\"current\":{\"time\":\"2026-12-21T11:30\"},"
               "\"hourly\":{\"time\":[\"2026-12-21T11:00\"]},"
               "\"daily\":{\"time\":[\"2026-12-21\"],\"sunrise\":[\"not-a-time\"],"
               "\"sunset\":[\"\"]}}",
               &snap) == ESP_OK);
    assert(isnan(snap.sunrise_min));
    assert(isnan(snap.sunset_min));
    assert(isnan(snap.uv_index));
    assert(snap.hourly_count == 1);
    assert(isnan(snap.hourly[0].wind_speed_kmh));
    assert(isnan(snap.hourly[0].wind_gusts_kmh));
}

/* Brief case 2: empty/malformed JSON -> error code, output zeroized. */
static void test_forecast_malformed_is_error(void)
{
    pw_weather_snapshot_t snap;
    memset(&snap, 0xCD, sizeof(snap));
    assert(pw_parse_forecast(fx_forecast_malformed, &snap) == ESP_ERR_INVALID_RESPONSE);
    snapshot_zeroed(&snap);

    assert(pw_parse_forecast(fx_forecast_empty, &snap) == ESP_ERR_INVALID_RESPONSE); /* {} */
    snapshot_zeroed(&snap);
    assert(pw_parse_forecast("", &snap) == ESP_ERR_INVALID_RESPONSE);
    snapshot_zeroed(&snap);
    assert(pw_parse_forecast(NULL, &snap) == ESP_ERR_INVALID_ARG);
    snapshot_zeroed(&snap);
    assert(pw_parse_forecast(fx_forecast, NULL) == ESP_ERR_INVALID_ARG);

    /* Geocoding payloads through the same error contract. */
    pw_location_t loc;
    memset(&loc, 0xCD, sizeof(loc));
    assert(pw_parse_geocode_search("{truncated", &loc) == ESP_ERR_INVALID_RESPONSE);
    assert(loc.geocode_id == 0 && loc.name[0] == '\0' && loc.latitude == 0.0);
    assert(pw_parse_geocode_id("{\"reason\":\"boom\",\"error\":true}", &loc) ==
           ESP_ERR_INVALID_RESPONSE);
    assert(pw_parse_geocode_id("[1,2,3]", &loc) == ESP_ERR_INVALID_RESPONSE);
    /* A "result" without usable coordinates is malformed, not silently zero. */
    assert(pw_parse_geocode_search("{\"results\":[{\"id\":5,\"name\":\"Nowhere\"}]}", &loc) ==
           ESP_ERR_INVALID_RESPONSE);
}

/* Brief case 3: geocode name "São Paulo" -> Brazil-prioritized pick.
 * The Brazil-priority fixture is the real capture reordered so the first
 * entries are non-BR (see tests/fixtures/README.md); the pick must still be
 * the BR entry (id 3448439). The untouched real capture must also select it. */
static void test_geocode_name_brazil_priority(void)
{
    pw_location_t loc;
    assert(pw_parse_geocode_search(fx_geocode_br_priority, &loc) == ESP_OK);
    assert(loc.geocode_id == 3448439);
    assert(strcmp(loc.name, NAME_SAO_PAULO) == 0);
    assert(fabs(loc.latitude - (-23.5475)) < 1e-9);
    assert(fabs(loc.longitude - (-46.63611)) < 1e-9);
    assert(strcmp(loc.timezone, "America/Sao_Paulo") == 0);
    assert(strcmp(loc.country_code, "BR") == 0);

    assert(pw_parse_geocode_search(fx_geocode_sp, &loc) == ESP_OK);
    assert(loc.geocode_id == 3448439);

    /* No results (the real empty-response shape) -> NOT_FOUND, zeroized. */
    memset(&loc, 0xCD, sizeof(loc));
    assert(pw_parse_geocode_search(fx_geocode_empty, &loc) == ESP_ERR_NOT_FOUND);
    assert(loc.geocode_id == 0 && loc.name[0] == '\0');

    /* The /v1/get?id= shape: a bare object, not a results array. */
    assert(pw_parse_geocode_id(fx_geocode_id, &loc) == ESP_OK);
    assert(loc.geocode_id == 3448439);
    assert(strcmp(loc.name, NAME_SAO_PAULO) == 0);
    assert(fabs(loc.latitude - (-23.5475)) < 1e-9);
}

/* Brief case 4: geocode "lat,lng" -> direct parse, no HTTP; cached in the
 * app-private NVS namespace. */
static void test_geocode_latlng_direct_no_http(void)
{
    pw_location_t cached;
    assert(pw_geo_cached_location_get(&cached) == ESP_ERR_NOT_FOUND); /* Nothing cached yet. */

    pw_location_t loc;
    assert(pw_geo_resolve("-23.55,-46.63", &loc) == ESP_OK);
    assert(g_http_calls == 0); /* No HTTP for the coordinate format. */
    assert(fabs(loc.latitude - (-23.55)) < 1e-9);
    assert(fabs(loc.longitude - (-46.63)) < 1e-9);
    assert(loc.geocode_id == -1); /* Not from a geocoding hit. */
    assert(loc.name[0] == '\0' && loc.timezone[0] == '\0' && loc.country_code[0] == '\0');

    /* The resolved location is cached under the app-private namespace. */
    assert(pw_geo_cached_location_get(&cached) == ESP_OK);
    assert(cached.latitude == loc.latitude && cached.longitude == loc.longitude);
    const void *blob = NULL;
    size_t blob_len = 0;
    assert(fake_find_blob("pixel_weather", "geo_location", &blob, &blob_len));
    assert(blob_len == sizeof(pw_location_t));

    /* Coordinate-shaped but out of range -> INVALID_ARG, still no HTTP. */
    assert(pw_geo_resolve("999,0", &loc) == ESP_ERR_INVALID_ARG);
    assert(loc.latitude == 0.0 && loc.name[0] == '\0');
    assert(g_http_calls == 0);
    assert(pw_geo_resolve("-23.55", &loc) == ESP_ERR_INVALID_ARG ||
           g_http_calls > 0); /* No comma at all: falls through to name
                               * search (HTTP). Accept either, but never a
                               * silent coordinate misread. */

    /* A comma-qualified NAME ("São Paulo, SP") stays a name search: the
     * geocoding API supports comma qualifiers, so this must hit HTTP with
     * the full string percent-encoded. */
    http_reset();
    g_http_status = 200;
    g_http_body = fx_geocode_sp;
    assert(pw_geo_resolve(NAME_SAO_PAULO ", SP", &loc) == ESP_OK);
    assert(g_http_calls == 1);
    assert(strstr(g_http_last_url, "name=S%C3%A3o%20Paulo%2C%20SP") != NULL);
    assert(loc.geocode_id == 3448439);
}

/* Brief case 5: invalid geocoding id -> NOT_FOUND (the API's real 400
 * payload), plus the id lookup path's URL and status mapping. */
static void test_geocode_invalid_id_not_found(void)
{
    g_http_status = 400;
    g_http_body = fx_geocode_error; /* Real 400 body from /v1/get?id=99999999. */
    pw_location_t loc;
    memset(&loc, 0xCD, sizeof(loc));
    assert(pw_geo_resolve("99999999", &loc) == ESP_ERR_NOT_FOUND);
    assert(g_http_calls == 1);
    assert(strstr(g_http_last_url, "geocoding-api.open-meteo.com/v1/get?id=99999999") != NULL);
    assert(loc.geocode_id == 0 && loc.latitude == 0.0 && loc.name[0] == '\0');

    /* Non-400 failures are faults, not "not found". */
    g_http_status = 500;
    assert(pw_geo_resolve("3448439", &loc) == ESP_FAIL);
    g_http_error = ESP_ERR_TIMEOUT;
    assert(pw_geo_resolve("3448439", &loc) == ESP_ERR_TIMEOUT);
    g_http_error = ESP_OK;

    /* Valid id: /v1/get returns a bare object; resolve fills and caches it. */
    g_http_status = 200;
    g_http_body = fx_geocode_id;
    assert(pw_geo_resolve("3448439", &loc) == ESP_OK);
    assert(loc.geocode_id == 3448439);
    assert(strcmp(loc.name, NAME_SAO_PAULO) == 0);
    assert(strcmp(loc.timezone, "America/Sao_Paulo") == 0);
    pw_location_t cached;
    assert(pw_geo_cached_location_get(&cached) == ESP_OK);
    assert(cached.geocode_id == 3448439);

    /* NULL/empty codes are rejected before any I/O. */
    const unsigned calls_before = g_http_calls;
    assert(pw_geo_resolve(NULL, &loc) == ESP_ERR_INVALID_ARG);
    assert(pw_geo_resolve("", &loc) == ESP_ERR_INVALID_ARG);
    assert(pw_geo_resolve("3448439", NULL) == ESP_ERR_INVALID_ARG);
    assert(g_http_calls == calls_before); /* No extra HTTP from rejected calls. */
}

/* The name-search path: URL shape (percent-encoded UTF-8 name, count,
 * language) and the Brazil pick flowing through resolve. */
static void test_geocode_search_url_and_name_path(void)
{
    g_http_status = 200;
    g_http_body = fx_geocode_sp;
    pw_location_t loc;
    assert(pw_geo_resolve(NAME_SAO_PAULO, &loc) == ESP_OK);
    assert(g_http_calls == 1);
    assert(strstr(g_http_last_url, "https://geocoding-api.open-meteo.com/v1/search?name=") ==
           g_http_last_url); /* The URL starts at the search endpoint. */
    assert(strstr(g_http_last_url, "name=S%C3%A3o%20Paulo") != NULL);
    assert(strstr(g_http_last_url, "count=10") != NULL);
    assert(strstr(g_http_last_url, "language=en") != NULL);
    assert(strstr(g_http_last_url, "format=json") != NULL);
    assert(loc.geocode_id == 3448439);
    assert(strcmp(loc.country_code, "BR") == 0);
}

/* Forecast fetch orchestration through the fake transport: both URLs,
 * snapshot assembly, and the best-effort AQI rule. */
static void test_forecast_fetch_orchestration(void)
{
    g_http_status = 200;
    g_http_body = fx_forecast;
    const pw_location_t loc = {
        .geocode_id = 3448439,
        .latitude = -23.5475,
        .longitude = -46.63611,
        .timezone = "America/Sao_Paulo",
        .name = "São Paulo",
        .country_code = "BR",
    };
    /* The fake repeats one body: the AQI call receives the FORECAST
     * document, whose `current` block has no AQI fields — the parser must
     * reject it instead of merging nonsense. The snapshot still succeeds. */
    pw_weather_snapshot_t snap;
    assert(pw_forecast_fetch(&loc, &snap) == ESP_OK);
    assert(g_http_calls == 2); /* Forecast + best-effort air quality. */
    assert(strstr(g_http_last_url, "air-quality-api.open-meteo.com") != NULL);
    assert(near(snap.temperature_c, 30.3f));
    assert(snap.hourly_count == PW_HOURLY_SLOTS);
    assert(snap.daily_count == PW_DAILY_SLOTS);
    assert(snap.aqi_valid == false); /* Wrong-shape AQI degrades, never fails. */
    assert(snap.fetched_at != 0);    /* The fetch layer stamps the clock. */

    /* Both endpoints healthy: script the AQI capture as the second response
     * and verify the merge into the same snapshot. */
    g_http_calls = 0;
    g_http_body = fx_forecast;
    g_http_body_second = fx_air;
    assert(pw_forecast_fetch(&loc, &snap) == ESP_OK);
    assert(g_http_calls == 2);
    assert(strstr(g_http_last_url, "air-quality-api.open-meteo.com") != NULL);
    assert(snap.aqi_valid == true);
    assert(near(snap.pm25_ugm3, 14.8f));
    assert(snap.aqi_european == 90);
    /* The merge leaves the forecast fields intact. */
    assert(near(snap.temperature_c, 30.3f));
    assert(snap.hourly_count == PW_HOURLY_SLOTS);
    g_http_body_second = NULL;

    /* NULL arguments. */
    assert(pw_forecast_fetch(NULL, &snap) == ESP_ERR_INVALID_ARG);
    assert(pw_forecast_fetch(&loc, NULL) == ESP_ERR_INVALID_ARG);
    snapshot_zeroed(&snap);

    /* Forecast endpoint fault -> error propagates, output zeroized. */
    g_http_status = 503;
    assert(pw_forecast_fetch(&loc, &snap) == ESP_FAIL);
    snapshot_zeroed(&snap);
    g_http_status = 200;
}

/* Ruling: manifest-derived wmo mapping spot checks across all 20 states. */
static void test_state_manifest_mapping_spot_checks(void)
{
    const float clear_visibility = 20000.0f; /* Above the haze threshold. */
    struct {
        int code;
        pw_state_id_t state;
    } cases[] = {
        {0, PW_STATE_CLEAR},
        {1, PW_STATE_MAINLY_CLEAR},
        {2, PW_STATE_PARTLY_CLOUDY},
        {3, PW_STATE_OVERCAST},
        {45, PW_STATE_FOG},
        {48, PW_STATE_FOG},
        {51, PW_STATE_DRIZZLE},
        {53, PW_STATE_DRIZZLE},
        {55, PW_STATE_DRIZZLE},
        {56, PW_STATE_FREEZING_DRIZZLE},
        {57, PW_STATE_FREEZING_DRIZZLE},
        {61, PW_STATE_LIGHT_RAIN},
        {63, PW_STATE_RAIN},
        {65, PW_STATE_HEAVY_RAIN},
        {66, PW_STATE_FREEZING_RAIN},
        {67, PW_STATE_FREEZING_RAIN},
        {71, PW_STATE_LIGHT_SNOW},
        {73, PW_STATE_SNOW},
        {75, PW_STATE_HEAVY_SNOW},
        {77, PW_STATE_LIGHT_SNOW},
        {80, PW_STATE_SHOWERS},
        {81, PW_STATE_SHOWERS},
        {82, PW_STATE_HEAVY_SHOWERS},
        {85, PW_STATE_SNOW_SHOWERS},
        {86, PW_STATE_SNOW_SHOWERS},
        {95, PW_STATE_THUNDERSTORM},
        {96, PW_STATE_THUNDERSTORM_HAIL},
        {99, PW_STATE_THUNDERSTORM_HAIL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        /* is_day must not influence the state (Task 6 picks the sheet). */
        assert(pw_weather_state_from_code(cases[i].code, true, clear_visibility) ==
               cases[i].state);
        assert(pw_weather_state_from_code(cases[i].code, false, clear_visibility) ==
               cases[i].state);
    }
    /* State names are the manifest keys, in enum order. */
    assert(strcmp(pw_state_name(PW_STATE_CLEAR), "clear") == 0);
    assert(strcmp(pw_state_name(PW_STATE_PARTLY_CLOUDY), "partly_cloudy") == 0);
    assert(strcmp(pw_state_name(PW_STATE_HEAVY_RAIN), "heavy_rain") == 0);
    assert(strcmp(pw_state_name(PW_STATE_THUNDERSTORM_HAIL), "thunderstorm_hail") == 0);
    assert(pw_state_name((pw_state_id_t)PW_STATE_COUNT) == NULL);
    assert(pw_state_name((pw_state_id_t)-1) == NULL);
}

/* Ruling: haze and fog rules. */
static void test_state_haze_rule(void)
{
    /* wmo 2 + visibility 3000 -> haze. */
    assert(pw_weather_state_from_code(2, true, 3000.0f) == PW_STATE_HAZE);
    /* The whole clear/partly-cloudy/overcast family. */
    assert(pw_weather_state_from_code(0, false, 3999.0f) == PW_STATE_HAZE);
    assert(pw_weather_state_from_code(1, true, 100.0f) == PW_STATE_HAZE);
    assert(pw_weather_state_from_code(3, false, 0.0f) == PW_STATE_HAZE);
    /* wmo 2 + visibility 10000 -> the mapped wmo state. */
    assert(pw_weather_state_from_code(2, true, 10000.0f) == PW_STATE_PARTLY_CLOUDY);
    /* Boundary: exactly 4000 is NOT haze ("< 4000"). */
    assert(pw_weather_state_from_code(2, true, 4000.0f) == PW_STATE_PARTLY_CLOUDY);
    /* Unknown visibility never triggers haze. */
    assert(pw_weather_state_from_code(2, true, NAN) == PW_STATE_PARTLY_CLOUDY);
    assert(pw_weather_state_from_code(2, true, -1.0f) == PW_STATE_PARTLY_CLOUDY);
    /* wmo 45 -> fog regardless of visibility. */
    assert(pw_weather_state_from_code(45, true, 500.0f) == PW_STATE_FOG);
    assert(pw_weather_state_from_code(48, false, 50.0f) == PW_STATE_FOG);
    /* WMO codes outside the 0..3 family never haze, even with low visibility. */
    assert(pw_weather_state_from_code(51, true, 100.0f) == PW_STATE_DRIZZLE);
    assert(pw_weather_state_from_code(63, true, 100.0f) == PW_STATE_RAIN);
}

/* Ruling: unknown/invalid wmo codes fall back to the manifest's generic
 * overcast sky (the manifest has no distinct "cloudy" state; overcast is its
 * cloudy-sky fallback — see the task report). */
static void test_state_unknown_code_falls_back_overcast(void)
{
    static const int invalid_codes[] = {-1, 4, 49, 52, 62, 98, 100, 999, -100};
    for (size_t i = 0; i < sizeof(invalid_codes) / sizeof(invalid_codes[0]); ++i) {
        assert(pw_weather_state_from_code(invalid_codes[i], true, 20000.0f) ==
               PW_STATE_OVERCAST);
        assert(pw_weather_state_from_code(invalid_codes[i], false, 1000.0f) ==
               PW_STATE_OVERCAST);
    }
}

/* Last-good snapshot cache: roundtrip, absence, corruption, argument checks,
 * and the app-private namespace contract. */
static void test_cache_roundtrip_and_absent(void)
{
    pw_weather_snapshot_t snap;
    assert(pw_cache_load(&snap) == ESP_ERR_NOT_FOUND); /* Nothing cached. */
    snapshot_zeroed(&snap);

    snap.temperature_c = 27.5f;
    snap.weather_code = 63;
    snap.hourly_count = 3;
    snap.hourly[0].temperature_c = 26.0f;
    snap.daily_count = 2;
    snap.timezone[0] = 'E';
    strcpy(snap.timezone, "America/Sao_Paulo");
    snap.fetched_at = 1797206400;
    assert(pw_cache_store(&snap) == ESP_OK);
    assert(g_commit_count == 1);

    pw_weather_snapshot_t loaded;
    memset(&loaded, 0xCD, sizeof(loaded));
    assert(pw_cache_load(&loaded) == ESP_OK);
    assert(memcmp(&loaded, &snap, sizeof(snap)) == 0);

    /* The blob lives under the app-private namespace only. */
    const void *blob = NULL;
    size_t blob_len = 0;
    assert(fake_find_blob("pixel_weather", "weather_cache", &blob, &blob_len));
    assert(blob_len > sizeof(snap)); /* Versioned envelope wraps the snapshot. */

    assert(pw_cache_store(NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_cache_load(NULL) == ESP_ERR_INVALID_ARG);
}

static void test_cache_corrupt_is_not_found(void)
{
    /* Seed a blob with a foreign magic/size: corrupt entries read as absent
     * rather than handing the UI a malformed snapshot. */
    struct corrupt_blob {
        uint32_t magic;
        uint32_t struct_size;
        uint8_t payload[64];
    } corrupt = {.magic = 0xDEADBEEFu, .struct_size = 9999};
    memset(corrupt.payload, 0xAB, sizeof(corrupt.payload));
    /* Write through the fake NVS directly (the component's own store path is
     * covered by the roundtrip test). */
    nvs_handle_t handle;
    assert(nvs_open("pixel_weather", NVS_READWRITE, &handle) == ESP_OK);
    assert(nvs_set_blob(handle, "weather_cache", &corrupt, sizeof(corrupt)) == ESP_OK);
    nvs_close(handle);

    pw_weather_snapshot_t snap;
    memset(&snap, 0xCD, sizeof(snap));
    assert(pw_cache_load(&snap) == ESP_ERR_NOT_FOUND);
    snapshot_zeroed(&snap);

    /* M2: a stored blob LARGER than the current struct — the firmware-
     * downgrade case the struct_size guard exists for — makes NVS report
     * ESP_ERR_NVS_INVALID_LENGTH, which must read as absent instead of
     * leaking raw 0x110C (matching pw_geo_cached_location_get and the
     * app_weather.h "corrupt entry is treated as absent" contract). */
    uint8_t oversized[FAKE_BLOB_MAX];
    memset(oversized, 0xEF, sizeof(oversized));
    /* The oversized blob must exceed the component's read buffer (versioned
     * envelope = snapshot + 8-byte header) to trip the INVALID_LENGTH path. */
    assert(sizeof(oversized) > sizeof(pw_weather_snapshot_t) + 8);
    assert(nvs_open("pixel_weather", NVS_READWRITE, &handle) == ESP_OK);
    assert(nvs_set_blob(handle, "weather_cache", oversized, sizeof(oversized)) == ESP_OK);
    nvs_close(handle);
    memset(&snap, 0xCD, sizeof(snap));
    assert(pw_cache_load(&snap) == ESP_ERR_NOT_FOUND);
    snapshot_zeroed(&snap);
}

/* The geo location cache: corruption and storage faults read as NOT_FOUND /
 * propagate, and the getter rejects NULL. */
static void test_geo_cache_contract(void)
{
    assert(pw_geo_cached_location_get(NULL) == ESP_ERR_INVALID_ARG);

    /* A corrupt (coordinate-invalid) cached blob reads as absent. A numeric
     * code resolves through /v1/get?id=, which serves the bare-object shape. */
    g_http_status = 200;
    g_http_body = fx_geocode_id;
    pw_location_t loc;
    assert(pw_geo_resolve("3448439", &loc) == ESP_OK);
    nvs_handle_t handle;
    assert(nvs_open("pixel_weather", NVS_READWRITE, &handle) == ESP_OK);
    /* Overwrite the cached location with garbage coordinates by storing a
     * foreign-sized blob under the same key. */
    uint8_t garbage[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    assert(nvs_set_blob(handle, "geo_location", garbage, sizeof(garbage)) == ESP_OK);
    nvs_close(handle);
    pw_location_t cached;
    assert(pw_geo_cached_location_get(&cached) == ESP_ERR_NOT_FOUND);
    assert(cached.latitude == 0.0 && cached.name[0] == '\0');

    /* Storage faults propagate from resolve. */
    g_open_error = ESP_ERR_NVS_NOT_INITIALIZED;
    long status = 200;
    (void)status;
    g_http_status = 200;
    assert(pw_geo_resolve("3448439", &loc) == ESP_OK); /* Cache write is
                                                        * best-effort: the
                                                        * resolve still wins. */
    g_open_error = ESP_OK;
}

/* C1 regression guard: the JSON DOM's peak allocation for the committed
 * forecast fixture must be O(document size), never O(document x
 * string-count). Measured 2026-12-21 after the extent-bounded fix with a
 * counting-malloc harness: parsing the 8,159-byte fixture holds 75,580 B
 * simultaneously (9.26x the document — DOM value nodes, decoded strings and
 * key/member arrays; the pre-fix parser held ~1,409 KiB, ~177x the
 * document, because every string allocated all bytes remaining in the
 * document). The bound below is 16x the document size: it fails the pre-fix
 * behavior decisively while leaving ~1.7x headroom over the measured peak
 * for legitimate DOM overhead. If the fixture or the parser changes
 * materially, re-measure and update BOTH the bound and this comment; do not
 * relax the bound without a new measurement. */
#define PW_JSON_FIXTURE_PEAK_FACTOR 16

static void test_json_dom_peak_allocation(void)
{
    const size_t doc_size = strlen(fx_forecast);
    const size_t live_before = g_alloc_live;
    g_alloc_peak = g_alloc_live; /* Baseline: peak across the window only. */

    pw_json_value_t *dom = NULL;
    assert(pw_json_parse(fx_forecast, &dom) == ESP_OK);
    const size_t peak_during = g_alloc_peak;
    pw_json_free(dom);

    assert(peak_during - live_before <= PW_JSON_FIXTURE_PEAK_FACTOR * doc_size);
    /* The whole DOM retires: live bytes return exactly to the baseline. */
    assert(g_alloc_live == live_before);
}

/* M1 contract (pw_json.h): an allocation failure is reported as
 * ESP_ERR_NO_MEM, never misdiagnosed as a malformed server response. */
static void test_json_allocation_failure_is_no_mem(void)
{
    g_alloc_fail = true;
    pw_json_value_t *dom = (pw_json_value_t *)0x1;
    assert(pw_json_parse(fx_forecast, &dom) == ESP_ERR_NO_MEM);
    assert(dom == NULL);
    /* The parse layers propagate it verbatim (not INVALID_RESPONSE). */
    pw_weather_snapshot_t snap;
    memset(&snap, 0xCD, sizeof(snap));
    assert(pw_parse_forecast(fx_forecast, &snap) == ESP_ERR_NO_MEM);
    g_alloc_fail = false;
    /* Sanity: parsing works again once the fault is lifted. */
    assert(pw_json_parse(fx_forecast, &dom) == ESP_OK);
    pw_json_free(dom);
}

/* Round-5 regression: the daily weekday formula was wrong for EVERY date
 * (bad epoch constant + missing leap-year shift). Anchor the shared helper
 * on known weekdays and on the C library for a spread of dates. */
static void test_time_weekday_and_epoch(void)
{
    /* Known weekdays, MON-indexed (0 = Monday). */
    assert(pw_weekday_mon0(1970, 1, 1) == 3);  /* Thursday */
    assert(pw_weekday_mon0(2024, 1, 1) == 0);  /* Monday */
    assert(pw_weekday_mon0(2026, 12, 23) == 2); /* Wednesday (round-5 report) */
    assert(pw_weekday_mon0(2024, 2, 29) == 3); /* Leap day: Thursday */
    /* Cross-check against gmtime over a wide spread (epoch-day rounding). */
    for (int y = 1998; y <= 2031; y++) {
        for (int m = 1; m <= 12; m++) {
            for (int d = 1; d <= 28; d++) { /* 28 keeps every month valid. */
                const time_t t = (time_t)pw_days_from_civil(y, m, d) * 86400;
                const struct tm *tm_utc = gmtime(&t);
                assert(tm_utc != NULL);
                const int glibc_mon0 = (tm_utc->tm_wday + 6) % 7;
                assert(pw_weekday_mon0(y, m, d) == glibc_mon0);
            }
        }
    }
    /* Epoch estimate: city-local wall time minus the UTC offset. */
    pw_weather_snapshot_t snap = {0};
    snap.year = 2026;
    snap.month = 12;
    snap.day = 23;
    snap.hour = 14;
    snap.minute = 32;
    snap.utc_offset_seconds = -3 * 3600; /* America/Sao_Paulo */
    assert(pw_snapshot_local_epoch(&snap) == pw_days_from_civil(2026, 12, 23) * 86400 +
                                            14 * 3600 + 32 * 60 + 3 * 3600);
    snap.year = 1969; /* Unusable date: reported as 0, never a negative epoch. */
    assert(pw_snapshot_local_epoch(&snap) == 0);
    assert(pw_snapshot_local_epoch(NULL) == 0);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <fixtures-dir>\n", argv[0]);
        return 2;
    }
    load_fixtures(argv[1]);

    struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        {"forecast_valid_parses_snapshot", test_forecast_valid_parses_snapshot},
        {"forecast_malformed_is_error", test_forecast_malformed_is_error},
        {"geocode_name_brazil_priority", test_geocode_name_brazil_priority},
        {"geocode_latlng_direct_no_http", test_geocode_latlng_direct_no_http},
        {"geocode_invalid_id_not_found", test_geocode_invalid_id_not_found},
        {"geocode_search_url_and_name_path", test_geocode_search_url_and_name_path},
        {"forecast_fetch_orchestration", test_forecast_fetch_orchestration},
        {"state_manifest_mapping_spot_checks", test_state_manifest_mapping_spot_checks},
        {"state_haze_rule", test_state_haze_rule},
        {"state_unknown_code_falls_back_overcast", test_state_unknown_code_falls_back_overcast},
        {"cache_roundtrip_and_absent", test_cache_roundtrip_and_absent},
        {"cache_corrupt_is_not_found", test_cache_corrupt_is_not_found},
        {"geo_cache_contract", test_geo_cache_contract},
        {"json_dom_peak_allocation", test_json_dom_peak_allocation},
        {"json_allocation_failure_is_no_mem", test_json_allocation_failure_is_no_mem},
        {"time_weekday_and_epoch", test_time_weekday_and_epoch},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        fake_reset();
        http_reset();
        tests[i].fn();
        assert(fake_live_handles() == 0); /* Every handle closed after each test. */
        assert(g_open_count == g_close_count);
        printf("PASS %s\n", tests[i].name);
    }
    printf("ALL %d TESTS PASSED\n", (int)(sizeof(tests) / sizeof(tests[0])));
    return 0;
}