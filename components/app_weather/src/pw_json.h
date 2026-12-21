// SPDX-License-Identifier: Apache-2.0
/* Minimal JSON DOM parser for the Open-Meteo responses (private to
 * app_weather). Self-contained: no external dependencies, allocation
 * failures propagate, strings are UTF-8 byte sequences with \uXXXX (incl.
 * surrogate pairs) decoded to UTF-8. Host unit tests compile this file
 * directly (tests/host/app_weather_host_test.c). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PW_JSON_NULL,
    PW_JSON_BOOL,
    PW_JSON_NUMBER,
    PW_JSON_STRING,
    PW_JSON_ARRAY,
    PW_JSON_OBJECT
} pw_json_type_t;

typedef struct pw_json_value pw_json_value_t;

typedef struct {
    char *key; /* malloc'd; owned by the object. */
    pw_json_value_t *value;
} pw_json_member_t;

struct pw_json_value {
    pw_json_type_t type;
    double number;                /* PW_JSON_NUMBER. */
    bool boolean;                 /* PW_JSON_BOOL. */
    char *string;                 /* PW_JSON_STRING: UTF-8, NUL-terminated. */
    pw_json_value_t **items;      /* PW_JSON_ARRAY. */
    size_t item_count;
    pw_json_member_t *members;    /* PW_JSON_OBJECT. */
    size_t member_count;
};

/* Parse `text` (NUL-terminated, any UTF-8) into a freshly allocated DOM.
 * Returns ESP_OK, ESP_ERR_INVALID_RESPONSE for malformed input (including
 * trailing content after the top-level value), ESP_ERR_NO_MEM on allocation
 * failure or ESP_ERR_INVALID_ARG for NULL arguments. The caller must release
 * the result with pw_json_free(). */
esp_err_t pw_json_parse(const char *text, pw_json_value_t **out);

/* Recursively free a DOM parsed by pw_json_parse(). NULL-safe. */
void pw_json_free(pw_json_value_t *value);

/* Lookups return NULL when the member/element is absent or of another type. */
const pw_json_value_t *pw_json_obj_get(const pw_json_value_t *object, const char *key);
const pw_json_value_t *pw_json_array_get(const pw_json_value_t *array, size_t index);
size_t pw_json_array_size(const pw_json_value_t *array);

/* Typed accessors; `fallback` is returned for absent/wrong-typed members. */
double pw_json_number(const pw_json_value_t *value, double fallback);
bool pw_json_bool(const pw_json_value_t *value, bool fallback);
const char *pw_json_string(const pw_json_value_t *value, const char *fallback);
bool pw_json_is_object(const pw_json_value_t *value);
bool pw_json_is_array(const pw_json_value_t *value);

#ifdef __cplusplus
}
#endif