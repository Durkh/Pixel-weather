// SPDX-License-Identifier: Apache-2.0
/* Host-side unit tests for components/app_settings (fake SDK + test cases).
 *
 * Compiled and run by tests/test_app_settings.py following the workspace
 * host-test pattern (mosaico-tools/tests/host_boot). The five brief-mandated
 * cases are: missing city_code -> ESP_ERR_NOT_FOUND; garbage city code
 * returned as-is; oversized Vibe password -> ESP_ERR_NOT_FOUND (never an
 * "open network"); brightness 5 -> clamped to 20; brightness absent -> 80.
 *
 * The fake NVS layer enforces the module's storage contract at runtime:
 * Vibe namespaces open read-only only, the app-private namespace is the only
 * writable one, and every opened handle must be closed before the test ends.
 */
#include <stdio.h>

#include "sdk.h"
#include "app_settings.h"

/* ---- Fake SDK state ------------------------------------------------------ */

fake_entry_t g_entries[FAKE_MAX_ENTRIES];
size_t g_entry_count;
fake_handle_t g_handles[FAKE_MAX_HANDLES];
unsigned g_open_count, g_close_count, g_commit_count;
unsigned g_nvs_init_count, g_sysmeta_init_count;
esp_err_t g_open_error, g_commit_error;

static fake_entry_t *find_entry(const char *ns, const char *key);

void fake_reset(void)
{
    memset(g_entries, 0, sizeof(g_entries));
    memset(g_handles, 0, sizeof(g_handles));
    g_entry_count = 0;
    g_open_count = g_close_count = g_commit_count = 0;
    g_nvs_init_count = g_sysmeta_init_count = 0;
    g_open_error = g_commit_error = ESP_OK;
}

void fake_seed_str(const char *ns, const char *key, const char *value)
{
    fake_seed_raw(ns, key, FAKE_TYPE_STR, value, 0);
}

void fake_seed_u32(const char *ns, const char *key, uint32_t value)
{
    fake_seed_raw(ns, key, FAKE_TYPE_U32, NULL, value);
}

void fake_seed_u8(const char *ns, const char *key, uint8_t value)
{
    fake_seed_raw(ns, key, FAKE_TYPE_U8, NULL, value);
}

void fake_seed_raw(const char *ns, const char *key, fake_type_t type, const char *str,
                   uint32_t u32)
{
    assert(strlen(ns) < sizeof(g_entries[0].ns) && strlen(key) < sizeof(g_entries[0].key));
    /* Seeding overwrites an existing (ns, key) entry, like NVS set semantics. */
    fake_entry_t *entry = find_entry(ns, key);
    if (!entry) {
        assert(g_entry_count < FAKE_MAX_ENTRIES);
        entry = &g_entries[g_entry_count++];
        strcpy(entry->ns, ns);
        strcpy(entry->key, key);
    }
    entry->type = type;
    if (str) {
        assert(strlen(str) < FAKE_STR_MAX);
        strcpy(entry->str, str);
    }
    entry->u32 = u32;
}

bool fake_find_str(const char *ns, const char *key, char *out, size_t cap)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (strcmp(g_entries[i].ns, ns) == 0 && strcmp(g_entries[i].key, key) == 0) {
            if (g_entries[i].type != FAKE_TYPE_STR || strlen(g_entries[i].str) + 1 > cap) {
                return false;
            }
            strcpy(out, g_entries[i].str);
            return true;
        }
    }
    return false;
}

bool fake_find_u8(const char *ns, const char *key, uint8_t *out)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (strcmp(g_entries[i].ns, ns) == 0 && strcmp(g_entries[i].key, key) == 0) {
            if (g_entries[i].type != FAKE_TYPE_U8) {
                return false;
            }
            *out = (uint8_t)g_entries[i].u32;
            return true;
        }
    }
    return false;
}

unsigned fake_live_handles(void)
{
    unsigned live = 0;
    for (size_t i = 0; i < FAKE_MAX_HANDLES; ++i) {
        live += g_handles[i].live;
    }
    return live;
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

/* ---- Fake NVS / flash API ------------------------------------------------ */

esp_err_t nvs_flash_init(void)
{
    ++g_nvs_init_count;
    return ESP_OK;
}

esp_err_t nvs_flash_init_partition(const char *partition)
{
    /* The module may only touch the Vibe sysmeta partition beyond the default. */
    assert(strcmp(partition, "sysmeta") == 0);
    ++g_sysmeta_init_count;
    return ESP_OK;
}

static esp_err_t fake_open(const char *ns, bool from_sysmeta, nvs_open_mode_t mode,
                           nvs_handle_t *out)
{
    assert(ns && *ns);
    if (strcmp(ns, "shared") == 0 || strcmp(ns, "vibe_prefs") == 0) {
        /* Vibe namespaces: sysmeta partition, read-only, never writable. */
        assert(from_sysmeta);
        assert(mode == NVS_READONLY);
    } else {
        /* Only the app-private namespace is writable, in the default partition. */
        assert(!from_sysmeta);
        assert(strcmp(ns, "pixel_weather") == 0);
    }
    if (g_open_error) {
        return g_open_error;
    }
    if (mode == NVS_READONLY) {
        /* Real NVS: a missing namespace in read-only mode is NOT_FOUND. */
        bool ns_exists = false;
        for (size_t i = 0; i < g_entry_count; ++i) {
            if (strcmp(g_entries[i].ns, ns) == 0) {
                ns_exists = true;
                break;
            }
        }
        if (!ns_exists) {
            return ESP_ERR_NVS_NOT_FOUND;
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

esp_err_t nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    return fake_open(ns, false, mode, out);
}

esp_err_t nvs_open_from_partition(const char *partition, const char *ns, nvs_open_mode_t mode,
                                  nvs_handle_t *out)
{
    assert(strcmp(partition, "sysmeta") == 0);
    return fake_open(ns, true, mode, out);
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out, size_t *length)
{
    const fake_entry_t *entry = find_entry(handle_of(handle)->ns, key);
    if (!entry) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (entry->type != FAKE_TYPE_STR) {
        return ESP_ERR_NVS_TYPE_MISMATCH;
    }
    const size_t needed = strlen(entry->str) + 1;
    if (*length < needed) {
        return ESP_ERR_NVS_INVALID_LENGTH; /* Never truncates, like the real API. */
    }
    memcpy(out, entry->str, needed);
    *length = needed;
    return ESP_OK;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value)
{
    fake_handle_t *h = handle_of(handle);
    assert(h->mode != NVS_READONLY);
    assert(strlen(value) + 1 < FAKE_STR_MAX);
    fake_entry_t *entry = find_entry(h->ns, key);
    if (!entry) {
        assert(g_entry_count < FAKE_MAX_ENTRIES);
        entry = &g_entries[g_entry_count++];
        strcpy(entry->ns, h->ns);
        strcpy(entry->key, key);
    }
    entry->type = FAKE_TYPE_STR;
    strcpy(entry->str, value);
    return ESP_OK;
}

esp_err_t nvs_get_u32(nvs_handle_t handle, const char *key, uint32_t *out)
{
    const fake_entry_t *entry = find_entry(handle_of(handle)->ns, key);
    if (!entry) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (entry->type != FAKE_TYPE_U32) {
        return ESP_ERR_NVS_TYPE_MISMATCH;
    }
    *out = entry->u32;
    return ESP_OK;
}

esp_err_t nvs_set_u32(nvs_handle_t handle, const char *key, uint32_t value)
{
    fake_handle_t *h = handle_of(handle);
    assert(h->mode != NVS_READONLY);
    fake_entry_t *entry = find_entry(h->ns, key);
    if (!entry) {
        assert(g_entry_count < FAKE_MAX_ENTRIES);
        entry = &g_entries[g_entry_count++];
        strcpy(entry->ns, h->ns);
        strcpy(entry->key, key);
    }
    entry->type = FAKE_TYPE_U32;
    entry->u32 = value;
    return ESP_OK;
}

esp_err_t nvs_get_u8(nvs_handle_t handle, const char *key, uint8_t *out)
{
    const fake_entry_t *entry = find_entry(handle_of(handle)->ns, key);
    if (!entry) {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    if (entry->type != FAKE_TYPE_U8) {
        return ESP_ERR_NVS_TYPE_MISMATCH;
    }
    *out = (uint8_t)entry->u32;
    return ESP_OK;
}

esp_err_t nvs_set_u8(nvs_handle_t handle, const char *key, uint8_t value)
{
    fake_handle_t *h = handle_of(handle);
    assert(h->mode != NVS_READONLY);
    fake_entry_t *entry = find_entry(h->ns, key);
    if (!entry) {
        assert(g_entry_count < FAKE_MAX_ENTRIES);
        entry = &g_entries[g_entry_count++];
        strcpy(entry->ns, h->ns);
        strcpy(entry->key, key);
    }
    entry->type = FAKE_TYPE_U8;
    entry->u32 = value;
    return ESP_OK;
}

esp_err_t nvs_commit(nvs_handle_t handle)
{
    (void)handle_of(handle);
    if (g_commit_error) {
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

/* ---- Fake Mbed TLS / Vibe shared API ------------------------------------- */

void mbedtls_platform_zeroize(void *buf, size_t len)
{
    volatile uint8_t *p = (volatile uint8_t *)buf;
    while (len--) {
        *p++ = 0;
    }
}

/* Mirrors the pinned esp_mosaico_app_recovery/mosaico_shared.c semantics. */
esp_err_t mosaico_shared_get(const char *key, char *value, size_t capacity)
{
    if (!key || !*key || strlen(key) > 15 ||
        strspn(key, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(key) ||
        !value || !capacity) {
        return ESP_ERR_INVALID_ARG;
    }
    value[0] = 0;
    esp_err_t err = nvs_flash_init_partition("sysmeta");
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t handle;
    err = nvs_open_from_partition("sysmeta", "shared", NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_get_str(handle, key, value, &capacity);
    nvs_close(handle);
    return err;
}

/* ---- Test cases ----------------------------------------------------------- */

static void test_settings_init(void)
{
    assert(pw_settings_init() == ESP_OK);
    assert(g_nvs_init_count == 1);
    assert(g_sysmeta_init_count == 1);
}

/* Brief case 1: missing city_code -> ESP_ERR_NOT_FOUND. */
static void test_city_code_missing_is_not_found(void)
{
    char out[64] = "stale";
    assert(pw_city_code_get(out, sizeof(out)) == ESP_ERR_NOT_FOUND);
    assert(out[0] == '\0'); /* Failure clears the output. */
}

/* Brief case 2: garbage code stored -> returned as-is (validation is Task 5). */
static void test_city_code_garbage_returned_as_is(void)
{
    fake_seed_str("shared", "city_code", "!!! not a city !!!");
    char out[64];
    assert(pw_city_code_get(out, sizeof(out)) == ESP_OK);
    assert(strcmp(out, "!!! not a city !!!") == 0);
}

static void test_city_code_shared_preferred_over_mirror(void)
{
    fake_seed_str("shared", "city_code", "shared_value");
    fake_seed_str("pixel_weather", "city_code", "mirror_value");
    char out[64];
    assert(pw_city_code_get(out, sizeof(out)) == ESP_OK);
    assert(strcmp(out, "shared_value") == 0);
}

static void test_city_code_mirror_fallback(void)
{
    fake_seed_str("pixel_weather", "city_code", "-23.55,-46.63");
    char out[64];
    assert(pw_city_code_get(out, sizeof(out)) == ESP_OK);
    assert(strcmp(out, "-23.55,-46.63") == 0);
}

static void test_city_code_empty_shared_value_is_not_found(void)
{
    fake_seed_str("shared", "city_code", "");
    char out[64] = "stale";
    assert(pw_city_code_get(out, sizeof(out)) == ESP_ERR_NOT_FOUND);
    assert(out[0] == '\0');
}

static void test_city_code_set_writes_mirror_only(void)
{
    assert(pw_city_code_set("sao_paulo") == ESP_OK);
    char stored[64];
    assert(fake_find_str("pixel_weather", "city_code", stored, sizeof(stored)));
    assert(strcmp(stored, "sao_paulo") == 0);
    /* Never touches the Vibe shared namespace. */
    assert(!fake_find_str("shared", "city_code", stored, sizeof(stored)));
    assert(g_commit_count == 1);
    /* After set, the mirror is readable when shared is absent. */
    char out[64];
    assert(pw_city_code_get(out, sizeof(out)) == ESP_OK);
    assert(strcmp(out, "sao_paulo") == 0);
}

static void test_city_code_set_validates_arguments(void)
{
    assert(pw_city_code_set(NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_city_code_set("") == ESP_ERR_INVALID_ARG);
    char too_long[257];
    memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[256] = '\0';
    assert(pw_city_code_set(too_long) == ESP_ERR_INVALID_ARG); /* 256 > 255 limit */
    char max_len[256];
    memset(max_len, 'x', 255);
    max_len[255] = '\0';
    assert(pw_city_code_set(max_len) == ESP_OK); /* 255 is the limit */
}

static void test_city_code_oversized_propagates_invalid_length(void)
{
    fake_seed_str("shared", "city_code", "0123456789abcdef");
    char small[4];
    assert(pw_city_code_get(small, sizeof(small)) == ESP_ERR_NVS_INVALID_LENGTH);
}

/* Brief case 3: oversized Vibe password -> ESP_ERR_NOT_FOUND, never an
 * "open network" (empty password) result. */
static void test_wifi_vibe_oversized_password_is_not_found(void)
{
    char huge[71];
    memset(huge, 'p', 70);
    huge[70] = '\0'; /* 70 bytes exceeds the 64-byte password buffer. */
    fake_seed_str("shared", "wifi_ssid", "CafeDoZe");
    fake_seed_str("shared", "wifi_password", huge);
    pw_wifi_prefs_t prefs;
    memset(&prefs, 0xCD, sizeof(prefs));
    assert(pw_wifi_prefs_get(&prefs) == ESP_ERR_NOT_FOUND);
    assert(prefs.ssid[0] == '\0' && prefs.password[0] == '\0'); /* Cleared in full. */
}

static void test_wifi_vibe_valid_pair(void)
{
    fake_seed_str("shared", "wifi_ssid", "CafeDoZe");
    fake_seed_str("shared", "wifi_password", "secret123");
    fake_seed_str("pixel_weather", "wifi_ssid", "ignored_ssid");
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_OK);
    assert(strcmp(prefs.ssid, "CafeDoZe") == 0);
    assert(strcmp(prefs.password, "secret123") == 0);
}

static void test_wifi_vibe_empty_password_is_open_network(void)
{
    fake_seed_str("shared", "wifi_ssid", "OpenNet");
    fake_seed_str("shared", "wifi_password", "");
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_OK);
    assert(strcmp(prefs.ssid, "OpenNet") == 0);
    assert(prefs.password[0] == '\0');
}

static void test_wifi_vibe_missing_password_is_not_open_network(void)
{
    /* A missing password key is incomplete config, not an open network. */
    fake_seed_str("shared", "wifi_ssid", "CafeDoZe");
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_ERR_NOT_FOUND);
    assert(prefs.ssid[0] == '\0' && prefs.password[0] == '\0');
}

static void test_wifi_app_private_fallback_and_roundtrip(void)
{
    assert(pw_wifi_prefs_set("HomeNet", "hunter2hunter2") == ESP_OK);
    assert(g_commit_count == 1);
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_OK);
    assert(strcmp(prefs.ssid, "HomeNet") == 0);
    assert(strcmp(prefs.password, "hunter2hunter2") == 0);
    /* Entered credentials live in app-private NVS only. */
    char stored[64];
    assert(fake_find_str("pixel_weather", "wifi_ssid", stored, sizeof(stored)));
    assert(!fake_find_str("shared", "wifi_ssid", stored, sizeof(stored)));
}

static void test_wifi_app_private_open_network(void)
{
    assert(pw_wifi_prefs_set("OpenAir", "") == ESP_OK);
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_OK);
    assert(strcmp(prefs.ssid, "OpenAir") == 0);
    assert(prefs.password[0] == '\0');
}

static void test_wifi_set_validates_arguments(void)
{
    assert(pw_wifi_prefs_set(NULL, "whatever") == ESP_ERR_INVALID_ARG);
    assert(pw_wifi_prefs_set("HomeNet", NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_wifi_prefs_set("", "whatever") == ESP_ERR_INVALID_ARG);
    char long_ssid[34];
    memset(long_ssid, 's', 33);
    long_ssid[33] = '\0';
    assert(pw_wifi_prefs_set(long_ssid, "whatever") == ESP_ERR_INVALID_ARG);
    char long_password[66];
    memset(long_password, 'p', 65);
    long_password[65] = '\0';
    assert(pw_wifi_prefs_set("HomeNet", long_password) == ESP_ERR_INVALID_ARG);
    char control[3];
    control[0] = 'a';
    control[1] = '\n';
    control[2] = '\0';
    assert(pw_wifi_prefs_set("HomeNet", control) == ESP_ERR_INVALID_ARG);
    assert(g_entry_count == 0); /* No rejected write reached the store. */
}

static void test_wifi_invalid_stored_pair_is_invalid_arg(void)
{
    /* Externally corrupted app-private data: ssid present, password empty
     * but ssid invalid (empty) -> INVALID_ARG, output cleared. */
    fake_seed_str("pixel_weather", "wifi_ssid", "");
    fake_seed_str("pixel_weather", "wifi_password", "whatever");
    pw_wifi_prefs_t prefs;
    memset(&prefs, 0xCD, sizeof(prefs));
    assert(pw_wifi_prefs_get(&prefs) == ESP_ERR_INVALID_ARG);
    assert(prefs.ssid[0] == '\0' && prefs.password[0] == '\0');
}

static void test_wifi_missing_password_key_is_not_found(void)
{
    fake_seed_str("pixel_weather", "wifi_ssid", "HomeNet");
    pw_wifi_prefs_t prefs;
    assert(pw_wifi_prefs_get(&prefs) == ESP_ERR_NOT_FOUND);
    assert(prefs.ssid[0] == '\0' && prefs.password[0] == '\0');
}

/* Brief case 4: brightness 5 -> clamped to 20. */
static void test_brightness_low_clamps_to_min(void)
{
    fake_seed_u32("vibe_prefs", "brightness", 5);
    uint32_t value = 999;
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 20);
}

/* Brief case 5: brightness absent -> fallback 80. */
static void test_brightness_absent_falls_back_to_80(void)
{
    uint32_t value = 0;
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 80);
}

static void test_brightness_bounds_and_passthrough(void)
{
    fake_seed_u32("vibe_prefs", "brightness", 150);
    uint32_t value = 0;
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 100);
    fake_seed_u32("vibe_prefs", "brightness", 55);
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 55);
    fake_seed_u32("vibe_prefs", "brightness", 20);
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 20);
    fake_seed_u32("vibe_prefs", "brightness", 100);
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 100);
}

static void test_brightness_type_mismatch_falls_back(void)
{
    fake_seed_str("vibe_prefs", "brightness", "bright");
    uint32_t value = 999;
    assert(pw_brightness_get(&value) == ESP_OK);
    assert(value == 80);
}

/* Auto Dim: a missing key reads as off; the toggle is a convenience and
 * never a reason to fail the UI (same policy as brightness). */
static void test_autodim_absent_reads_off(void)
{
    uint8_t value = 9;
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 0);
}

static void test_autodim_roundtrip_writes_app_namespace(void)
{
    assert(pw_autodim_set(1) == ESP_OK);
    uint8_t stored = 9;
    assert(fake_find_u8("pixel_weather", "autodim", &stored));
    assert(stored == 1);
    uint8_t value = 0;
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 1);
    assert(pw_autodim_set(0) == ESP_OK);
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 0);
    /* The toggle is app-private: Vibe namespaces never receive it. */
    assert(!fake_find_u8("shared", "autodim", &stored));
    assert(!fake_find_u8("vibe_prefs", "autodim", &stored));
}

static void test_autodim_set_validates_values(void)
{
    assert(pw_autodim_set(2) == ESP_ERR_INVALID_ARG);
    uint8_t stored = 9;
    assert(!fake_find_u8("pixel_weather", "autodim", &stored));
    uint8_t value = 9;
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 0);
}

static void test_autodim_corrupt_or_mismatched_reads_off(void)
{
    fake_seed_u8("pixel_weather", "autodim", 7);
    uint8_t value = 9;
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 0);
    fake_seed_str("pixel_weather", "autodim", "on");
    assert(pw_autodim_get(&value) == ESP_OK);
    assert(value == 0);
}

static void test_null_arguments_rejected(void)
{
    char buffer[16];
    assert(pw_city_code_get(NULL, sizeof(buffer)) == ESP_ERR_INVALID_ARG);
    assert(pw_city_code_get(buffer, 0) == ESP_ERR_INVALID_ARG);
    assert(pw_wifi_prefs_get(NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_brightness_get(NULL) == ESP_ERR_INVALID_ARG);
    assert(pw_autodim_get(NULL) == ESP_ERR_INVALID_ARG);
}

static void test_repeated_reads_close_every_handle(void)
{
    fake_seed_str("shared", "city_code", "rio");
    fake_seed_str("shared", "wifi_ssid", "CafeDoZe");
    fake_seed_str("shared", "wifi_password", "secret123");
    fake_seed_u32("vibe_prefs", "brightness", 70);
    char city[32];
    pw_wifi_prefs_t wifi;
    uint32_t brightness;
    uint8_t autodim;
    for (int i = 0; i < 5; ++i) {
        assert(pw_city_code_get(city, sizeof(city)) == ESP_OK);
        assert(pw_wifi_prefs_get(&wifi) == ESP_OK);
        assert(pw_brightness_get(&brightness) == ESP_OK);
        assert(pw_city_code_set("recife") == ESP_OK);
        assert(pw_autodim_get(&autodim) == ESP_OK);
    }
    assert(fake_live_handles() == 0);
    assert(g_open_count == g_close_count);
    assert(g_open_count >= 25); /* Every read opened and closed its handle. */
}

int main(void)
{
    struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        {"settings_init", test_settings_init},
        {"city_code_missing_is_not_found", test_city_code_missing_is_not_found},
        {"city_code_garbage_returned_as_is", test_city_code_garbage_returned_as_is},
        {"city_code_shared_preferred_over_mirror", test_city_code_shared_preferred_over_mirror},
        {"city_code_mirror_fallback", test_city_code_mirror_fallback},
        {"city_code_empty_shared_value_is_not_found",
         test_city_code_empty_shared_value_is_not_found},
        {"city_code_set_writes_mirror_only", test_city_code_set_writes_mirror_only},
        {"city_code_set_validates_arguments", test_city_code_set_validates_arguments},
        {"city_code_oversized_propagates_invalid_length",
         test_city_code_oversized_propagates_invalid_length},
        {"wifi_vibe_oversized_password_is_not_found",
         test_wifi_vibe_oversized_password_is_not_found},
        {"wifi_vibe_valid_pair", test_wifi_vibe_valid_pair},
        {"wifi_vibe_empty_password_is_open_network", test_wifi_vibe_empty_password_is_open_network},
        {"wifi_vibe_missing_password_is_not_open_network",
         test_wifi_vibe_missing_password_is_not_open_network},
        {"wifi_app_private_fallback_and_roundtrip",
         test_wifi_app_private_fallback_and_roundtrip},
        {"wifi_app_private_open_network", test_wifi_app_private_open_network},
        {"wifi_set_validates_arguments", test_wifi_set_validates_arguments},
        {"wifi_invalid_stored_pair_is_invalid_arg", test_wifi_invalid_stored_pair_is_invalid_arg},
        {"wifi_missing_password_key_is_not_found", test_wifi_missing_password_key_is_not_found},
        {"brightness_low_clamps_to_min", test_brightness_low_clamps_to_min},
        {"brightness_absent_falls_back_to_80", test_brightness_absent_falls_back_to_80},
        {"brightness_bounds_and_passthrough", test_brightness_bounds_and_passthrough},
        {"brightness_type_mismatch_falls_back", test_brightness_type_mismatch_falls_back},
        {"autodim_absent_reads_off", test_autodim_absent_reads_off},
        {"autodim_roundtrip_writes_app_namespace", test_autodim_roundtrip_writes_app_namespace},
        {"autodim_set_validates_values", test_autodim_set_validates_values},
        {"autodim_corrupt_or_mismatched_reads_off", test_autodim_corrupt_or_mismatched_reads_off},
        {"null_arguments_rejected", test_null_arguments_rejected},
        {"repeated_reads_close_every_handle", test_repeated_reads_close_every_handle},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        fake_reset();
        tests[i].fn();
        assert(fake_live_handles() == 0); /* Every handle closed after each test. */
        printf("PASS %s\n", tests[i].name);
    }
    printf("ALL %d TESTS PASSED\n", (int)(sizeof(tests) / sizeof(tests[0])));
    return 0;
}
