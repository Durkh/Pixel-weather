# SPDX-License-Identifier: Apache-2.0
"""AI-button force-sync contract (physical button on the board's top edge).

A single click queues one scheduler cycle via
pw_scheduler_task_retry_nowait() — a zero-wait post that is safe from the
button callback's esp_timer dispatch context. A 10-minute cooldown then
blocks further force syncs: each accepted click arms the window for the
next 10 minutes, independent of the scheduled 20-minute cadence.

Pinned here (source-level, mirroring the test_wmo_condition precedent —
the physical GPIO button cannot be exercised by the simulator):
  1. force_sync_allowed() (main.c) admits the first press and blocks
     anything inside the 10-minute window, using the monotonic µs clock.
  2. The cooldown constant is 10 minutes of µs.
  3. The button callback posts retry_nowait (never the blocking
     pw_scheduler_task_retry, which would stall the shared esp_timer
     dispatch task) and arms the cooldown before the post, so a click
     whose queue send fails still consumes its window.
  4. The glue exposes pw_scheduler_task_retry_nowait() as a zero-wait
     post (app_scheduler.h/.c).

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_force_sync.py``.
"""
import re
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
MAIN_C = PROJECT_ROOT / "main" / "main.c"
GLUE_C = PROJECT_ROOT / "components" / "app_weather" / "src" / "pw_scheduler_task.c"
GLUE_H = PROJECT_ROOT / "components" / "app_weather" / "include" / "app_scheduler.h"

COOLDOWN_SIG = "static bool force_sync_allowed(int64_t last_force_us, int64_t now_us)"
BUTTON_CB_SIG = "static void force_sync_button_cb(void *button_handle, void *user_data)"
COOLDOWN_US = "10LL * 60LL * 1000LL * 1000LL"


def _fn_body(src, signature):
    """Extract a top-level function body (signature through its closing
    brace at column 0)."""
    start = src.index(signature)
    end = src.index("\n}", start)
    return src[start:end]


def test_cooldown_constant_is_ten_minutes():
    """The force-sync window must be 10 minutes expressed in µs."""
    src = MAIN_C.read_text()
    assert f"#define PW_FORCE_SYNC_COOLDOWN_US ({COOLDOWN_US})" in src


def test_cooldown_allows_first_and_blocks_window():
    """force_sync_allowed: 0 (never forced) admits; inside the window
    blocks; at/after the window admits."""
    body = _fn_body(MAIN_C.read_text(), COOLDOWN_SIG)
    assert "last_force_us == 0" in body, (
        "first press (no prior force) must always be admitted")
    assert "now_us - last_force_us >= PW_FORCE_SYNC_COOLDOWN_US" in body, (
        "a press exactly 10 minutes after the last accepted one must be "
        "admitted; anything earlier must be blocked")
    # Simulate the pure logic in Python to pin the boundary behaviour.
    cooldown_us = 10 * 60 * 1000 * 1000
    assert force_sync_allowed(0, 12345) is True
    assert force_sync_allowed(1000, 1000 + cooldown_us - 1) is False
    assert force_sync_allowed(1000, 1000 + cooldown_us) is True


def force_sync_allowed(last_force_us, now_us):
    """Mirror of the C helper for boundary checking."""
    return last_force_us == 0 or now_us - last_force_us >= 10 * 60 * 1000 * 1000


def test_button_callback_uses_nowait_and_arms_cooldown():
    """The callback must post retry_nowait (esp_timer-context safe) and
    arm the cooldown before the post, even when the queue rejects it."""
    body = _fn_body(MAIN_C.read_text(), BUTTON_CB_SIG)
    assert "pw_scheduler_task_retry_nowait()" in body, (
        "the button callback must use the zero-wait glue entry; the "
        "blocking retry would stall the esp_timer dispatch task")
    assert "pw_scheduler_task_retry(" not in body, (
        "the blocking pw_scheduler_task_retry() must not be used here")
    assert "force_sync_allowed(s_force_sync_last_us, now_us)" in body
    arm = body.index("s_force_sync_last_us = now_us")
    post = body.index("pw_scheduler_task_retry_nowait()")
    assert arm < post, (
        "the cooldown must arm before the queue post so a dropped click "
        "still consumes its window")


def test_glue_exposes_nowait_retry():
    """The glue must provide a zero-wait retry post declared in the header
    and defined with a 0 tick wait."""
    header = GLUE_H.read_text()
    assert "esp_err_t pw_scheduler_task_retry_nowait(void);" in header
    glue = GLUE_C.read_text()
    body = _fn_body(glue, "esp_err_t pw_scheduler_task_retry_nowait(void)")
    assert re.search(r"post_event\([^;]*, 0\)", body), (
        "retry_nowait must post with a zero wait (timer-context safe)")


if __name__ == "__main__":
    import sys

    failures = 0
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print(f"PASS {name}")
            except AssertionError as exc:
                failures += 1
                print(f"FAIL {name}: {exc}")
    sys.exit(1 if failures else 0)
