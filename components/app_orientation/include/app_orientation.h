// SPDX-License-Identifier: Apache-2.0
/* Orientation service: keeps the square CO5300 panel upright.
 *
 * See docs/superpowers/specs/2026-12-20-pixel-weather-design.md
 * ("Approved addition: auto-rotate") for the rationale. The decision core is
 * host-testable (src/pw_orientation_logic.[ch]); this header is the thin
 * device-facing surface used by the composition root (main.c).
 */
#pragma once

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start the orientation service.
 *
 * Initializes the BMI270 accelerometer and starts a ~2 Hz polling task that
 * keeps the panel upright via bsp_display_set_rotation(). The panel's boot
 * rotation (BSP_DISPLAY_ROTATE_0) is the reference; the service only rotates
 * when gravity clearly indicates a different upright edge (hysteresis + dwell).
 *
 * Call once, after the display has been initialized (bsp_display_new). If the
 * IMU is unavailable this returns an error and leaves the panel at its current
 * rotation — a silent fallback that is never fatal to the rest of the app.
 *
 * @return ESP_OK on success; ESP_ERR_INVALID_STATE if already running;
 *         otherwise the underlying IMU/display error (non-fatal).
 */
esp_err_t app_orientation_start(void);

/**
 * @brief Stop the orientation service and release the IMU.
 *
 * Safe to call when the service was never started or already stopped.
 */
esp_err_t app_orientation_stop(void);

#ifdef __cplusplus
}
#endif