// SPDX-License-Identifier: Apache-2.0
/* Native-preview stand-in for ESP-IDF's esp_err.h. Values match the pinned
 * ESP-IDF (and esp_gsp.h's own fallback aliases); esp_gsp.h picks this up
 * through its __has_include("esp_err.h") branch. */
#pragma once

#include <stddef.h>
#include <stdint.h>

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