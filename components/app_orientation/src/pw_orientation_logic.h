// SPDX-License-Identifier: Apache-2.0
/* Pure orientation decision core — no BSP, no FreeRTOS, no ESP-IDF.
 *
 * Compiled directly by the host test (tests/test_app_orientation.py) so the
 * hysteresis + dwell state machine is unit-testable without a board. The
 * device driver (app_orientation.c) feeds real accelerometer samples here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Panel rotation in degrees; values mirror BSP_DISPLAY_ROTATE_*.
 *
 * Kept as a plain enum so the core stays free of BSP headers. The driver maps
 * these to bsp_display_rotation_t (identical 0/90/180/270 values).
 */
typedef enum {
    PW_ROTATE_0 = 0,
    PW_ROTATE_90 = 90,
    PW_ROTATE_180 = 180,
    PW_ROTATE_270 = 270,
} pw_rotation_deg_t;

/** Tunables for the decision. */
typedef struct {
    /** Dominant in-plane axis magnitude (g) required to accept a quadrant *change*. */
    float min_tilt_g;
    /** Consecutive stable polls a candidate must hold before it is committed. */
    uint8_t dwell_polls;
} pw_orientation_config_t;

/** State carried across polls. Initialize with pw_orientation_state_init(). */
typedef struct {
    /** Rotation the panel should currently show (the committed value). */
    pw_rotation_deg_t applied;
    /** Rotation the recent samples suggest (may differ from applied until dwell). */
    pw_rotation_deg_t candidate;
    /** Consecutive polls the candidate has held. */
    uint8_t dwell;
    /** True once the first plausible gravity sample has been seen. */
    bool has_sample;
} pw_orientation_state_t;

/**
 * @brief Reset state to an initial panel rotation with no pending candidate.
 */
void pw_orientation_state_init(pw_orientation_state_t *state, pw_rotation_deg_t initial);

/**
 * @brief Gravity vector -> suggested panel rotation, without hysteresis or dwell.
 *
 * The accelerometer reads +g along the axis pointing up (toward the sky). The
 * UI stays upright when the panel's up-edge faces the sky.
 *
 * @return one of PW_ROTATE_0/90/180/270, or -1 when the vector is too flat
 *         (z-axis dominant) to infer an in-plane up-edge (180° ambiguity).
 */
int pw_orientation_suggest_deg(float ax, float ay, float az);

/**
 * @brief Feed one accelerometer sample (ax, ay, az in g) and return the rotation
 *        the panel should show now.
 *
 * Returns state->applied unchanged when the decision does not move. The driver
 * calls bsp_display_set_rotation() only when the returned value differs from the
 * rotation currently applied, so this function never touches hardware itself.
 */
pw_rotation_deg_t pw_orientation_update(pw_orientation_state_t *state,
                                        const pw_orientation_config_t *cfg,
                                        float ax, float ay, float az);

#ifdef __cplusplus
}
#endif