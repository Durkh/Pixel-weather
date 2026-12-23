// SPDX-License-Identifier: Apache-2.0
#include "pw_orientation_logic.h"

#include <math.h>

/* BMI270 axes relative to the CO5300 panel at ROTATE_0 — ASSUMPTION, verify on
 * the first board session (the simulator has no IMU, so this cannot be checked
 * headless):
 *   +y BMI270 -> panel top edge (UI up),  +x BMI270 -> panel right edge.
 * The accelerometer reads +g along the axis pointing UP (toward the sky,
 * opposite gravity); the imu_gesture example confirms face-up flat reads az>0.
 * The UI stays upright when the panel's up-edge faces the sky:
 *   sky = +y (portrait, top edge up)    ->   0
 *   sky = -y (portrait, upside down)    -> 180
 *   sky = +x (right edge up)            ->  90
 *   sky = -x (left edge up)             -> 270
 * The 90/270 pair encodes the MADCTL rotation direction. Verified on hardware
 * 2026-12-22: 180° rendered correctly but 90° showed the opposite orientation,
 * so the two constants are swapped from the original assumption; the
 * hysteresis/dwell logic below is unaffected. */
int pw_orientation_suggest_deg(float ax, float ay, float az)
{
    const float ax_abs = fabsf(ax);
    const float ay_abs = fabsf(ay);
    const float az_abs = fabsf(az);

    /* z-dominant means the device is (nearly) flat: gravity then carries no
     * in-plane up-edge information (the 180° ambiguity the design notes). Hold
     * the current rotation instead of guessing. */
    if (az_abs >= ax_abs && az_abs >= ay_abs) {
        return -1;
    }
    if (ay_abs >= ax_abs) {
        return ay >= 0.0f ? PW_ROTATE_0 : PW_ROTATE_180;
    }
    return ax >= 0.0f ? PW_ROTATE_90 : PW_ROTATE_270;
}

void pw_orientation_state_init(pw_orientation_state_t *state, pw_rotation_deg_t initial)
{
    state->applied = initial;
    state->candidate = initial;
    state->dwell = 0;
    state->has_sample = false;
}

pw_rotation_deg_t pw_orientation_update(pw_orientation_state_t *state,
                                        const pw_orientation_config_t *cfg,
                                        float ax, float ay, float az)
{
    const float mag = sqrtf(ax * ax + ay * ay + az * az);
    /* Glitch / free-fall guard: a stationary device reads ~1 g. Ignore implausible
     * samples without disturbing the dwell accumulator. */
    if (!isfinite(mag) || mag < 0.3f || mag > 3.0f) {
        return state->applied;
    }

    const int suggested = pw_orientation_suggest_deg(ax, ay, az);
    if (suggested < 0) {
        /* Flat / ambiguous: a change cannot be confirmed, and a brief flat must
         * not accumulate toward a rotation, so reset the dwell. */
        state->dwell = 0;
        state->has_sample = true;
        return state->applied;
    }

    const pw_rotation_deg_t suggested_deg = (pw_rotation_deg_t)suggested;
    const float dominant = fmaxf(fabsf(ax), fabsf(ay));

    /* Hysteresis: accept a switch to a *new* quadrant only when the device is
     * tilted decisively (dominant in-plane axis clearly above the noise floor).
     * Staying in the current quadrant is always allowed. This rejects chattering
     * near the 45° boundaries, where two axes are comparable. */
    if (suggested_deg != state->candidate && dominant < cfg->min_tilt_g) {
        state->dwell = 0;
        state->has_sample = true;
        return state->applied;
    }

    if (suggested_deg != state->candidate) {
        state->candidate = suggested_deg;
        state->dwell = 1;
    } else {
        state->dwell++;
    }
    state->has_sample = true;

    /* Dwell: commit only after the candidate has held for dwell_polls consecutive
     * polls, so a momentary tilt never rotates the panel. */
    if (state->candidate != state->applied && state->dwell >= cfg->dwell_polls) {
        state->applied = state->candidate;
        state->dwell = 0;
    }
    return state->applied;
}