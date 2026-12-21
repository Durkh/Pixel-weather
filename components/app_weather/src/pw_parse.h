// SPDX-License-Identifier: Apache-2.0
/* Open-Meteo JSON -> component structs (private to app_weather; pure parsing,
 * no I/O). Host unit tests compile pw_json.c + pw_parse.c directly against
 * captured fixtures (tests/fixtures/). See tests/README.md. */
#pragma once

#include "app_weather.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Geocoding SEARCH response ({"results":[...]}): picks the Brazil-prioritized
 * entry — the first result with country_code "BR", else the first result.
 * ESP_OK with `out` filled; ESP_ERR_NOT_FOUND when the response carries no
 * results (unmatched name); ESP_ERR_INVALID_RESPONSE when the shape is
 * malformed (no results array, or a result without usable coordinates);
 * ESP_ERR_NO_MEM on allocation failure. `out` is zeroized on failure. */
esp_err_t pw_parse_geocode_search(const char *json_text, pw_location_t *out);

/* Geocoding GET-BY-ID response (a bare location object from /v1/get?id=):
 * ESP_OK with `out` filled; ESP_ERR_INVALID_RESPONSE when the object is
 * malformed or carries an API error payload; ESP_ERR_NO_MEM on allocation
 * failure. `out` is zeroized on failure. */
esp_err_t pw_parse_geocode_id(const char *json_text, pw_location_t *out);

/* Forecast response (current + hourly + daily): requires a parseable
 * `current` object and `hourly`/`daily` time arrays; missing optional scalar
 * fields become NaN (floats) or -1 (codes). The hourly series starts at the
 * current hour and runs forward, capped at PW_HOURLY_SLOTS; the daily series
 * starts today, capped at PW_DAILY_SLOTS. ESP_OK / ESP_ERR_INVALID_RESPONSE /
 * ESP_ERR_NO_MEM. `out` is zeroized on failure. */
esp_err_t pw_parse_forecast(const char *json_text, pw_weather_snapshot_t *out);

/* Air-quality response: merges the `current` block (pm10, pm2_5,
 * european_aqi, us_aqi) into an already-parsed snapshot and sets
 * aqi_valid. ESP_OK / ESP_ERR_INVALID_RESPONSE (missing or malformed
 * `current`) / ESP_ERR_NO_MEM. Does not touch other snapshot fields. */
esp_err_t pw_parse_air_quality(const char *json_text, pw_weather_snapshot_t *out);

#ifdef __cplusplus
}
#endif