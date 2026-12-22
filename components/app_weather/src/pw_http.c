// SPDX-License-Identifier: Apache-2.0
#include "pw_http.h"

#include <stdlib.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"

/* Hard cap on the accumulated response body; the Open-Meteo payloads this
 * component requests are far below it, and the cap bounds a misbehaving
 * server's heap impact. */
#define PW_HTTP_BODY_MAX (256 * 1024)

typedef struct {
    char *buffer;
    size_t length;
    size_t capacity;
    bool overflow;
} http_body_t;

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    if (evt == NULL || evt->event_id != HTTP_EVENT_ON_DATA || evt->user_data == NULL) {
        return ESP_OK;
    }
    http_body_t *body = (http_body_t *)evt->user_data;
    const int data_len = evt->data_len;
    if (data_len <= 0 || body->overflow) {
        return ESP_OK; /* Keep draining; the response is already rejected. */
    }
    const size_t chunk = (size_t)data_len;
    const size_t needed = body->length + chunk + 1; /* +1 for the NUL. */
    if (needed > PW_HTTP_BODY_MAX) {
        body->overflow = true;
        return ESP_OK;
    }
    if (needed > body->capacity) {
        size_t capacity = body->capacity != 0 ? body->capacity : 512;
        while (capacity < needed) {
            capacity *= 2;
        }
        if (capacity > PW_HTTP_BODY_MAX) {
            capacity = PW_HTTP_BODY_MAX;
        }
        char *grown = (char *)realloc(body->buffer, capacity);
        if (grown == NULL) {
            body->overflow = true;
            return ESP_OK;
        }
        body->buffer = grown;
        body->capacity = capacity;
    }
    memcpy(body->buffer + body->length, evt->data, chunk);
    body->length += chunk;
    body->buffer[body->length] = '\0';
    return ESP_OK;
}

esp_err_t pw_http_get(const char *url, long *status_out, char **body_out)
{
    if (url == NULL || status_out == NULL || body_out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *status_out = 0;
    *body_out = NULL;

    http_body_t body = {.buffer = NULL, .length = 0, .capacity = 0, .overflow = false};
    const esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = PW_HTTP_TIMEOUT_MS,
        /* Open-Meteo is HTTPS-only: attach the compiled CA bundle (the build
         * enables CONFIG_MBEDTLS_CERTIFICATE_BUNDLE). Without a verification
         * option esp-tls refuses the handshake (0x8017). */
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_data = &body,
        .event_handler = http_event_handler,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        free(body.buffer);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = esp_http_client_perform(client);
    if (err == ESP_OK) {
        *status_out = esp_http_client_get_status_code(client);
        if (body.overflow) {
            err = ESP_ERR_INVALID_RESPONSE;
        }
    }
    esp_http_client_cleanup(client);

    if (err == ESP_OK) {
        if (body.buffer == NULL) { /* Empty 2xx body: hand back "". */
            body.buffer = (char *)calloc(1, 1);
            if (body.buffer == NULL) {
                err = ESP_ERR_NO_MEM;
            }
        }
        if (err == ESP_OK) {
            *body_out = body.buffer;
            return ESP_OK;
        }
    }
    free(body.buffer);
    return err;
}