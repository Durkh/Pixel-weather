// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_scheduler.h" /* pw_sched_state_t in the public notify API. */
#include "esp_err.h"
#include "esp_gsp.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Opaque UI controller; ownership and threading contracts: ../README.md. */
typedef struct app_weather_ui *app_weather_ui_handle_t;

/** Value copy for diagnostics; no pointers into private controller state. */
typedef struct {
    uint32_t frames_submitted;      /**< Skyline frames submitted since create. */
    uint8_t skyline_state;          /**< Last submitted pw_state_id_t, or 0xFF. */
    bool skyline_day;               /**< Day variant of the last submission. */
    uint8_t overlay;                /**< 0 none, 1 Wi-Fi, 2 city, 3 details, 4 system. */
    uint16_t page;                  /**< Last committed page_flow page index. */
    char city_code[64];             /**< City code most recently applied (empty = none). */
    esp_gsp_err_t last_error;       /**< Most recent setter/attach error, or ESP_GSP_OK. */
} app_weather_ui_snapshot_t;

/** Create the weather UI controller for ui; the caller owns *out_handle.
 * ui/out_handle must be non-NULL and ui must outlive the controller. The
 * controller reads the scheduler snapshot only from its notify callback
 * (pw_scheduler_task_instance) and publishes it through UI-owned atomics;
 * every other thread sees that published copy. Returns ESP_GSP_OK or a GSP
 * error; clears *out_handle on failure. */
esp_gsp_err_t app_weather_ui_create(esp_gsp_handle_t ui,
                                    app_weather_ui_handle_t *out_handle);

/** Copy diagnostics to out_snapshot; both arguments must be non-NULL.
 * Call on the UI loop or after dispatch stops; this is not a cross-thread
 * read. Returns ESP_GSP_OK or ESP_GSP_ERR_INVALID_ARG; output unchanged on
 * error. */
esp_gsp_err_t app_weather_ui_read(app_weather_ui_handle_t handle,
                                  app_weather_ui_snapshot_t *out_snapshot);

/** Detach callbacks, release the controller and clear *handle. Quiesce
 * event/timer dispatch first and keep the borrowed ui alive. Returns
 * ESP_GSP_OK or a GSP error; retains the handle if cleanup fails. */
esp_gsp_err_t app_weather_ui_destroy(app_weather_ui_handle_t *handle);

/** Publish a scheduler state transition to the controller (called from the
 * scheduler notify callback, i.e. the glue worker task). The controller
 * copies the fields it needs there and publishes them through atomics; the
 * UI task consumes only that copy. NULL-safe. */
void app_weather_ui_on_scheduler_state(app_weather_ui_handle_t handle,
                                       pw_sched_state_t state, bool has_error,
                                       int64_t retry_delay_ms);

/** Register the panel-brightness sink (percent 10..100, called on the UI
 * task whenever the effective value changes: slider, boot prefill or the
 * Auto Dim night window). The composition root registers it once after
 * create, before any input can arrive; NULL removes it. Without a sink the
 * slider still updates its label (preview). */
void app_weather_ui_set_brightness_sink(app_weather_ui_handle_t handle,
                                        void (*sink)(uint8_t percent));

#ifdef __cplusplus
}
#endif