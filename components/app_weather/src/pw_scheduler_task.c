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
 *  - round-10 hardening: the worker's queue wait is bounded by the same
 *    monotonic deadline the timer is armed with, so a missed esp_timer
 *    callback self-heals into a cycle run instead of freezing polling.
 *    On device round 10 an armed one-shot never fired (two independent
 *    arming events, zero callbacks over 7.5 h of uptime); the timer stays
 *    the primary wake, the bounded wait is the safety net,
 *  - all core calls are serialized through the worker task (single owner):
 *    external actions arrive as queued events — RETRY resumes the machine
 *    after settings change (e.g. the Wi-Fi page saved credentials) without
 *    destroying the task or the in-memory last-good snapshot, and SET_CITY
 *    carries the code from any caller task to the worker.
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
#define PW_SCHED_QUEUE_WAIT_MS 1000 /* Bounded send wait (stop/retry/set_city). */

typedef enum {
    EVENT_START = 0,
    EVENT_TICK,
    EVENT_RETRY, /* Settings changed / "retry now": re-run a cycle. */
    EVENT_SET_CITY, /* A caller task asks the worker to store a city code. */
    EVENT_STOP,
} sched_event_type_t;

/* Queue item: the event plus the city-code payload for EVENT_SET_CITY. The
 * ~260 B struct is copied by value through the queue; the worker task keeps
 * one as its loop local (justified against the 8192 B task stack budget —
 * a single local, and the cycle it dispatches now uses instance-owned
 * scratch buffers instead of stack aggregates). */
typedef struct {
    sched_event_type_t type;
    char code[PW_SCHED_CITY_CODE_MAX];
} sched_event_t;

static pw_scheduler_t s_scheduler;
static pw_scheduler_notify_fn s_user_notify;
static void *s_user_ctx;
static TaskHandle_t s_task;
static QueueHandle_t s_queue;
static esp_timer_handle_t s_timer;
static bool s_running;
/* Last instance seen by glue_notify; NULL between start and the first notify.
 * Written in the worker task, read only through the notify-context accessors. */
static pw_scheduler_t *s_current;
/* Monotonic deadline (esp_timer_get_time() µs) of the next scheduled attempt;
 * 0 = wait indefinitely. Set by glue_notify (worker-task context) and read by
 * the worker loop only — single owner, no locking. Backs the bounded queue
 * wait that self-heals a missed esp_timer callback (round-10 hardening). */
static int64_t s_next_attempt_us;

/* Runs in the worker task (the only context that touches the core). */
static void glue_notify(pw_sched_state_t state, bool has_error, int64_t retry_delay_ms,
                        void *ctx)
{
    (void)ctx;
    s_current = &s_scheduler; /* Publish the instance for the accessors below. */
    s_next_attempt_us =
        (retry_delay_ms > 0)
            ? esp_timer_get_time() + (int64_t)retry_delay_ms * 1000
            : 0;
    if (s_timer != NULL) {
        if (retry_delay_ms > 0) {
            /* The arm result is deliberately not checked: the bounded worker
             * wait carries the cadence when a timer ever fails to fire (the
             * component convention forbids logging here, and a failed arm is
             * no longer a fault — the deadline below is the safety net). */
            (void)esp_timer_start_once(s_timer, (int64_t)retry_delay_ms * 1000);
        } else {
            (void)esp_timer_stop(s_timer);
        }
    }
    if (s_user_notify != NULL) {
        s_user_notify(state, has_error, retry_delay_ms, s_user_ctx);
    }
}

/* Post an event with a bounded wait. Returns ESP_OK, ESP_ERR_TIMEOUT (queue
 * full for the whole wait) or ESP_ERR_INVALID_STATE (not running). */
static esp_err_t post_event(const sched_event_t *event, TickType_t wait)
{
    if (!s_running || s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xQueueSend(s_queue, event, wait) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

/* esp_timer dispatch-task context: post a TICK (never runs the cycle). */
static void timer_cb(void *arg)
{
    (void)arg;
    const sched_event_t event = {.type = EVENT_TICK};
    (void)xQueueSend(s_queue, &event, 0); /* Full queue = a cycle is running;
                                           * dropping the tick is safe: the
                                           * running cycle re-arms the timer. */
}

static void scheduler_task(void *arg)
{
    (void)arg;
    sched_event_t event;
    for (;;) {
        /* Round-10 hardening: bound the wait by the published deadline. The
         * one-shot esp_timer is the primary wake; when it misses the
         * deadline (observed on device round 10: an armed one-shot never
         * fired), the wait below expires and the cycle runs anyway, so the
         * cadence has no single point of failure. The deadline is a
         * monotonic esp_timer_get_time() reading — immune to NTP clock
         * jumps exactly like the timer it backs up. */
        TickType_t wait = portMAX_DELAY;
        if (s_next_attempt_us > 0) {
            const int64_t remaining_us =
                s_next_attempt_us - esp_timer_get_time();
            if (remaining_us > 0) {
                wait = pdMS_TO_TICKS((remaining_us + 999) / 1000);
                if (wait == 0) {
                    wait = 1; /* Sub-tick remainder: re-check on the next tick. */
                }
            } else {
                /* Deadline already past (e.g. a long cycle overran it):
                 * poll once so the self-heal below runs the cycle now
                 * instead of blocking on a stale deadline. */
                wait = 0;
            }
        }
        const bool received = (xQueueReceive(s_queue, &event, wait) == pdTRUE);
        if (!received) {
            if (s_next_attempt_us > 0 &&
                esp_timer_get_time() >= s_next_attempt_us) {
                /* Deadline passed with no event: self-heal a missed timer.
                 * A cycle that is still running cannot happen — this worker
                 * is the only cycle executor and it is here, not in the
                 * switch below. */
                (void)pw_scheduler_on_timer(&s_scheduler);
            }
            continue; /* No event and no deadline: wait again. */
        }
        switch (event.type) {
        case EVENT_START:
            (void)pw_scheduler_start(&s_scheduler);
            break;
        case EVENT_TICK:
        case EVENT_RETRY:
            /* TICK = the armed timer expired; RETRY = a caller changed
             * settings (e.g. saved Wi-Fi credentials) and needs an immediate
             * non-destructive re-evaluation. Both re-read prefs/code inside
             * the cycle, so a successful RETRY resumes NEEDS_WIFI/NEEDS_CITY
             * without stop/start. IDLE simply reports invalid state. */
            (void)pw_scheduler_on_timer(&s_scheduler);
            break;
        case EVENT_SET_CITY:
            /* Single-owner path for set_city: the code arrived queued from
             * another task; the core re-validates it here. */
            (void)pw_scheduler_set_city_code(&s_scheduler, event.code);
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
    s_next_attempt_us = 0; /* No deadline carried over from a previous run. */
    const sched_event_t start = {.type = EVENT_START};
    (void)xQueueSend(s_queue, &start, 0); /* Fresh queue: cannot be full. */
    return ESP_OK;
}

esp_err_t pw_scheduler_task_stop(void)
{
    const sched_event_t stop = {.type = EVENT_STOP};
    return post_event(&stop, pdMS_TO_TICKS(PW_SCHED_QUEUE_WAIT_MS));
}

esp_err_t pw_scheduler_task_retry(void)
{
    const sched_event_t retry = {.type = EVENT_RETRY};
    return post_event(&retry, pdMS_TO_TICKS(PW_SCHED_QUEUE_WAIT_MS));
}

esp_err_t pw_scheduler_task_retry_nowait(void)
{
    return post_event(&(const sched_event_t){.type = EVENT_RETRY}, 0);
}

esp_err_t pw_scheduler_task_set_city_code(const char *code)
{
    if (code == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Cheap enqueue-time rejection for fast caller feedback (the worker's
     * core call re-validates, including whitespace-only codes). */
    const size_t length = strlen(code);
    if (length == 0 || length >= PW_SCHED_CITY_CODE_MAX) {
        return ESP_ERR_INVALID_ARG;
    }
    sched_event_t event = {.type = EVENT_SET_CITY};
    memcpy(event.code, code, length + 1);
    return post_event(&event, pdMS_TO_TICKS(PW_SCHED_QUEUE_WAIT_MS));
}

const pw_scheduler_t *pw_scheduler_task_instance(void)
{
    return s_current;
}
