// SPDX-License-Identifier: Apache-2.0
/* Stub ESP-IDF SDK for host-side unit tests of components/app_settings.
 *
 * Follows the workspace host-test pattern (mosaico-tools/tests/host_boot):
 * tests/test_app_settings.py compiles the real component source together with
 * app_settings_host_test.c against these stubs. Error values match the pinned
 * ESP-IDF (7b9cc1ac) esp_err.h / nvs.h so tests can distinguish
 * ESP_ERR_NOT_FOUND from NVS-specific codes.
 *
 * The fake NVS store is namespace-aware and mode-enforcing: the Vibe
 * namespaces ("shared", "vibe_prefs") can only be opened read-only, and
 * nvs_open() (default partition) only accepts the app-private namespace.
 * Any other access pattern trips an assert and fails the test.
 */
#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Error codes: exact values from the pinned ESP-IDF esp_err.h and nvs.h. */
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_NOT_SUPPORTED 0x106
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_INVALID_RESPONSE 0x108

#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NOT_INITIALIZED (ESP_ERR_NVS_BASE + 0x01)
#define ESP_ERR_NVS_NOT_FOUND (ESP_ERR_NVS_BASE + 0x02)
#define ESP_ERR_NVS_TYPE_MISMATCH (ESP_ERR_NVS_BASE + 0x03)
#define ESP_ERR_NVS_READ_ONLY (ESP_ERR_NVS_BASE + 0x04)
#define ESP_ERR_NVS_NOT_ENOUGH_SPACE (ESP_ERR_NVS_BASE + 0x05)
#define ESP_ERR_NVS_INVALID_NAME (ESP_ERR_NVS_BASE + 0x06)
#define ESP_ERR_NVS_INVALID_HANDLE (ESP_ERR_NVS_BASE + 0x07)
#define ESP_ERR_NVS_INVALID_LENGTH (ESP_ERR_NVS_BASE + 0x0c)
#define ESP_ERR_NVS_VALUE_TOO_LONG (ESP_ERR_NVS_BASE + 0x0e)

typedef uint32_t nvs_handle_t;
typedef enum {
    NVS_READONLY = 0,
    NVS_READWRITE = 1,
    NVS_READWRITE_PURGE = 2
} nvs_open_mode_t;

/* ---- Fake NVS store ------------------------------------------------------ */

#define FAKE_MAX_ENTRIES 64
#define FAKE_MAX_HANDLES 8
/* Vibe shared values are at most 256 bytes + NUL; slack for app keys. */
#define FAKE_STR_MAX 288

/* Largest blob the fake store accepts; the app_weather snapshot cache blob
 * is ~0.5 KiB (pw_cache_blob_t). */
#define FAKE_BLOB_MAX 640

typedef enum { FAKE_TYPE_STR, FAKE_TYPE_U32, FAKE_TYPE_U8, FAKE_TYPE_BLOB } fake_type_t;

typedef struct {
    char ns[16];
    char key[16];
    fake_type_t type;
    char str[FAKE_STR_MAX];
    uint32_t u32;
    uint8_t blob[FAKE_BLOB_MAX];
    size_t blob_len;
} fake_entry_t;

typedef struct {
    char ns[16];
    nvs_open_mode_t mode;
    bool live;
} fake_handle_t;

extern fake_entry_t g_entries[FAKE_MAX_ENTRIES];
extern size_t g_entry_count;
extern fake_handle_t g_handles[FAKE_MAX_HANDLES];
extern unsigned g_open_count, g_close_count, g_commit_count;
extern unsigned g_nvs_init_count, g_sysmeta_init_count;
extern esp_err_t g_open_error, g_commit_error;

/* Test helpers implemented by app_settings_host_test.c. */
void fake_reset(void);
void fake_seed_str(const char *ns, const char *key, const char *value);
void fake_seed_u32(const char *ns, const char *key, uint32_t value);
void fake_seed_u8(const char *ns, const char *key, uint8_t value);
void fake_seed_raw(const char *ns, const char *key, fake_type_t type, const char *str,
                   uint32_t u32);
bool fake_find_str(const char *ns, const char *key, char *out, size_t cap);
bool fake_find_u8(const char *ns, const char *key, uint8_t *out);
unsigned fake_live_handles(void);

/* NVS API surface used by the module (implemented by the fixture). */
esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_init_partition(const char *partition);
esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out);
esp_err_t nvs_open_from_partition(const char *partition, const char *ns, nvs_open_mode_t mode,
                                  nvs_handle_t *out);
esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *length);
esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value);
esp_err_t nvs_set_blob(nvs_handle_t handle, const char *key, const void *data, size_t length);
esp_err_t nvs_get_blob(nvs_handle_t handle, const char *key, void *out, size_t *length);
esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out);
esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value);
esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out);
esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value);
esp_err_t nvs_commit(nvs_handle_t handle);
void nvs_close(nvs_handle_t handle);

/* Public Vibe API stub (semantics mirror the pinned
 * esp_mosaico_app_recovery/mosaico_shared.c implementation). */
esp_err_t mosaico_shared_get(const char *key, char *value, size_t capacity);

/* Mbed TLS zeroization stub (implemented by the fixture). */
void mbedtls_platform_zeroize(void *buf, size_t len);
