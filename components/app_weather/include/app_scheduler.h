// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_settings.h" /* pw_wifi_prefs_t in the ops contract. */
#include "app_weather.h"  /* pw_location_t, pw_weather_snapshot_t. */
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------------------------------------------------------------------
 * Timing contract (all values milliseconds unless noted)
 * ------------------------------------------------------------------------ */
#define PW_SCHED_POLL_INTERVAL_MS (20LL * 60LL * 1000LL) /* Normal poll cadence. */
#define PW_SCHED_BACKOFF_START_MS (5LL * 60LL * 1000LL)  /* First retry after a failure. */
#define PW_SCHED_BACKOFF_MAX_MS (60LL * 60LL * 1000LL)   /* Retry cap (sequence 5/10/20/40/60/60...). */

/* Epoch seconds below this mean the device clock is not NTP-synced yet; the
 * scheduler then keeps the day/night flag the data already carries instead of
 * deriving one from an unsynchronized clock. */
#define PW_SCHED_CLOCK_MIN_EPOCH 1600000000LL

/* Daylight window in the resolved location's local time: [start, end). The
 * skyline day/night sheet variant follows this local-clock flag, never the
 * device UTC hour. */
#define PW_SCHED_DAY_START_HOUR 6
#define PW_SCHED_DAY_END_HOUR 18

/* Longest city code the scheduler accepts and copies (bytes incl. NUL). */
#define PW_SCHED_CITY_CODE_MAX 256

/* ---------------------------------------------------------------------------
 * State machine
 *
 * IDLE -> NEEDS_WIFI -> NEEDS_CITY -> RESOLVING -> POLLING -> STALE
 *
 * Boot routing: no usable Wi-Fi credentials -> NEEDS_WIFI (even when a city
 * code is present); credentials but no city code -> NEEDS_CITY; both present
 * -> RESOLVING (first poll cycle) -> POLLING. A poll failure keeps the
 * last-good snapshot on screen in STALE and retries with exponential backoff;
 * an invalid city code returns to NEEDS_CITY with the error flag set. */
typedef enum {
    PW_SCHED_IDLE = 0,
    PW_SCHED_NEEDS_WIFI,
    PW_SCHED_NEEDS_CITY,
    PW_SCHED_RESOLVING,
    PW_SCHED_POLLING,
    PW_SCHED_STALE,
} pw_sched_state_t;

/* Stable state name for logs/UI ("idle", "needs_wifi", ...); NULL when the
 * value is out of range. */
const char *pw_sched_state_name(pw_sched_state_t state);

/* ---------------------------------------------------------------------------
 * Dependency injection
 *
 * The scheduler core (src/pw_scheduler.c) is pure logic: every outside-world
 * operation arrives through this table, wired by the composition root (main)
 * from app_settings (Task 3), app_network and app_weather (Task 5). All
 * fields are required. `wifi_connect` blocks until the station holds an IP
 * or times out (the glue wraps the async esp_wifi start). `now_unix` returns
 * epoch seconds (NTP-synced device time).
 * ------------------------------------------------------------------------ */
typedef struct {
    esp_err_t (*city_code_get)(char *out, size_t cap);
    esp_err_t (*wifi_prefs_get)(pw_wifi_prefs_t *out);
    bool (*wifi_is_connected)(void);
    esp_err_t (*wifi_connect)(const char *ssid, const char *password);
    esp_err_t (*geo_resolve)(const char *code, pw_location_t *out);
    esp_err_t (*forecast_fetch)(const pw_location_t *loc, pw_weather_snapshot_t *out);
    esp_err_t (*cache_store)(const pw_weather_snapshot_t *snapshot);
    esp_err_t (*cache_load)(pw_weather_snapshot_t *snapshot);
    int64_t (*now_unix)(void);
} pw_scheduler_ops_t;

/* State-change notification, called synchronously from the public API in the
 * caller's task context (the device glue: its worker task). `retry_delay_ms`
 * is the interval the glue should arm its one-shot timer with; 0 means "no
 * timer" (the glue stops it). `has_error` is true whenever the last
 * completed attempt failed (invalid code, transport failure, stale data). */
typedef void (*pw_scheduler_notify_fn)(pw_sched_state_t state, bool has_error,
                                       int64_t retry_delay_ms, void *ctx);

/* Scheduler instance. Allocate/own it yourself (static, heap, or embedded);
 * the module never allocates and keeps no globals. All fields except the ops
 * table and notification context are private to the scheduler — read them
 * through the accessors and never modify them. The scratch buffers are
 * instance-owned cycle working memory (projects/AGENTS.md: prefer
 * instance-owned buffers; a poll cycle must not put the ~120 B location or
 * the ~470 B snapshot on the task stack). */
typedef struct {
    const pw_scheduler_ops_t *ops;
    pw_scheduler_notify_fn notify;
    void *notify_ctx;

    pw_sched_state_t state;
    bool has_error;
    int64_t retry_delay_ms; /* 0 = no timer armed. */
    int64_t backoff_ms;     /* Next backoff step; 0 until the first failure. */

    char city_code[PW_SCHED_CITY_CODE_MAX];
    bool have_location;
    pw_location_t location;
    bool have_snapshot;
    pw_weather_snapshot_t snapshot;
    bool is_day;

    /* Cycle scratch (private): geo/fetch results and cache-load landing
     * zones. Zeroed by pw_scheduler_init(); never read before written by a
     * cycle. */
    pw_location_t scratch_loc;
    pw_weather_snapshot_t scratch_snap;
} pw_scheduler_t;

/* ---------------------------------------------------------------------------
 * Core API
 *
 * Threading contract: the core has no internal locks — exactly one task may
 * call these functions at a time. On the device the glue makes its worker
 * task the single owner: START/TICK/RETRY/SET_CITY/STOP all travel through
 * its event queue and execute there, one at a time. Never call a core
 * function from a second task (e.g. an RPC handler); use the queued glue
 * entry points pw_scheduler_task_retry()/pw_scheduler_task_set_city_code()
 * below instead.
 * ------------------------------------------------------------------------ */

/* Bind the instance to its ops table. Every ops field and `sch` must be
 * non-NULL (ESP_ERR_INVALID_ARG otherwise); `notify` may be NULL. Resets all
 * state to IDLE. */
esp_err_t pw_scheduler_init(pw_scheduler_t *sch, const pw_scheduler_ops_t *ops,
                            pw_scheduler_notify_fn notify, void *notify_ctx);

/* Boot routing (idempotent guard: ESP_ERR_INVALID_STATE unless IDLE). Runs
 * the first poll cycle synchronously when Wi-Fi credentials and a city code
 * are both present, so it blocks on the network for up to the ops' timeouts;
 * call it from task context, never from a timer/ISR callback. The resulting
 * state is published through `notify`. */
esp_err_t pw_scheduler_start(pw_scheduler_t *sch);

/* Run one poll cycle now (the armed retry/poll timer expired, or a queued
 * "retry now" event arrived after settings changed). This is also the
 * non-destructive resume path out of NEEDS_WIFI/NEEDS_CITY: the cycle
 * re-reads the Wi-Fi prefs and city code, so saving credentials and posting
 * a retry event resumes the machine without stop/start (which would destroy
 * the task and the in-memory last-good snapshot). ESP_OK when a cycle ran —
 * the outcome lives in the state, not the return code; ESP_ERR_INVALID_STATE
 * when not started. Blocking: call from the owning (worker) task only. */
esp_err_t pw_scheduler_on_timer(pw_scheduler_t *sch);

/* Store a new city code and run a full resolve+poll cycle synchronously.
 * Rejects NULL, empty, whitespace-only and >= PW_SCHED_CITY_CODE_MAX-byte
 * codes with ESP_ERR_INVALID_ARG before touching storage or the network;
 * ESP_ERR_INVALID_STATE when not started. The code is kept in the instance
 * only — persist it with the settings module's pw_city_code_set() before or
 * after calling.
 *
 * Device callers (Task 7's set_city RPC / keyboard entry) must NOT call this
 * directly from their own task — it would mutate the instance concurrently
 * with the worker. Route it through pw_scheduler_task_set_city_code(),
 * which queues the code for the worker to apply here. This function remains
 * the single-owner entry point for host tests and embedders. */
esp_err_t pw_scheduler_set_city_code(pw_scheduler_t *sch, const char *code);

/* Return to IDLE and disarm the retry timer (notify publishes delay 0).
 * Cached snapshot/location data is kept for a later start. */
esp_err_t pw_scheduler_stop(pw_scheduler_t *sch);

/* ---------------------------------------------------------------------------
 * Read-only accessors — Task 7 UI bindings; READ THE THREADING RULE
 *
 * The core has no locks and the instance is mutated word-by-word inside a
 * cycle (the snapshot struct is ~470 B — a multi-word copy with no
 * atomics). The single-owner design therefore applies to reads as well:
 *
 *   - These accessors are safe ONLY from the notify-callback context, i.e.
 *     synchronously inside pw_scheduler_notify_fn (which the device glue
 *     runs on its worker task, between cycles' mutations), or from code that
 *     runs on that same worker task.
 *   - A UI/render task or RPC handler must NOT call them directly: it can
 *     observe a torn snapshot/state while the worker assigns it mid-cycle.
 *     Task 7 pattern: do every rendering read inside the notify callback —
 *     copy the fields you need into a UI-owned buffer there, and let the
 *     render task consume only that copy.
 *   - The pointers returned by pw_scheduler_get_snapshot()/
 *     pw_scheduler_get_location() are owned by the instance and valid ONLY
 *     within the current notify-callback invocation; the next cycle may
 *     overwrite (or NULL) the data behind them. Never retain them.
 * ------------------------------------------------------------------------ */

pw_sched_state_t pw_scheduler_get_state(const pw_scheduler_t *sch);
/* True when the last completed attempt failed (invalid code or a fetch
 * failure that degraded to STALE / retry). */
bool pw_scheduler_has_error(const pw_scheduler_t *sch);
/* True in the STALE state: the screen shows the last-good snapshot plus a
 * visible stale indicator. */
bool pw_scheduler_is_stale(const pw_scheduler_t *sch);
/* Day/night flag for the skyline sheet variant: computed from the snapshot's
 * utc_offset_seconds at the synced clock, or the flag the data carries when
 * the clock is not yet synced. */
bool pw_scheduler_get_is_day(const pw_scheduler_t *sch);
/* Interval the glue should arm its one-shot timer with; 0 = no timer. */
int64_t pw_scheduler_retry_delay_ms(const pw_scheduler_t *sch);
/* Current snapshot (fresh or last-good), or NULL when nothing is available
 * yet. Notify-callback context only; the pointer is owned by the scheduler
 * and valid only within the current callback (see the accessor contract
 * above). */
const pw_weather_snapshot_t *pw_scheduler_get_snapshot(const pw_scheduler_t *sch);
/* Resolved location, or NULL until the first successful resolve. */
const pw_location_t *pw_scheduler_get_location(const pw_scheduler_t *sch);
/* City display name: the resolved location's name, falling back to the
 * configured city code (e.g. a bare "lat,lng" entry), then "". Never NULL-
 * overflows `cap`. */
void pw_scheduler_city_name_get(const pw_scheduler_t *sch, char *out, size_t cap);

/* ---------------------------------------------------------------------------
 * Pure time helpers (no ops needed; host-testable)
 * ------------------------------------------------------------------------ */

/* Local epoch seconds = UTC + offset. */
int64_t pw_sched_local_unix(int64_t now_utc, int32_t utc_offset_seconds);
/* Daylight flag for the given UTC instant at the location's offset: local
 * hour within [PW_SCHED_DAY_START_HOUR, PW_SCHED_DAY_END_HOUR). */
bool pw_sched_is_day(int64_t now_utc, int32_t utc_offset_seconds);

/* ---------------------------------------------------------------------------
 * Device glue (src/pw_scheduler_task.c; ESP-IDF/FreeRTOS only — not part of
 * the host-testable core)
 *
 * Owns a static scheduler instance, a worker task (blocking network cycles
 * never run in timer/ISR context) and a one-shot esp_timer armed from the
 * notify delay. esp_timer is monotonic, so the 20-minute cadence is stable
 * across NTP clock jumps. Every entry point below is thread-safe: it only
 * posts to the worker's event queue, so any task may call it. The queue is
 * shallow (depth 2); a send that cannot fit within 1 s returns
 * ESP_ERR_TIMEOUT (a long cycle is still running) and the caller may retry
 * later — events are never silently lost on the success path.
 * ------------------------------------------------------------------------ */

/* Create the worker task and arm the first cycle. `user_notify` (may be NULL)
 * is called from the worker task after every state change. ESP_ERR_INVALID_STATE
 * when already started. */
esp_err_t pw_scheduler_task_start(const pw_scheduler_ops_t *ops,
                                  pw_scheduler_notify_fn user_notify, void *user_ctx);
/* Queue a stop and delete the worker task (best effort; ESP_ERR_INVALID_STATE
 * when not started). */
esp_err_t pw_scheduler_task_stop(void);

/* Queue a "settings changed / retry now" evaluation (EVENT_RETRY): the worker
 * runs one cycle immediately, re-reading the Wi-Fi prefs and city code. This
 * is the non-destructive resume path for Task 7's Wi-Fi page — after saving
 * credentials (pw_wifi_prefs_set), call this so the machine leaves
 * NEEDS_WIFI without stop/start, which would destroy the task and the
 * in-memory last-good snapshot. ESP_ERR_INVALID_STATE when the glue is not
 * running; ESP_ERR_TIMEOUT when the queue stays full for 1 s (retry later —
 * the running cycle re-publishes its outcome either way). */
esp_err_t pw_scheduler_task_retry(void);

/* Same as pw_scheduler_task_retry(), but posts with zero wait and returns
 * immediately: ESP_OK when queued, ESP_ERR_TIMEOUT when the queue is full
 * (a cycle is already running), ESP_ERR_INVALID_STATE when not running.
 * Safe from any context, including esp_timer/button callbacks (never
 * blocks). A dropped force-sync simply skips this attempt. */
esp_err_t pw_scheduler_task_retry_nowait(void);

/* Queue a city-code change (EVENT_SET_CITY) for the worker to apply via
 * pw_scheduler_set_city_code(): the supported path for Task 7's set_city RPC
 * / keyboard entry. Calling the core function directly from another task
 * would violate the single-owner contract (see the core API note). NULL,
 * empty and >= PW_SCHED_CITY_CODE_MAX-byte codes are rejected at enqueue
 * (ESP_ERR_INVALID_ARG); whitespace-only codes pass the cheap enqueue check
 * and are rejected by the core in the worker (the state simply stays
 * unchanged). The code is NOT persisted here — Task 7 still calls
 * pw_city_code_set() itself. ESP_ERR_INVALID_STATE when the glue is not
 * running; ESP_ERR_TIMEOUT when the queue stays full for 1 s. */
esp_err_t pw_scheduler_task_set_city_code(const char *code);

/* The glue's singleton, for READS ONLY and only from the notify-callback
 * context (app_scheduler_notify_fn): the glue publishes it in glue_notify
 * before invoking the callback, so it is NULL before the first notify and
 * the snapshot behind it is stable only inside that callback. The UI reads
 * the current snapshot there and publishes it through UI-owned atomics;
 * every other thread sees that published copy, never the live scheduler. */
const pw_scheduler_t *pw_scheduler_task_instance(void);

#ifdef __cplusplus
}
#endif
