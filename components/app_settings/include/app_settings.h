// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Panel brightness is a percentage (not software RGB gain); see
 * docs/vibe-settings.md. Values outside the range are clamped. */
#define PW_BRIGHTNESS_MIN 20U
#define PW_BRIGHTNESS_MAX 100U
#define PW_BRIGHTNESS_FALLBACK 80U

/* App-private NVS namespace holding the city-code mirror and entered Wi-Fi
 * credentials. Vibe shared keys are never written by this module. */
#define PW_APP_NAMESPACE "pixel_weather"

typedef struct {
    char ssid[33];     /* 1..32 bytes plus NUL. */
    char password[65]; /* Empty (open network), up to 64 printable ASCII bytes,
                        * or a 64-digit hexadecimal PSK, plus NUL. */
} pw_wifi_prefs_t;

/* Prepare storage access: initialize the default nvs partition (app-private,
 * read-write use) and the Vibe sysmeta partition (read-only use). Both are
 * idempotent; call once from task context before the getters/setters. The
 * module never writes sysmeta and never erases or formats any partition. */
esp_err_t pw_settings_init(void);

/* Resolve the configured city code. Primary source: the Vibe shared custom
 * entry `shared/city_code` (read-only, via the public mosaico_shared_get()
 * API); fallback: the app-private mirror key written by pw_city_code_set().
 * Contents are returned as-is; validation belongs to the weather client.
 * Returns ESP_OK and NUL-terminates `out`; ESP_ERR_NOT_FOUND when neither
 * source holds a non-empty value; ESP_ERR_NVS_INVALID_LENGTH when the stored
 * value does not fit `cap`; other storage errors propagate. `out` is cleared
 * on failure. Call from task context. */
esp_err_t pw_city_code_get(char *out, size_t cap);

/* Store the city code in the app-private mirror key only (never `shared`).
 * Rejects NULL, empty and values longer than 255 bytes with
 * ESP_ERR_INVALID_ARG; otherwise writes and commits. The module never
 * writes or migrates Vibe keys. */
esp_err_t pw_city_code_set(const char *code);

/* Resolve usable Wi-Fi credentials. Primary source: the Vibe shared pair
 * `shared/wifi_ssid` + `shared/wifi_password`, read-only through the public
 * API; a missing, incomplete or invalid Vibe pair (including an oversized
 * password — never treated as an open network) falls back to the
 * app-private entered pair. Returns ESP_OK with a complete pair;
 * ESP_ERR_NOT_FOUND when no usable pair exists from either source;
 * ESP_ERR_INVALID_ARG for a NULL `out` or a corrupt app-private pair.
 * `out` is zeroized on any failure and by the module before use; the caller
 * owns the snapshot and should clear it after use (mbedtls_platform_zeroize).
 * The module never logs credentials. */
esp_err_t pw_wifi_prefs_get(pw_wifi_prefs_t *out);

/* Store entered Wi-Fi credentials in app-private NVS only (empty password =
 * open network). Validates the pair (SSID 1..32 bytes; password up to 64
 * printable ASCII bytes) and rejects violations with ESP_ERR_INVALID_ARG
 * before touching storage. */
esp_err_t pw_wifi_prefs_set(const char *ssid, const char *password);

/* Read the Vibe panel brightness preference `vibe_prefs/brightness` (u32),
 * read-only from sysmeta. Values below PW_BRIGHTNESS_MIN clamp to it, above
 * PW_BRIGHTNESS_MAX clamp to it. A missing key, wrong type or any read error
 * yields the documented fallback PW_BRIGHTNESS_FALLBACK with ESP_OK. Only a
 * NULL `out` is rejected (ESP_ERR_INVALID_ARG). */
esp_err_t pw_brightness_get(uint32_t *out);

/* Auto Dim at Night toggle (System page), app-private NVS key `autodim`
 * (u8: 0 = off, 1 = on). Read: a missing key or any read error yields 0
 * (off) with ESP_OK; only a NULL `out` is rejected. Write: validates the
 * value (0/1) before touching storage. The toggle persists; the dimming it
 * causes (23:00-07:00 local) is session-only and never written back. */
esp_err_t pw_autodim_get(uint8_t *out);
esp_err_t pw_autodim_set(uint8_t value);

#ifdef __cplusplus
}
#endif
