// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Asynchronous Wi-Fi connect worker (Task 7b review fix).
 *
 * The UI render task must never run the blocking station connection: it can
 * take up to PW_NET_CONNECT_TIMEOUT_MS and would freeze rendering, touch and
 * timers. This worker owns the attempt on its own task and persists the
 * credentials only after a successful connection (ledger constraint).
 *
 * Device-only glue (FreeRTOS task/queue); the native preview backend stubs
 * this API (host/platform_pc.c). One attempt is in flight at a time: while
 * the state is not PW_WIFI_CONN_IDLE, pw_wifi_connect_request() rejects with
 * ESP_ERR_INVALID_STATE. The UI task is the single consumer of a finished
 * result (pw_wifi_connect_state()/pw_wifi_connect_consume()); the worker
 * never touches UI state. */

typedef enum {
    PW_WIFI_CONN_IDLE = 0,    /* No attempt in flight; result consumed. */
    PW_WIFI_CONN_PENDING,     /* Queued; the worker has not dequeued yet. */
    PW_WIFI_CONN_RUNNING,     /* The blocking attempt is running. */
    PW_WIFI_CONN_OK,          /* Connected; credentials already persisted. */
    PW_WIFI_CONN_FAIL,        /* The attempt timed out or failed. */
} pw_wifi_conn_state_t;

/* Create the request queue and worker task. Idempotent: later calls return
 * ESP_OK. Task context (the controller create path). */
esp_err_t pw_wifi_connect_init(void);

/* Ask the worker to stop (post-only, like the scheduler glue's stop: an
 * in-flight attempt finishes first and the worker deletes its own queue).
 * The worker never references controller state, so it is safe to destroy
 * the controller while the worker drains; quiesce new request sources first
 * (the controller detaches UI events before calling this). ESP_ERR_INVALID_STATE
 * when not running; ESP_ERR_TIMEOUT when the queue stayed full for 1 s (an
 * attempt was about to be dequeued) — call again later to finish the stop. */
esp_err_t pw_wifi_connect_shutdown(void);

/* Queue a connection attempt. The credentials are copied into the queue item
 * and wiped by the worker once the attempt resolves; this module never logs
 * or persists them on the failure path. ESP_ERR_INVALID_ARG for a NULL/empty/
 * oversized ssid or password, ESP_ERR_INVALID_STATE when not initialized or
 * another attempt is still in flight, ESP_ERR_NO_MEM when the queue cannot
 * hold the request. */
esp_err_t pw_wifi_connect_request(const char *ssid, const char *password);

/* Current attempt state (thread-safe peek). */
pw_wifi_conn_state_t pw_wifi_connect_state(void);

/* Consume a finished result (OK/FAIL -> IDLE). No-op in any other state.
 * Call from the single consumer (the UI task's connect poll). */
void pw_wifi_connect_consume(void);

#ifdef __cplusplus
}
#endif
