// SPDX-License-Identifier: Apache-2.0
/* Wi-Fi connect worker for the UI controller (Task 7b review fix). See
 * pw_wifi_connect.h for the contract.
 *
 * The render task hands one (ssid, password) pair to this worker and gets a
 * state back through the mutex-guarded poll API; the blocking attempt itself
 * (pw_net_connect_blocking, up to PW_NET_CONNECT_TIMEOUT_MS) runs here, so
 * GSP rendering, touch and timers keep moving while the station associates.
 *
 * Credential handling follows the ledger constraint: pw_wifi_prefs_set() runs
 * only after the connection succeeded, inside the worker, and the queued
 * copy is wiped as soon as the attempt resolves (success or failure).
 *
 * Lifecycle mirrors the scheduler glue (pw_scheduler_task.c): static module
 * state, a shallow queue, and a post-only shutdown the worker completes by
 * deleting its own queue and task. No logging of credentials anywhere. */
#include "pw_wifi_connect.h"

#include <string.h>

#include "app_network.h"
#include "app_settings.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "pw_wifi_conn";

#define PW_WIFI_CONN_TASK_NAME "pw_wifi_conn"
#define PW_WIFI_CONN_TASK_STACK 4096 /* Station connect + NVS write; no TLS. */
#define PW_WIFI_CONN_TASK_PRIO 4     /* Below GSP/display tasks; network waits. */
#define PW_WIFI_CONN_QUEUE_DEPTH 1   /* One attempt in flight at a time. */

/* Queue item: the credential pair the worker copies out and wipes after the
 * attempt. Sizes mirror pw_wifi_prefs_t (ssid[33], password[65]). */
typedef struct {
    char ssid[PW_NET_SSID_MAX];
    char password[65];
} wifi_connect_req_t;

static QueueHandle_t s_queue;
static SemaphoreHandle_t s_state_lock;
static pw_wifi_conn_state_t s_state = PW_WIFI_CONN_IDLE;
static bool s_running;

static void set_state(pw_wifi_conn_state_t state)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    s_state = state;
    xSemaphoreGive(s_state_lock);
}

static void connect_task(void *arg)
{
    (void)arg;
    wifi_connect_req_t req;
    for (;;) {
        if (xQueueReceive(s_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (req.ssid[0] == '\0') { /* Shutdown poison: clean up and exit. */
            (void)vQueueDelete(s_queue);
            s_queue = NULL;
            s_running = false;
            vTaskDelete(NULL);
            return;
        }
        set_state(PW_WIFI_CONN_RUNNING);
        const esp_err_t err = pw_net_connect_blocking(req.ssid, req.password);
        if (err == ESP_OK) {
            /* Creds only after a successful connection (ledger constraint). */
            (void)pw_wifi_prefs_set(req.ssid, req.password);
        }
        memset(&req, 0, sizeof(req)); /* Wipe the credential copy. */
        set_state(err == ESP_OK ? PW_WIFI_CONN_OK : PW_WIFI_CONN_FAIL);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "connect attempt failed (0x%x)", (unsigned)err);
        }
    }
}

esp_err_t pw_wifi_connect_init(void)
{
    if (s_running) {
        return ESP_OK; /* Idempotent, like pw_net_init. */
    }
    if (s_state_lock == NULL) {
        s_state_lock = xSemaphoreCreateMutex();
        if (s_state_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }
    s_queue = xQueueCreate(PW_WIFI_CONN_QUEUE_DEPTH, sizeof(wifi_connect_req_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (xTaskCreate(connect_task, PW_WIFI_CONN_TASK_NAME, PW_WIFI_CONN_TASK_STACK,
                    NULL, PW_WIFI_CONN_TASK_PRIO, NULL) != pdPASS) {
        (void)vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_state = PW_WIFI_CONN_IDLE;
    s_running = true;
    return ESP_OK;
}

esp_err_t pw_wifi_connect_shutdown(void)
{
    if (!s_running || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const wifi_connect_req_t poison = {0};
    if (xQueueSend(s_queue, &poison, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT; /* A full queue means an attempt is running;
                                 * the poison follows it and the worker exits
                                 * once the attempt resolves. */
    }
    return ESP_OK;
}

esp_err_t pw_wifi_connect_request(const char *ssid, const char *password)
{
    if (!s_running || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) >= PW_NET_SSID_MAX ||
        password == NULL || strlen(password) >= 65) { /* 65 = password field. */
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (s_state != PW_WIFI_CONN_IDLE) {
        xSemaphoreGive(s_state_lock);
        return ESP_ERR_INVALID_STATE; /* An attempt is in flight. */
    }
    s_state = PW_WIFI_CONN_PENDING;
    xSemaphoreGive(s_state_lock);

    wifi_connect_req_t req = {0};
    (void)strlcpy(req.ssid, ssid, sizeof(req.ssid));
    (void)strlcpy(req.password, password, sizeof(req.password));
    if (xQueueSend(s_queue, &req, 0) != pdTRUE) {
        /* Unreachable with depth 1 and the IDLE guard above; keep the state
         * consistent anyway. */
        set_state(PW_WIFI_CONN_IDLE);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

pw_wifi_conn_state_t pw_wifi_connect_state(void)
{
    if (s_state_lock == NULL) {
        return PW_WIFI_CONN_IDLE;
    }
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    const pw_wifi_conn_state_t state = s_state;
    xSemaphoreGive(s_state_lock);
    return state;
}

void pw_wifi_connect_consume(void)
{
    xSemaphoreTake(s_state_lock, portMAX_DELAY);
    if (s_state == PW_WIFI_CONN_OK || s_state == PW_WIFI_CONN_FAIL) {
        s_state = PW_WIFI_CONN_IDLE;
    }
    xSemaphoreGive(s_state_lock);
}
