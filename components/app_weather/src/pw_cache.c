// SPDX-License-Identifier: Apache-2.0
/* Last-good snapshot cache: one versioned blob in the app-private NVS
 * namespace, following the app_settings storage conventions (namespace
 * `pixel_weather` in the default nvs partition; Vibe keys are never touched).
 */
#include "app_weather.h"

#include <stdlib.h>
#include <string.h>

#include "app_settings.h" /* PW_APP_NAMESPACE */
#include "nvs.h"

#define PW_CACHE_KEY "weather_cache"
#define PW_CACHE_MAGIC 0x50574331u /* 'P','W','C',1 */

typedef struct {
    uint32_t magic;
    uint32_t struct_size; /* sizeof(pw_weather_snapshot_t) at write time. */
    pw_weather_snapshot_t snapshot;
} pw_cache_blob_t;

esp_err_t pw_cache_store(const pw_weather_snapshot_t *snapshot)
{
    if (snapshot == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* The blob (~0.5 KiB) stays off the stack: the 128 B stack-buffer budget
     * applies to task stacks, and the caller's snapshot is instance-owned. */
    pw_cache_blob_t *blob = calloc(1, sizeof(*blob));
    if (blob == NULL) {
        return ESP_ERR_NO_MEM;
    }
    blob->magic = PW_CACHE_MAGIC;
    blob->struct_size = (uint32_t)sizeof(pw_weather_snapshot_t);
    blob->snapshot = *snapshot;

    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, PW_CACHE_KEY, blob, sizeof(*blob));
        if (err == ESP_OK) {
            err = nvs_commit(handle);
        }
        nvs_close(handle);
    }
    free(blob);
    return err;
}

esp_err_t pw_cache_load(pw_weather_snapshot_t *out)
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
    pw_cache_blob_t *blob = calloc(1, sizeof(*blob));
    if (blob == NULL) {
        nvs_close(handle);
        return ESP_ERR_NO_MEM;
    }
    size_t length = sizeof(*blob);
    err = nvs_get_blob(handle, PW_CACHE_KEY, blob, &length);
    nvs_close(handle);
    if (err == ESP_OK) {
        /* A corrupt or foreign-sized entry is treated as absent: the cache
         * must never hand the UI a malformed snapshot. */
        if (length != sizeof(*blob) || blob->magic != PW_CACHE_MAGIC ||
            blob->struct_size != (uint32_t)sizeof(pw_weather_snapshot_t)) {
            err = ESP_ERR_NOT_FOUND;
        }
    }
    if (err == ESP_OK) {
        *out = blob->snapshot;
    } else if (err == ESP_ERR_NVS_INVALID_LENGTH || err == ESP_ERR_NVS_NOT_FOUND) {
        /* A stored blob larger than the current struct (the firmware-
         * downgrade case the struct_size guard exists for) reads as absent,
         * matching pw_geo_cached_location_get and app_weather.h's
         * "corrupt entry is treated as absent" contract. */
        err = ESP_ERR_NOT_FOUND;
    }
    free(blob);
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return err;
}