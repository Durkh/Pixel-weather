// SPDX-License-Identifier: Apache-2.0
/* City-code resolution: numeric geocoding id / "lat,lng" / city name, with a
 * Brazil-prioritized name search and an app-private NVS location cache
 * (namespace `pixel_weather`, the app_settings convention). Vibe keys are
 * never touched. The HTTP transport lives in pw_http.c; this file is
 * host-testable through a fake pw_http_get(). */
#include "app_weather.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h" /* PW_APP_NAMESPACE */
#include "nvs.h"
#include "pw_http.h"
#include "pw_parse.h"

#define PW_GEO_CACHE_KEY "geo_location"
#define PW_GEO_BASE_SEARCH "https://geocoding-api.open-meteo.com/v1/search?name="
#define PW_GEO_SEARCH_QUERY "&count=10&language=en&format=json"
#define PW_GEO_BASE_ID "https://geocoding-api.open-meteo.com/v1/get?id="

/* ---- classification ------------------------------------------------------- */

static bool code_is_numeric_id(const char *code)
{
    if (code[0] == '\0') {
        return false;
    }
    for (const char *p = code; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
    }
    return true;
}

typedef enum {
    PW_LATLNG_NO,  /* Not a coordinate pair: treat `code` as a city name. */
    PW_LATLNG_OK,  /* "lat,lng" with both values in range. */
    PW_LATLNG_BAD  /* Coordinate-shaped but out of range. */
} pw_latlng_t;

/* A coordinate part must be fully consumed by strtod and fit a small stack
 * buffer; anything longer cannot be a decimal-degree pair. */
static bool parse_strict_number(const char *text, size_t length, double *out)
{
    char buffer[32];
    if (length == 0 || length > sizeof(buffer) - 1) {
        return false;
    }
    memcpy(buffer, text, length);
    buffer[length] = '\0';
    char *end = NULL;
    const double value = strtod(buffer, &end);
    if (end != buffer + length || !isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

static pw_latlng_t classify_latlng(const char *code, double *lat, double *lon)
{
    const char *comma = strchr(code, ',');
    if (comma == NULL) {
        return PW_LATLNG_NO;
    }
    double first = 0.0;
    double second = 0.0;
    /* A name qualifier ("Recife, Brazil") fails the first part and stays a
     * name search — the geocoding API supports comma-qualified names. */
    if (!parse_strict_number(code, (size_t)(comma - code), &first)) {
        return PW_LATLNG_NO;
    }
    if (!parse_strict_number(comma + 1, strlen(comma + 1), &second)) {
        return PW_LATLNG_NO;
    }
    if (first < -90.0 || first > 90.0 || second < -180.0 || second > 180.0) {
        return PW_LATLNG_BAD;
    }
    *lat = first;
    *lon = second;
    return PW_LATLNG_OK;
}

/* ---- URL building --------------------------------------------------------- */

/* Percent-encode everything outside the unreserved set (RFC 3986); UTF-8
 * bytes are encoded byte-wise. Returns the length written, or (size_t)-1
 * when `cap` is too small (dst is then NUL-terminated empty). */
static size_t url_encode(const char *src, char *dst, size_t cap)
{
    static const char HEX[] = "0123456789ABCDEF";
    size_t out = 0;
    for (const char *p = src; *p != '\0'; ++p) {
        const unsigned char c = (unsigned char)*p;
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
                                c == '~';
        const size_t need = unreserved ? 1 : 3;
        if (out + need + 1 > cap) {
            if (cap > 0) {
                dst[0] = '\0';
            }
            return (size_t)-1;
        }
        if (unreserved) {
            dst[out++] = (char)c;
        } else {
            dst[out++] = '%';
            dst[out++] = HEX[c >> 4];
            dst[out++] = HEX[c & 0x0f];
        }
    }
    if (cap > 0) {
        dst[out] = '\0';
    }
    return out;
}

static char *build_search_url(const char *code)
{
    const size_t prefix = strlen(PW_GEO_BASE_SEARCH);
    const size_t suffix = strlen(PW_GEO_SEARCH_QUERY);
    const size_t cap = prefix + 6 * strlen(code) + suffix + 1;
    char *url = (char *)malloc(cap);
    if (url == NULL) {
        return NULL;
    }
    memcpy(url, PW_GEO_BASE_SEARCH, prefix);
    if (url_encode(code, url + prefix, cap - prefix) == (size_t)-1) {
        free(url);
        return NULL;
    }
    const size_t pos = strlen(url);
    memcpy(url + pos, PW_GEO_SEARCH_QUERY, suffix + 1);
    return url;
}

static char *build_id_url(const char *code)
{
    /* Digits only (classification), so no encoding is needed. */
    const size_t cap = strlen(PW_GEO_BASE_ID) + strlen(code) + 1;
    char *url = (char *)malloc(cap);
    if (url == NULL) {
        return NULL;
    }
    snprintf(url, cap, "%s%s", PW_GEO_BASE_ID, code);
    return url;
}

/* ---- app-private NVS location cache --------------------------------------- */

static esp_err_t geo_cache_store(const pw_location_t *loc)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(handle, PW_GEO_CACHE_KEY, loc, sizeof(*loc));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t pw_geo_cached_location_get(pw_location_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_ERR_NOT_FOUND; /* Namespace not created yet. */
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t length = sizeof(*out);
    err = nvs_get_blob(handle, PW_GEO_CACHE_KEY, out, &length);
    nvs_close(handle);
    if (err == ESP_OK) {
        /* A foreign-sized or coordinate-invalid entry is corrupt: treat it
         * as absent rather than handing the UI nonsense. */
        if (length != sizeof(*out) || !isfinite(out->latitude) || out->latitude < -90.0 ||
            out->latitude > 90.0 || !isfinite(out->longitude) || out->longitude < -180.0 ||
            out->longitude > 180.0) {
            err = ESP_ERR_NOT_FOUND;
        }
    } else if (err == ESP_ERR_NVS_INVALID_LENGTH || err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return err;
}

/* ---- resolve --------------------------------------------------------------- */

/* Shared HTTP tail for the id and name paths: parse the 200 body, or map the
 * status. A 400 from /v1/get?id= means an unknown/invalid id; any other
 * non-200 status is a server/transport fault. */
static esp_err_t parse_http_body(const char *body, long status, bool by_id, pw_location_t *out)
{
    if (status != 200) {
        return (status == 400 && by_id) ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }
    return by_id ? pw_parse_geocode_id(body, out) : pw_parse_geocode_search(body, out);
}

esp_err_t pw_geo_resolve(const char *code, pw_location_t *out)
{
    if (code == NULL || out == NULL || code[0] == '\0') {
        if (out != NULL) {
            memset(out, 0, sizeof(*out));
        }
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    esp_err_t err;
    if (code_is_numeric_id(code)) {
        char *url = build_id_url(code);
        if (url == NULL) {
            return ESP_ERR_NO_MEM;
        }
        long status = 0;
        char *body = NULL;
        err = pw_http_get(url, &status, &body);
        free(url);
        if (err == ESP_OK) {
            err = parse_http_body(body, status, true, out);
        }
        free(body);
    } else {
        double lat = 0.0;
        double lon = 0.0;
        const pw_latlng_t latlng = classify_latlng(code, &lat, &lon);
        if (latlng == PW_LATLNG_BAD) {
            return ESP_ERR_INVALID_ARG; /* Coordinate-shaped but out of range. */
        }
        if (latlng == PW_LATLNG_OK) {
            /* Direct parse: no HTTP, no name/timezone until a later source
             * names the location (the forecast response carries the zone). */
            out->latitude = lat;
            out->longitude = lon;
            out->geocode_id = -1;
            err = ESP_OK;
        } else {
            char *url = build_search_url(code);
            if (url == NULL) {
                return ESP_ERR_NO_MEM;
            }
            long status = 0;
            char *body = NULL;
            err = pw_http_get(url, &status, &body);
            free(url);
            if (err == ESP_OK) {
                err = parse_http_body(body, status, false, out);
            }
            free(body);
        }
    }

    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
        return err;
    }
    /* Best-effort cache: a storage failure must not fail the resolve. */
    (void)geo_cache_store(out);
    return ESP_OK;
}