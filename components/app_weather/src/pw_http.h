// SPDX-License-Identifier: Apache-2.0
/* HTTPS transport for app_weather (private). The only file in the component
 * that touches esp_http_client/esp-tls; everything else is host-testable.
 * Host tests supply their own fake pw_http_get() (see
 * tests/host/app_weather_host_test.c). */
#pragma once

#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PW_HTTP_TIMEOUT_MS 10000

/* Perform an HTTPS GET of `url` with a 10 s timeout.
 *
 * On ESP_OK: `*status_out` holds the HTTP status (4xx/5xx are reported here,
 * not as errors) and `*body_out` is a malloc'd, NUL-terminated response body
 * (possibly empty) that the caller must free(). On any error `*body_out` is
 * NULL and the underlying esp_http_client/esp-tls error propagates.
 *
 * The body accumulates in memory up to 256 KiB; oversized or realloc-failed
 * responses are reported as ESP_ERR_INVALID_RESPONSE. No logging: request
 * URLs can carry city names. */
esp_err_t pw_http_get(const char *url, long *status_out, char **body_out);

#ifdef __cplusplus
}
#endif