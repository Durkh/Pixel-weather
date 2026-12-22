// SPDX-License-Identifier: Apache-2.0
/* Device orientation service. Keeps the square CO5300 panel upright by rotating
 * it to match gravity, read from the BMI270 accelerometer.
 *
 * Design (docs/superpowers/specs/2026-12-20-pixel-weather-design.md,
 * "Approved addition: auto-rotate"):
 *  - a ~2 Hz polling task reads acceleration and feeds the pure decision core
 *    (pw_orientation_logic), which applies 90° hysteresis + dwell before it
 *    proposes a rotation change;
 *  - the driver calls bsp_display_set_rotation() only when the decision commits a
 *    new angle. The BSP applies the panel MADCTL and the touch transform
 *    atomically (with rollback on failure), so touch follows automatically;
 *  - if the IMU is unavailable, app_orientation_start() reports the failure and
 *    the panel stays at its boot rotation (ROTATE_0) — a silent, non-fatal
 *    fallback.
 */
#include "app_orientation.h"

#include "bsp/display.h"
#include "bsp/imu.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pw_orientation_logic.h"

static const char *TAG = "app_orientation";

#define PW_ORIENT_POLL_MS 500 /* ~2 Hz, per the design note. */
#define PW_ORIENT_TASK_NAME "app_orientation"
#define PW_ORIENT_TASK_STACK 3072 /* Decision core + one I2C read; light. */
#define PW_ORIENT_TASK_PRIO 3     /* Below GSP/display tasks; sensor read waits. */
#define PW_ORIENT_MIN_TILT_G 0.75f
#define PW_ORIENT_DWELL_POLLS 3 /* 3 x 500 ms = 1.5 s of stable tilt before rotating. */

static TaskHandle_t s_task;
static pw_orientation_state_t s_state;
static bool s_running;

static bsp_display_rotation_t to_bsp_rotation(pw_rotation_deg_t deg)
{
    switch (deg) {
    case PW_ROTATE_90:
        return BSP_DISPLAY_ROTATE_90;
    case PW_ROTATE_180:
        return BSP_DISPLAY_ROTATE_180;
    case PW_ROTATE_270:
        return BSP_DISPLAY_ROTATE_270;
    case PW_ROTATE_0:
    default:
        return BSP_DISPLAY_ROTATE_0;
    }
}

static void orientation_task(void *arg)
{
    (void)arg;
    const pw_orientation_config_t cfg = {
        .min_tilt_g = PW_ORIENT_MIN_TILT_G,
        .dwell_polls = PW_ORIENT_DWELL_POLLS,
    };
    TickType_t last_wake = xTaskGetTickCount();
    while (s_running) {
        float ax = 0.0f;
        float ay = 0.0f;
        float az = 0.0f;
        if (bsp_imu_get_accel(&ax, &ay, &az) == ESP_OK) {
            const pw_rotation_deg_t target = pw_orientation_update(&s_state, &cfg, ax, ay, az);
            const bsp_display_rotation_t current = bsp_display_get_rotation();
            if ((int)target != (int)current) {
                const esp_err_t err = bsp_display_set_rotation(to_bsp_rotation(target));
                if (err == ESP_OK) {
                    ESP_LOGI(TAG, "upright: rotation %d -> %d", (int)current, (int)target);
                } else {
                    /* The BSP rolls back on failure; keep the panel as-is and retry
                     * on the next poll rather than latching a bad state. */
                    ESP_LOGW(TAG, "set_rotation(%d) failed (0x%x)", (int)target, err);
                }
            }
        }
        xTaskDelayUntil(&last_wake, pdMS_TO_TICKS(PW_ORIENT_POLL_MS));
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t app_orientation_start(void)
{
    if (s_running) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Seed the decision state from the panel's actual rotation so the first
     * commit is measured against reality (boot default is ROTATE_0). */
    pw_orientation_state_init(&s_state, (pw_rotation_deg_t)bsp_display_get_rotation());

    const esp_err_t init_err = bsp_imu_init();
    if (init_err != ESP_OK) {
        ESP_LOGW(TAG, "IMU unavailable (0x%x); staying at rotation %d",
                 (int)bsp_display_get_rotation(), init_err);
        return init_err;
    }
    const esp_err_t start_err = bsp_imu_start(NULL); /* NULL = BSP default config. */
    if (start_err != ESP_OK) {
        ESP_LOGW(TAG, "IMU start failed (0x%x); staying at rotation %d",
                 (int)bsp_display_get_rotation(), start_err);
        (void)bsp_imu_deinit();
        return start_err;
    }

    s_running = true;
    if (xTaskCreate(orientation_task, PW_ORIENT_TASK_NAME, PW_ORIENT_TASK_STACK, NULL,
                    PW_ORIENT_TASK_PRIO, &s_task) != pdPASS) {
        s_running = false;
        s_task = NULL;
        (void)bsp_imu_stop();
        (void)bsp_imu_deinit();
        ESP_LOGE(TAG, "orientation task create failed");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "orientation service started (~%d ms poll)", PW_ORIENT_POLL_MS);
    return ESP_OK;
}

esp_err_t app_orientation_stop(void)
{
    if (!s_running) {
        return ESP_OK;
    }
    s_running = false;
    /* The task clears s_task and self-deletes; the IMU is released here after a
     * short grace so the in-flight read finishes before the bus goes away. */
    vTaskDelay(pdMS_TO_TICKS(PW_ORIENT_POLL_MS));
    (void)bsp_imu_stop();
    (void)bsp_imu_deinit();
    ESP_LOGI(TAG, "orientation service stopped");
    return ESP_OK;
}