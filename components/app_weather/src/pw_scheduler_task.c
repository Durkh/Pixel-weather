// SPDX-License-Identifier: Apache-2.0
/* Device glue for the poll scheduler (Task 6): worker task + one-shot timer.
 *
 * The core (pw_scheduler.c) is pure logic and blocks on the ops table; this
 * file gives it a life on the device:
 *
 *  - a FreeRTOS worker task runs every cycle (HTTP/NVS/Wi-Fi waits must never
 *    execute in timer-callback context),
 *  - a one-shot esp_timer is armed from the published retry delay and posts
 *    TICK events; esp_timer is monotonic, so the 20-minute cadence is stable
 *    across NTP clock jumps,
 *  - all core calls are serialized through the worker task (single owner).
 *
 * The instance is static glue state — the scheduler core itself keeps no
 * globals. No logging here: the app_weather component convention (and the
 * caller's notify callback owns state logging). */
#include "app_scheduler.h"

#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_timer.h"

#define PW_SCHED_TASK_NAME "pw_scheduler"
#define PW_SCHED_TASK_STACK 8192 /* HTTP/TLS cycles run here; heap-heavy. */
#define PW_SCHED_TASK_PRIO 4     /* Below GSP/display tasks; network waits. */
#define PW_SCHED_QUEUE_DEPTH 2

typedef enum {
    EVENT_START = 0,
    EVENT_TICK,
    EVENT_STOP,
} sched_event_t;

static pw_scheduler_t s_scheduler;
static pw_scheduler_notify_fn s_user_notify;
static void *s_user_ctx;
static TaskHandle_t s_task;
static QueueHandle_t s_queue;
static esp_timer_handle_t s_timer;
static bool s_running;

/* Runs in the worker task (the only context that touches the core). */
static void glue_notify(pw_sched_state_t state, bool has_error, int64_t retry_delay_ms,
                        void *ctx)
{
    (void)ctx;
    if (s_timer != NULL) {
        if (retry_delay_ms > 0) {
            (void)esp_timer_start_once(s_timer, (int64_t)retry_delay_ms * 1000);
        } else {
            (void)esp_timer_stop(s_timer);
        }
    }
    if (s_user_notify != NULL) {
        s_user_notify(state, has_error, retry_delay_ms, s_user_ctx);
    }
}

/* esp_timer dispatch-task context: post a TICK (never runs the cycle). */
static void timer_cb(void *arg)
{
    (void)arg;
    const sched_event_t event = EVENT_TICK;
    (void)xQueueSend(s_queue, &event, 0); /* Full queue = a cycle is running;
                                           * dropping the tick is safe: the
                                           * running cycle re-arms the timer. */
}

static void scheduler_task(void *arg)
{
    (void)arg;
    sched_event_t event;
    for (;;) {
        if (xQueueReceive(s_queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        switch (event) {
        case EVENT_START:
            (void)pw_scheduler_start(&s_scheduler);
            break;
        case EVENT_TICK:
            (void)pw_scheduler_on_timer(&s_scheduler);
            break;
        case EVENT_STOP:
            (void)pw_scheduler_stop(&s_scheduler); /* Publishes delay 0 -> timer off. */
            if (s_timer != NULL) {
                (void)esp_timer_stop(s_timer);
                (void)esp_timer_delete(s_timer);
                s_timer = NULL;
            }
            if (s_queue != NULL) {
                (void)vQueueDelete(s_queue);
                s_queue = NULL;
            }
            s_running = false;
            s_task = NULL;
            vTaskDelete(NULL);
            return;
        default:
            break;
        }
    }
}

esp_err_t pw_scheduler_task_start(const pw_scheduler_ops_t *ops,
                                  pw_scheduler_notify_fn user_notify, void *user_ctx)
{
    if (s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t err = pw_scheduler_init(&s_scheduler, ops, glue_notify, NULL);
    if (err != ESP_OK) {
        return err;
    }
    s_user_notify = user_notify;
    s_user_ctx = user_ctx;

    s_queue = xQueueCreate(PW_SCHED_QUEUE_DEPTH, sizeof(sched_event_t));
    if (s_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    const esp_timer_create_args_t timer_args = {
        .callback = timer_cb,
        .name = PW_SCHED_TASK_NAME,
    };
    const esp_err_t timer_err = esp_timer_create(&timer_args, &s_timer);
    if (timer_err != ESP_OK) {
        (void)vQueueDelete(s_queue);
        s_queue = NULL;
        return timer_err;
    }
    if (xTaskCreate(scheduler_task, PW_SCHED_TASK_NAME, PW_SCHED_TASK_STACK, NULL,
                    PW_SCHED_TASK_PRIO, &s_task) != pdPASS) {
        s_task = NULL;
        (void)esp_timer_delete(s_timer);
        s_timer = NULL;
        (void)vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_running = true;
    const sched_event_t start = EVENT_START;
    (void)xQueueSend(s_queue, &start, 0);
    return ESP_OK;
}

esp_err_t pw_scheduler_task_stop(void)
{
    if (!s_running || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const sched_event_t stop = EVENT_STOP;
    if (xQueueSend(s_queue, &stop, pdMS_TO_TICKS(1000)) != pdTRUE) {
        return ESP_ERR_TIMEOUT; /* A long cycle is still running; retry later. */
    }
    return ESP_OK;
}