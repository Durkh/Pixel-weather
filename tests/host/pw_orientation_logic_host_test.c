// SPDX-License-Identifier: Apache-2.0
/* Host-side unit tests for the app_orientation decision core.
 *
 * Compiled and run by tests/test_app_orientation.py. The core
 * (components/app_orientation/src/pw_orientation_logic.c) is pure C — no BSP,
 * FreeRTOS or ESP-IDF — so no SDK stubs are needed here.
 *
 * Covered behaviour:
 *  - the four upright edges map to four distinct rotations; flat is ambiguous;
 *  - flat / z-dominant vectors hold the current rotation;
 *  - a new quadrant commits only after `dwell_polls` consecutive stable samples;
 *  - a brief tilt that reverts before the dwell never rotates the panel;
 *  - hysteresis rejects a quadrant change when the dominant axis is too shallow;
 *  - implausible magnitudes (glitch / free-fall) are ignored without resetting
 *    the dwell accumulator;
 *  - a flat interruption resets the dwell.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>

#include "pw_orientation_logic.h"

#define ASSERT_EQ_INT(expected, actual) \
    assert((expected) == (actual))

static void test_suggest_maps_four_upright_edges(void)
{
    /* The accelerometer reads +g along the axis pointing up. The four clear
     * axis-aligned "up" directions must map to four *distinct* rotations that
     * together cover {0,90,180,270}. Asserting the set (not which axis maps to
     * which angle) keeps the test valid even if the 90/270 constants are swapped
     * for a hardware calibration — the structural property is what matters. */
    int deg[4];
    deg[0] = pw_orientation_suggest_deg(0.0f, 1.0f, 0.0f);  /* sky = +y */
    deg[1] = pw_orientation_suggest_deg(0.0f, -1.0f, 0.0f); /* sky = -y */
    deg[2] = pw_orientation_suggest_deg(1.0f, 0.0f, 0.0f);  /* sky = +x */
    deg[3] = pw_orientation_suggest_deg(-1.0f, 0.0f, 0.0f); /* sky = -x */

    bool seen[4] = {false, false, false, false};
    const int valid[4] = {PW_ROTATE_0, PW_ROTATE_90, PW_ROTATE_180, PW_ROTATE_270};
    for (int i = 0; i < 4; ++i) {
        bool matched = false;
        for (int v = 0; v < 4; ++v) {
            if (deg[i] == valid[v] && !seen[v]) {
                seen[v] = true;
                matched = true;
                break;
            }
        }
        assert(matched); /* each edge -> a distinct valid rotation */
    }
    /* Flat (z-dominant) carries no in-plane up-edge: ambiguous, both faces. */
    ASSERT_EQ_INT(-1, pw_orientation_suggest_deg(0.0f, 0.0f, 1.0f));
    ASSERT_EQ_INT(-1, pw_orientation_suggest_deg(0.0f, 0.0f, -1.0f));
    ASSERT_EQ_INT(-1, pw_orientation_suggest_deg(0.3f, -0.2f, 0.93f));
}

static void test_update_holds_while_flat(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.75f, .dwell_polls = 3};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    /* A flat device on a desk: gravity is entirely along z. The rotation must
     * never move away from the boot value. */
    for (int i = 0; i < 10; ++i) {
        ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, 0.0f, 1.0f));
    }
    ASSERT_EQ_INT(PW_ROTATE_0, state.applied);
    assert(state.has_sample);
}

static void test_update_commits_after_dwell(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.5f, .dwell_polls = 3};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    /* Hold a strong upside-down portrait vector (sky = -y). The commit lands only
     * on the dwell_polls-th consecutive sample. */
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_180, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_180, state.applied);
    /* Once committed and stable, it keeps reporting the applied rotation. */
    ASSERT_EQ_INT(PW_ROTATE_180, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f));
}

static void test_update_rejects_brief_tilt(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.5f, .dwell_polls = 3};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    /* Two samples toward a new quadrant, then back: the dwell never completes, so
     * the panel never rotates. */
    pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f);
    pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f);
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, 1.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_0, state.applied);
}

static void test_update_hysteresis_blocks_shallow_change(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.75f, .dwell_polls = 1};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    /* dominant in-plane axis = 0.6 g (< min_tilt_g 0.75): a shallow tilt near a
     * boundary. Even with dwell_polls = 1 the change is rejected by hysteresis,
     * so the rotation never commits no matter how long it is held. */
    for (int i = 0; i < 10; ++i) {
        ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.6f, -0.6f, 0.53f));
    }
    ASSERT_EQ_INT(PW_ROTATE_0, state.applied);

    /* A decisive tilt (dominant 1.0 g) with the same dwell setting does commit. */
    ASSERT_EQ_INT(PW_ROTATE_180, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_180, state.applied);
}

static void test_update_ignores_glitches_without_resetting_dwell(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.5f, .dwell_polls = 3};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f)); /* dwell=1 */
    /* Free-fall / sensor glitch: implausible magnitude is ignored and must NOT
     * reset the dwell accumulator. */
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, 0.0f, 0.0f));
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f)); /* dwell=2 */
    /* If the glitch had reset the dwell, this would still be dwell=2 (no commit);
     * reaching the commit here proves the accumulator survived the glitch. */
    ASSERT_EQ_INT(PW_ROTATE_180, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f)); /* dwell=3 */
    ASSERT_EQ_INT(PW_ROTATE_180, state.applied);
}

static void test_update_flat_interrupt_resets_dwell(void)
{
    const pw_orientation_config_t cfg = {.min_tilt_g = 0.5f, .dwell_polls = 3};
    pw_orientation_state_t state;
    pw_orientation_state_init(&state, PW_ROTATE_0);

    pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f); /* dwell=1 */
    pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f); /* dwell=2 */
    /* A flat interruption resets the dwell, so the two later samples only reach
     * dwell=2 and must not commit. */
    pw_orientation_update(&state, &cfg, 0.0f, 0.0f, 1.0f);
    pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f); /* dwell=1 */
    ASSERT_EQ_INT(PW_ROTATE_0, pw_orientation_update(&state, &cfg, 0.0f, -1.0f, 0.0f)); /* dwell=2 */
    ASSERT_EQ_INT(PW_ROTATE_0, state.applied);
}

int main(void)
{
    struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {
        {"suggest_maps_four_upright_edges", test_suggest_maps_four_upright_edges},
        {"update_holds_while_flat", test_update_holds_while_flat},
        {"update_commits_after_dwell", test_update_commits_after_dwell},
        {"update_rejects_brief_tilt", test_update_rejects_brief_tilt},
        {"update_hysteresis_blocks_shallow_change", test_update_hysteresis_blocks_shallow_change},
        {"update_ignores_glitches_without_resetting_dwell",
         test_update_ignores_glitches_without_resetting_dwell},
        {"update_flat_interrupt_resets_dwell", test_update_flat_interrupt_resets_dwell},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        tests[i].fn();
        printf("PASS %s\n", tests[i].name);
    }
    printf("ALL %d TESTS PASSED\n", (int)(sizeof(tests) / sizeof(tests[0])));
    return 0;
}