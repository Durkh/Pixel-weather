// SPDX-License-Identifier: Apache-2.0
#include "app_settings.h"

#include <string.h>

#include "mbedtls/platform_util.h"
#include "mosaico_shared.h"
#include "nvs.h"
#include "nvs_flash.h"

/* Vibe Mode storage conventions (docs/vibe-settings.md). The sysmeta partition
 * name mirrors MOSAICO_SYSMETA_PARTITION of the recovery contract; that header
 * is private to esp_mosaico_app_recovery, so pin the literal here. Vibe keys
 * are strictly read-only: `shared` goes through the public mosaico_shared_get()
 * API and `vibe_prefs` is opened read-only directly. App-private state lives in
 * PW_APP_NAMESPACE inside the default nvs partition. This module never writes,
 * migrates or erases Vibe keys and never logs credentials. */
#define PW_SYSMETA_PARTITION "sysmeta"
#define PW_VIBE_NAMESPACE "vibe_prefs"
#define PW_VIBE_KEY_BRIGHTNESS "brightness"
#define PW_SHARED_KEY_CITY_CODE "city_code"
#define PW_SHARED_KEY_WIFI_SSID "wifi_ssid"
#define PW_SHARED_KEY_WIFI_PASSWORD "wifi_password"

#define PW_KEY_CITY_CODE "city_code"
#define PW_KEY_WIFI_SSID "wifi_ssid"
#define PW_KEY_WIFI_PASSWORD "wifi_password"
#define PW_KEY_AUTODIM "autodim"

#define PW_SSID_MAX 32
#define PW_PASSWORD_MAX 64
#define PW_CITY_CODE_MAX 255

static bool length_ok(const char *text, size_t min_len, size_t max_len)
{
    if (text == NULL) {
        return false;
    }
    const size_t length = strlen(text);
    return length >= min_len && length <= max_len;
}

/* Vibe shared password rules mirror app_config: empty (open network),
 * 8..63 printable ASCII bytes, or 64 hexadecimal digits. */
static bool vibe_password_valid(const char *password)
{
    if (password == NULL) {
        return false;
    }
    const size_t length = strlen(password);
    if (length == 0) {
        return true; /* A saved empty password represents an open network. */
    }
    if (length < 8 || length > PW_PASSWORD_MAX) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        const unsigned char c = (unsigned char)password[i];
        if (length == 64) {
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
                return false;
            }
        } else if (c < 0x20 || c > 0x7e) {
            return false;
        }
    }
    return true;
}

static bool vibe_pair_valid(const char *ssid, const char *password)
{
    return length_ok(ssid, 1, PW_SSID_MAX) && vibe_password_valid(password);
}

/* Entered credentials: SSID 1..32 bytes; password up to 64 printable ASCII
 * bytes, where empty means an open network. */
static bool entered_pair_valid(const char *ssid, const char *password)
{
    if (!length_ok(ssid, 1, PW_SSID_MAX) || password == NULL) {
        return false;
    }
    if (strlen(password) > PW_PASSWORD_MAX) {
        return false;
    }
    for (size_t i = 0; password[i] != '\0'; ++i) {
        const unsigned char c = (unsigned char)password[i];
        if (c < 0x20 || c > 0x7e) {
            return false;
        }
    }
    return true;
}

esp_err_t pw_settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err != ESP_OK) {
        return err;
    }
    return nvs_flash_init_partition(PW_SYSMETA_PARTITION);
}

esp_err_t pw_city_code_get(char *out, size_t cap)
{
    if (out == NULL || cap == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    out[0] = '\0';
    /* Primary source: the Vibe shared custom entry, read-only via the public
     * API. An empty stored value counts as unconfigured. */
    esp_err_t err = mosaico_shared_get(PW_SHARED_KEY_CITY_CODE, out, cap);
    if (err == ESP_OK) {
        if (out[0] != '\0') {
            return ESP_OK;
        }
        err = ESP_ERR_NOT_FOUND;
    }
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        return err; /* Propagate capacity/storage errors, e.g. INVALID_LENGTH. */
    }
    /* Fallback: the app-private mirror written by pw_city_code_set(). */
    nvs_handle_t handle;
    err = nvs_open(PW_APP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_ERR_NOT_FOUND; /* Namespace not created yet. */
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t length = cap;
    err = nvs_get_str(handle, PW_KEY_CITY_CODE, out, &length);
    nvs_close(handle);
    if (err == ESP_OK && out[0] == '\0') {
        err = ESP_ERR_NOT_FOUND;
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_ERR_NOT_FOUND;
    }
    return err;
}

esp_err_t pw_city_code_set(const char *code)
{
    if (code == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t length = strlen(code);
    if (length == 0 || length > PW_CITY_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(handle, PW_KEY_CITY_CODE, code);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t pw_wifi_prefs_get(pw_wifi_prefs_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    mbedtls_platform_zeroize(out, sizeof(*out));
    /* Primary source: the Vibe shared pair, read-only via the public API. */
    esp_err_t err = mosaico_shared_get(PW_SHARED_KEY_WIFI_SSID, out->ssid, sizeof(out->ssid));
    if (err == ESP_OK) {
        err = mosaico_shared_get(PW_SHARED_KEY_WIFI_PASSWORD, out->password, sizeof(out->password));
    }
    if (err == ESP_OK && vibe_pair_valid(out->ssid, out->password)) {
        return ESP_OK;
    }
    /* A missing or invalid Vibe pair — including an oversized password, which
     * is never an open network — falls back to the app-private entered pair. */
    mbedtls_platform_zeroize(out, sizeof(*out));
    nvs_handle_t handle;
    err = nvs_open(PW_APP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t ssid_cap = sizeof(out->ssid);
    size_t password_cap = sizeof(out->password);
    err = nvs_get_str(handle, PW_KEY_WIFI_SSID, out->ssid, &ssid_cap);
    if (err == ESP_OK) {
        err = nvs_get_str(handle, PW_KEY_WIFI_PASSWORD, out->password, &password_cap);
    }
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        mbedtls_platform_zeroize(out, sizeof(*out));
        return ESP_ERR_NOT_FOUND; /* Incomplete entered pair. */
    }
    if (err != ESP_OK) {
        mbedtls_platform_zeroize(out, sizeof(*out));
        return err;
    }
    if (!entered_pair_valid(out->ssid, out->password)) {
        /* Corrupt app-private data, distinct from unconfigured. */
        mbedtls_platform_zeroize(out, sizeof(*out));
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

esp_err_t pw_wifi_prefs_set(const char *ssid, const char *password)
{
    if (!entered_pair_valid(ssid, password)) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(handle, PW_KEY_WIFI_SSID, ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(handle, PW_KEY_WIFI_PASSWORD, password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t pw_brightness_get(uint32_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* The documented fallback applies to a missing key, a wrong type and any
     * storage error: brightness is a hint, never a reason to fail the UI. */
    *out = PW_BRIGHTNESS_FALLBACK;
    nvs_handle_t handle;
    esp_err_t err = nvs_flash_init_partition(PW_SYSMETA_PARTITION);
    if (err == ESP_OK) {
        err = nvs_open_from_partition(PW_SYSMETA_PARTITION, PW_VIBE_NAMESPACE, NVS_READONLY,
                                      &handle);
    }
    if (err == ESP_OK) {
        uint32_t value = 0;
        err = nvs_get_u32(handle, PW_VIBE_KEY_BRIGHTNESS, &value);
        nvs_close(handle);
        if (err == ESP_OK) {
            if (value < PW_BRIGHTNESS_MIN) {
                value = PW_BRIGHTNESS_MIN;
            } else if (value > PW_BRIGHTNESS_MAX) {
                value = PW_BRIGHTNESS_MAX;
            }
            *out = value;
        }
    }
    return ESP_OK;
}

esp_err_t pw_autodim_get(uint8_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* A missing key or any storage error reads as off: the toggle is a
     * convenience, never a reason to fail the UI (same policy as brightness). */
    *out = 0;
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        uint8_t value = 0;
        err = nvs_get_u8(handle, PW_KEY_AUTODIM, &value);
        nvs_close(handle);
        if (err == ESP_OK && value <= 1) {
            *out = value;
        }
    }
    return ESP_OK;
}

esp_err_t pw_autodim_set(uint8_t value)
{
    if (value > 1) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t handle;
    esp_err_t err = nvs_open(PW_APP_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(handle, PW_KEY_AUTODIM, value);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}
