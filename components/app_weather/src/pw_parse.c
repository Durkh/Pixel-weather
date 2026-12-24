// SPDX-License-Identifier: Apache-2.0
#include "pw_parse.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "pw_json.h"

#define PW_WMO_CODE_ABSENT (-1)
#define PW_GEOCODE_ID_ABSENT (-1)

/* ---- small field helpers ------------------------------------------------ */

static bool number_field(const pw_json_value_t *object, const char *key, double *out)
{
    const pw_json_value_t *value = pw_json_obj_get(object, key);
    if (value == NULL || value->type != PW_JSON_NUMBER) {
        return false;
    }
    *out = value->number;
    return true;
}

static float float_field(const pw_json_value_t *object, const char *key)
{
    double value = 0.0;
    if (!number_field(object, key, &value)) {
        return NAN; /* An absent scalar is "unknown", never a fake zero. */
    }
    return (float)value;
}

static int16_t code_field(const pw_json_value_t *object, const char *key)
{
    double value = 0.0;
    if (!number_field(object, key, &value) || value < -32768.0 || value > 32767.0) {
        return PW_WMO_CODE_ABSENT;
    }
    return (int16_t)value;
}

static int32_t int32_field(const pw_json_value_t *object, const char *key)
{
    double value = 0.0;
    if (!number_field(object, key, &value) || value < -2147483648.0 || value > 2147483647.0) {
        return -1;
    }
    return (int32_t)value;
}

/* Copy a string field into a fixed buffer; absent fields leave `dst`
 * untouched (callers pre-zero it). Overlong values truncate. */
static void copy_string_field(const pw_json_value_t *object, const char *key, char *dst,
                              size_t cap)
{
    const char *text = pw_json_string(pw_json_obj_get(object, key), NULL);
    if (text == NULL) {
        return;
    }
    const size_t length = strlen(text);
    if (length >= cap) {
        memcpy(dst, text, cap - 1);
        dst[cap - 1] = '\0';
        return;
    }
    memcpy(dst, text, length + 1);
}

/* Parse Open-Meteo ISO-8601 wall-clock times: "YYYY-MM-DD" or
 * "YYYY-MM-DDTHH:MM" (an optional ":SS" suffix is accepted and dropped).
 * Times are city-local because every request uses timezone=auto. */
static bool parse_iso_time(const char *text, size_t length, int16_t *year, int16_t *month,
                           int16_t *day, int16_t *hour, int16_t *minute)
{
    static const size_t DATE_PART = 10; /* YYYY-MM-DD */
    if (length < DATE_PART) {
        return false;
    }
    for (size_t i = 0; i < DATE_PART; ++i) {
        const size_t dash = (i == 4 || i == 7);
        const char c = text[i];
        if (dash) {
            if (c != '-') {
                return false;
            }
        } else if (c < '0' || c > '9') {
            return false;
        }
    }
    *year = (int16_t)((text[0] - '0') * 1000 + (text[1] - '0') * 100 + (text[2] - '0') * 10 +
                      (text[3] - '0'));
    *month = (int16_t)((text[5] - '0') * 10 + (text[6] - '0'));
    *day = (int16_t)((text[8] - '0') * 10 + (text[9] - '0'));
    *hour = 0;
    *minute = 0;
    if (*month < 1 || *month > 12 || *day < 1 || *day > 31) {
        return false;
    }
    if (length == DATE_PART) {
        return true; /* Date-only (daily series). */
    }
    /* Accepted datetime shapes: "YYYY-MM-DDTHH:MM" (16) and the seconds
     * variant "YYYY-MM-DDTHH:MM:SS" (19) — what the API emits with
     * timezone=auto. Anything else is malformed. */
    if ((length != DATE_PART + 6 && length != DATE_PART + 9) || text[DATE_PART] != 'T' ||
        text[DATE_PART + 3] != ':') {
        return false;
    }
    for (size_t i = DATE_PART + 1; i <= DATE_PART + 5; ++i) {
        if (i == DATE_PART + 3) {
            continue; /* The ':' separator. */
        }
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    if (length == DATE_PART + 9) {
        if (text[DATE_PART + 6] != ':') {
            return false;
        }
        for (size_t i = DATE_PART + 7; i <= DATE_PART + 8; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return false;
            }
        }
    }
    *hour = (int16_t)((text[DATE_PART + 1] - '0') * 10 + (text[DATE_PART + 2] - '0'));
    *minute = (int16_t)((text[DATE_PART + 4] - '0') * 10 + (text[DATE_PART + 5] - '0'));
    if (*hour > 23 || *minute > 59) {
        return false;
    }
    return true;
}

/* Monotonic ordering key for (date, hour); valid calendar fields only. */
static int64_t time_order_key(int16_t year, int16_t month, int16_t day, int16_t hour)
{
    return ((int64_t)year * 12 + month) * 31 * 24 + (int64_t)day * 24 + hour;
}

/* ---- geocoding ----------------------------------------------------------- */

static esp_err_t fill_location_from_object(const pw_json_value_t *object, pw_location_t *out)
{
    double latitude = 0.0;
    double longitude = 0.0;
    if (!number_field(object, "latitude", &latitude) ||
        !number_field(object, "longitude", &longitude) ||
        !(latitude >= -90.0 && latitude <= 90.0) || !(longitude >= -180.0 && longitude <= 180.0)) {
        return ESP_ERR_INVALID_RESPONSE; /* NaN fails the range comparisons. */
    }
    out->latitude = latitude;
    out->longitude = longitude;
    out->geocode_id = int32_field(object, "id");
    copy_string_field(object, "name", out->name, sizeof(out->name));
    copy_string_field(object, "timezone", out->timezone, sizeof(out->timezone));
    copy_string_field(object, "country_code", out->country_code, sizeof(out->country_code));
    return ESP_OK;
}

esp_err_t pw_parse_geocode_search(const char *json_text, pw_location_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    pw_json_value_t *root = NULL;
    esp_err_t err = pw_json_parse(json_text, &root);
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t result = ESP_ERR_INVALID_RESPONSE;
    const pw_json_value_t *results = pw_json_obj_get(root, "results");
    if (!pw_json_is_array(results)) {
        /* The API omits `results` entirely when nothing matched. */
        result = (results == NULL) ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_RESPONSE;
        goto done;
    }
    if (pw_json_array_size(results) == 0) {
        result = ESP_ERR_NOT_FOUND;
        goto done;
    }
    /* Brazil-prioritized pick: the first BR entry wins over the API's first
     * entry; without any BR entry the API's first entry stands. */
    const pw_json_value_t *picked = NULL;
    for (size_t i = 0; i < pw_json_array_size(results); ++i) {
        const pw_json_value_t *item = pw_json_array_get(results, i);
        if (!pw_json_is_object(item)) {
            result = ESP_ERR_INVALID_RESPONSE;
            goto done;
        }
        if (picked == NULL) {
            picked = item; /* API order: relevance/popularity. */
        }
        const char *country = pw_json_string(pw_json_obj_get(item, "country_code"), NULL);
        if (country != NULL && strcmp(country, "BR") == 0) {
            picked = item;
            break; /* Nothing earlier can outrank the first BR hit. */
        }
    }
    if (picked != NULL) {
        result = fill_location_from_object(picked, out);
    }
done:
    pw_json_free(root);
    if (result != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

esp_err_t pw_parse_geocode_id(const char *json_text, pw_location_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    pw_json_value_t *root = NULL;
    esp_err_t err = pw_json_parse(json_text, &root);
    if (err != ESP_OK) {
        return err;
    }
    esp_err_t result = ESP_ERR_INVALID_RESPONSE;
    if (pw_json_is_object(root) && !pw_json_bool(pw_json_obj_get(root, "error"), false)) {
        result = fill_location_from_object(root, out);
    }
    pw_json_free(root);
    if (result != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return result;
}

/* ---- forecast ------------------------------------------------------------- */

esp_err_t pw_parse_forecast(const char *json_text, pw_weather_snapshot_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    pw_json_value_t *root = NULL;
    esp_err_t err = pw_json_parse(json_text, &root);
    if (err != ESP_OK) {
        return err;
    }
    err = ESP_ERR_INVALID_RESPONSE;
    if (!pw_json_is_object(root)) {
        goto done;
    }

    copy_string_field(root, "timezone", out->timezone, sizeof(out->timezone));
    double offset = 0.0;
    if (number_field(root, "utc_offset_seconds", &offset) && offset >= -86400.0 &&
        offset <= 86400.0) {
        out->utc_offset_seconds = (int32_t)offset;
    }

    const pw_json_value_t *current = pw_json_obj_get(root, "current");
    if (!pw_json_is_object(current)) {
        goto done;
    }
    {
        int16_t year = 0;
        int16_t month = 0;
        int16_t day = 0;
        int16_t hour = 0;
        int16_t minute = 0;
        const char *time_text = pw_json_string(pw_json_obj_get(current, "time"), NULL);
        if (time_text == NULL ||
            !parse_iso_time(time_text, strlen(time_text), &year, &month, &day, &hour, &minute)) {
            goto done; /* The current block is the snapshot's anchor; it must parse. */
        }
        out->year = year;
        out->month = month;
        out->day = day;
        out->hour = hour;
        out->minute = minute;
    }
    out->is_day = pw_json_bool(pw_json_obj_get(current, "is_day"), false);
    out->weather_code = code_field(current, "weather_code");
    out->temperature_c = float_field(current, "temperature_2m");
    out->feels_like_c = float_field(current, "apparent_temperature");
    out->humidity_pct = float_field(current, "relative_humidity_2m");
    out->wind_speed_kmh = float_field(current, "wind_speed_10m");
    out->wind_direction_deg = float_field(current, "wind_direction_10m");
    out->pressure_hpa = float_field(current, "surface_pressure");
    out->uv_index = float_field(current, "uv_index");
    out->visibility_m = float_field(current, "visibility");
    out->precipitation_mm = float_field(current, "precipitation");

    /* Hourly series: parallel arrays keyed by the `time` array; each optional
     * column degrades to NaN/-1 independently. */
    const pw_json_value_t *hourly = pw_json_obj_get(root, "hourly");
    const pw_json_value_t *hourly_times =
        pw_json_is_object(hourly) ? pw_json_obj_get(hourly, "time") : NULL;
    if (!pw_json_is_array(hourly_times) || pw_json_array_size(hourly_times) == 0) {
        goto done;
    }
    const pw_json_value_t *hourly_temps = pw_json_obj_get(hourly, "temperature_2m");
    const pw_json_value_t *hourly_precip = pw_json_obj_get(hourly, "precipitation");
    const pw_json_value_t *hourly_codes = pw_json_obj_get(hourly, "weather_code");
    const pw_json_value_t *hourly_days = pw_json_obj_get(hourly, "is_day");
    const pw_json_value_t *hourly_winds = pw_json_obj_get(hourly, "wind_speed_10m");
    const pw_json_value_t *hourly_gusts = pw_json_obj_get(hourly, "wind_gusts_10m");
    const int64_t current_key = time_order_key(out->year, out->month, out->day, out->hour);
    size_t start = 0;
    bool start_found = false;
    const size_t hourly_total = pw_json_array_size(hourly_times);
    for (size_t i = 0; i < hourly_total && !start_found; ++i) {
        const char *text = pw_json_string(pw_json_array_get(hourly_times, i), NULL);
        if (text == NULL) {
            continue;
        }
        int16_t y, mo, d, h, mi;
        if (!parse_iso_time(text, strlen(text), &y, &mo, &d, &h, &mi)) {
            continue;
        }
        if (time_order_key(y, mo, d, h) >= current_key) {
            start = i;
            start_found = true;
        }
    }
    if (!start_found) {
        start = 0; /* Current time beyond the series: keep the earliest hours. */
    }
    for (size_t i = start; i < hourly_total && out->hourly_count < PW_HOURLY_SLOTS; ++i) {
        const char *text = pw_json_string(pw_json_array_get(hourly_times, i), NULL);
        if (text == NULL) {
            continue;
        }
        pw_hourly_point_t point;
        memset(&point, 0, sizeof(point));
        if (!parse_iso_time(text, strlen(text), &point.year, &point.month, &point.day,
                            &point.hour, &point.minute)) {
            continue; /* Skip a malformed entry; alignment is positional. */
        }
        point.is_day = pw_json_bool(pw_json_array_get(hourly_days, i), false);
        const pw_json_value_t *temp = pw_json_array_get(hourly_temps, i);
        point.temperature_c =
            (temp != NULL && temp->type == PW_JSON_NUMBER) ? (float)temp->number : NAN;
        const pw_json_value_t *precip = pw_json_array_get(hourly_precip, i);
        point.precipitation_mm =
            (precip != NULL && precip->type == PW_JSON_NUMBER) ? (float)precip->number : NAN;
        const pw_json_value_t *wind = pw_json_array_get(hourly_winds, i);
        point.wind_speed_kmh =
            (wind != NULL && wind->type == PW_JSON_NUMBER) ? (float)wind->number : NAN;
        const pw_json_value_t *gust = pw_json_array_get(hourly_gusts, i);
        point.wind_gusts_kmh =
            (gust != NULL && gust->type == PW_JSON_NUMBER) ? (float)gust->number : NAN;
        const pw_json_value_t *code = pw_json_array_get(hourly_codes, i);
        point.weather_code =
            (code != NULL && code->type == PW_JSON_NUMBER && code->number >= -32768.0 &&
             code->number <= 32767.0)
                ? (int16_t)code->number
                : PW_WMO_CODE_ABSENT;
        out->hourly[out->hourly_count++] = point;
    }

    /* Daily series: the first PW_DAILY_SLOTS days (today onward). */
    const pw_json_value_t *daily = pw_json_obj_get(root, "daily");
    const pw_json_value_t *daily_times =
        pw_json_is_object(daily) ? pw_json_obj_get(daily, "time") : NULL;
    if (!pw_json_is_array(daily_times) || pw_json_array_size(daily_times) == 0) {
        goto done;
    }
    const pw_json_value_t *daily_codes = pw_json_obj_get(daily, "weather_code");
    const pw_json_value_t *daily_max = pw_json_obj_get(daily, "temperature_2m_max");
    const pw_json_value_t *daily_min = pw_json_obj_get(daily, "temperature_2m_min");
    const pw_json_value_t *daily_sum = pw_json_obj_get(daily, "precipitation_sum");
    const pw_json_value_t *daily_sunrise = pw_json_obj_get(daily, "sunrise");
    const pw_json_value_t *daily_sunset = pw_json_obj_get(daily, "sunset");
    const size_t daily_total = pw_json_array_size(daily_times);
    for (size_t i = 0; i < daily_total && out->daily_count < PW_DAILY_SLOTS; ++i) {
        /* Today's sunrise/sunset (local wall-clock minutes since midnight,
         * timezone=auto). Parsed once from the first day entry; a missing
         * or malformed value leaves the snapshot fields NaN (unknown). */
        if (out->daily_count == 0) {
            out->sunrise_min = NAN;
            out->sunset_min = NAN;
            const pw_json_value_t *rise = pw_json_array_get(daily_sunrise, i);
            const pw_json_value_t *set = pw_json_array_get(daily_sunset, i);
            for (int k = 0; k < 2; ++k) {
                const pw_json_value_t *value = (k == 0) ? rise : set;
                const char *text =
                    (value != NULL && value->type == PW_JSON_STRING) ? value->string : NULL;
                if (text == NULL) {
                    continue;
                }
                int16_t y, mo, d, h, mi;
                if (!parse_iso_time(text, strlen(text), &y, &mo, &d, &h, &mi)) {
                    continue;
                }
                const float minutes = (float)(h * 60 + mi);
                if (k == 0) {
                    out->sunrise_min = minutes;
                } else {
                    out->sunset_min = minutes;
                }
            }
        }
        const char *text = pw_json_string(pw_json_array_get(daily_times, i), NULL);
        if (text == NULL) {
            continue;
        }
        pw_daily_point_t point;
        memset(&point, 0, sizeof(point));
        /* Daily entries are dates; absorb any time part into locals so the
         * point's (always-zero) hour/minute convention holds. */
        int16_t hour = 0;
        int16_t minute = 0;
        if (!parse_iso_time(text, strlen(text), &point.year, &point.month, &point.day,
                            &hour, &minute)) {
            continue;
        }
        const pw_json_value_t *value = pw_json_array_get(daily_codes, i);
        point.weather_code =
            (value != NULL && value->type == PW_JSON_NUMBER && value->number >= -32768.0 &&
             value->number <= 32767.0)
                ? (int16_t)value->number
                : PW_WMO_CODE_ABSENT;
        value = pw_json_array_get(daily_max, i);
        point.temperature_max_c =
            (value != NULL && value->type == PW_JSON_NUMBER) ? (float)value->number : NAN;
        value = pw_json_array_get(daily_min, i);
        point.temperature_min_c =
            (value != NULL && value->type == PW_JSON_NUMBER) ? (float)value->number : NAN;
        value = pw_json_array_get(daily_sum, i);
        point.precipitation_sum_mm =
            (value != NULL && value->type == PW_JSON_NUMBER) ? (float)value->number : NAN;
        out->daily[out->daily_count++] = point;
    }

    err = ESP_OK;
done:
    pw_json_free(root);
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return err;
}

/* ---- air quality ---------------------------------------------------------- */

esp_err_t pw_parse_air_quality(const char *json_text, pw_weather_snapshot_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    pw_json_value_t *root = NULL;
    esp_err_t err = pw_json_parse(json_text, &root);
    if (err != ESP_OK) {
        return err;
    }
    err = ESP_ERR_INVALID_RESPONSE;
    const pw_json_value_t *current =
        pw_json_is_object(root) ? pw_json_obj_get(root, "current") : NULL;
    if (pw_json_is_object(current)) {
        /* Require at least one known AQI field: a document without any of
         * them (e.g. a forecast response served at the wrong endpoint) must
         * not masquerade as valid air-quality data. */
        const bool has_aqi_field = pw_json_obj_get(current, "pm2_5") != NULL ||
                                   pw_json_obj_get(current, "pm10") != NULL ||
                                   pw_json_obj_get(current, "european_aqi") != NULL ||
                                   pw_json_obj_get(current, "us_aqi") != NULL;
        if (has_aqi_field) {
            out->pm25_ugm3 = float_field(current, "pm2_5");
            out->pm10_ugm3 = float_field(current, "pm10");
            out->aqi_european = int32_field(current, "european_aqi");
            out->aqi_us = int32_field(current, "us_aqi");
            out->aqi_valid = true;
            err = ESP_OK;
        }
    }
    pw_json_free(root);
    return err;
}