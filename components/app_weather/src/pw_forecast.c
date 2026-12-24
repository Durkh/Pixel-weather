// SPDX-License-Identifier: Apache-2.0
/* Forecast fetch: one snapshot from the forecast API (current + hourly +
 * daily) plus a best-effort air-quality API request (PM2.5/PM10/AQI).
 * Parsing lives in pw_parse.c; the HTTPS transport in pw_http.c. */
#include "app_weather.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "pw_http.h"
#include "pw_parse.h"

#define PW_FORECAST_BASE "https://api.open-meteo.com/v1/forecast"
#define PW_FORECAST_CURRENT "current=temperature_2m,relative_humidity_2m,apparent_temperature" \
                            ",is_day,precipitation,weather_code,surface_pressure,wind_speed_10m" \
                            ",wind_direction_10m,visibility,uv_index"
/* Round-9: the hourly wind columns feed the Details gust bars and the
 * wind-history (next-8h speed) chart, which replaced static mockup art. */
#define PW_FORECAST_HOURLY "hourly=temperature_2m,precipitation,weather_code,is_day" \
                           ",wind_speed_10m,wind_gusts_10m"
#define PW_FORECAST_DAILY "daily=weather_code,temperature_2m_max,temperature_2m_min" \
                          ",precipitation_sum,sunrise,sunset"
#define PW_AIR_QUALITY_BASE "https://air-quality-api.open-meteo.com/v1/air-quality"
#define PW_AIR_QUALITY_CURRENT "current=pm10,pm2_5,european_aqi,us_aqi"

/* The request URLs are a few hundred bytes; heap-allocated with a truncation
 * check keeps them off the task stack (128 B budget). */
#define PW_FORECAST_URL_MAX 512
#define PW_AIR_QUALITY_URL_MAX 320

static char *build_forecast_url(const pw_location_t *loc)
{
    char *url = (char *)malloc(PW_FORECAST_URL_MAX);
    if (url == NULL) {
        return NULL;
    }
    const int written = snprintf(
        url, PW_FORECAST_URL_MAX,
        PW_FORECAST_BASE "?latitude=%.6f&longitude=%.6f&" PW_FORECAST_CURRENT "&" PW_FORECAST_HOURLY
                         "&" PW_FORECAST_DAILY "&timezone=auto&forecast_days=7",
        loc->latitude, loc->longitude);
    if (written < 0 || (size_t)written >= PW_FORECAST_URL_MAX) {
        free(url);
        return NULL;
    }
    return url;
}

static char *build_air_quality_url(const pw_location_t *loc)
{
    char *url = (char *)malloc(PW_AIR_QUALITY_URL_MAX);
    if (url == NULL) {
        return NULL;
    }
    const int written = snprintf(url, PW_AIR_QUALITY_URL_MAX,
                                 PW_AIR_QUALITY_BASE "?latitude=%.6f&longitude=%.6f&"
                                 PW_AIR_QUALITY_CURRENT "&timezone=auto",
                                 loc->latitude, loc->longitude);
    if (written < 0 || (size_t)written >= PW_AIR_QUALITY_URL_MAX) {
        free(url);
        return NULL;
    }
    return url;
}

esp_err_t pw_forecast_fetch(const pw_location_t *loc, pw_weather_snapshot_t *out)
{
    if (loc == NULL || out == NULL) {
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
        }
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    char *url = build_forecast_url(loc);
    if (url == NULL) {
        return ESP_ERR_NO_MEM;
    }
    long status = 0;
    char *body = NULL;
    esp_err_t err = pw_http_get(url, &status, &body);
    free(url);
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
        return err;
    }
    if (status != 200) {
        free(body);
        memset(out, 0, sizeof(*out));
        return ESP_FAIL;
    }
    err = pw_parse_forecast(body, out);
    free(body);
    if (err != ESP_OK) {
        return err; /* pw_parse_forecast zeroizes `out` on failure. */
    }

    /* Meaningful only after the device clock is synced (Task 6 NTP); the
     * cache and the UI treat 0 as "unknown". */
    out->fetched_at = (int64_t)time(NULL);

    /* Air quality is best effort: a failed or malformed AQI response leaves
     * aqi_valid false and does not fail the snapshot. */
    char *air_url = build_air_quality_url(loc);
    if (air_url != NULL) {
        long air_status = 0;
        char *air_body = NULL;
        const esp_err_t air_err = pw_http_get(air_url, &air_status, &air_body);
        free(air_url);
        if (air_err == ESP_OK && air_status == 200 && air_body != NULL) {
            (void)pw_parse_air_quality(air_body, out);
        }
        free(air_body);
    }
    return ESP_OK;
}