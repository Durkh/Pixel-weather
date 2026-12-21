# SPDX-License-Identifier: Apache-2.0
"""Host-side unit tests for the poll scheduler (components/app_weather).

Compiles the real scheduler core (src/pw_scheduler.c) against the stub SDK
headers in tests/host/sdk.h together with a scriptable fake-ops fixture
(tests/host/app_scheduler_host_test.c) and a virtual clock, following the
workspace host-test pattern (tests/README.md). The device-only glue
(src/pw_scheduler_task.c) is ESP-IDF/FreeRTOS code and is verified through
the firmware build, not here.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_app_scheduler.py`` (no dependencies).
"""
import re
import subprocess
import tempfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
COMPONENT = PROJECT_ROOT / "components" / "app_weather"
SETTINGS_INCLUDE = PROJECT_ROOT / "components" / "app_settings" / "include"
FIXTURE = PROJECT_ROOT / "tests" / "host"

# The seven brief-mandated cases must appear in the fixture output.
BRIEF_CASES = (
    "boot_missing_city_is_needs_city",
    "invalid_code_resolving_fails_needs_city_error",
    "fetch_failure_stale_cache_intact",
    "timer_fires_once_per_20_min",
    "backoff_sequence_capped",
    "boot_missing_wifi_is_needs_wifi",
    "is_day_uses_location_offset_not_utc",
)


def _compile_and_run(workdir: Path) -> str:
    for name in ("esp_err.h",):
        header = workdir / name
        header.write_text('#include "sdk.h"\n', encoding="utf-8")
    output = workdir / "app_scheduler_test"
    result = subprocess.run(
        [
            "cc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I" + str(workdir),
            "-I" + str(FIXTURE),
            "-I" + str(COMPONENT / "include"),
            "-I" + str(SETTINGS_INCLUDE),
            str(COMPONENT / "src" / "pw_scheduler.c"),
            str(FIXTURE / "app_scheduler_host_test.c"),
            "-o",
            str(output),
        ],
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run(
        [str(output)], capture_output=True, text=True, timeout=60
    )
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_app_scheduler_host_fixture():
    with tempfile.TemporaryDirectory() as tmp:
        stdout = _compile_and_run(Path(tmp))
    for case in BRIEF_CASES:
        assert f"PASS {case}" in stdout, stdout
    assert "ALL" in stdout and "TESTS PASSED" in stdout, stdout


def test_scheduler_public_interface():
    """The state enum and the Task 7 accessors are pinned here so the UI
    binding surface cannot drift silently."""
    header = (COMPONENT / "include" / "app_scheduler.h").read_text(encoding="utf-8")
    for state in ("IDLE", "NEEDS_WIFI", "NEEDS_CITY", "RESOLVING", "POLLING", "STALE"):
        assert re.search(rf"PW_SCHED_{state}\b", header), state
    for symbol in (
        "pw_scheduler_get_state",
        "pw_scheduler_has_error",
        "pw_scheduler_is_stale",
        "pw_scheduler_get_snapshot",
        "pw_scheduler_get_location",
        "pw_scheduler_get_is_day",
        "pw_scheduler_city_name_get",
        "pw_scheduler_set_city_code",
        "pw_scheduler_retry_delay_ms",
        # Review-fix surface (I1/I2): the queued, thread-safe glue entry
        # points Task 7 compiles against.
        "pw_scheduler_task_retry",
        "pw_scheduler_task_set_city_code",
    ):
        assert symbol in header, symbol
    # I3: the instance owns the cycle scratch buffers.
    assert "scratch_snap" in header and "scratch_loc" in header
    # I2: the accessor threading contract is documented in the header.
    assert "notify-callback context" in header
    # Timing contract constants.
    assert "PW_SCHED_POLL_INTERVAL_MS" in header
    assert "PW_SCHED_BACKOFF_START_MS" in header
    assert "PW_SCHED_BACKOFF_MAX_MS" in header


def test_glue_routes_external_actions_through_queue():
    """I1/I2 (glue seam, source-pinned): the device glue carries external
    actions as queued events executed by the worker task — EVENT_RETRY
    resumes the machine after a settings change (dispatching the same
    pw_scheduler_on_timer the timer fires) and EVENT_SET_CITY carries the
    city code from any caller task to the single owner. The glue is
    FreeRTOS-only code (not host-compilable), so its wiring is pinned here."""
    source = (COMPONENT / "src" / "pw_scheduler_task.c").read_text(encoding="utf-8")
    # The event payload carries the city code for the queued set-city path.
    assert "code[PW_SCHED_CITY_CODE_MAX]" in source
    assert "EVENT_RETRY" in source and "EVENT_SET_CITY" in source
    # The queued entry points post through the queue (bounded wait), never
    # touch the core directly.
    for fn in ("pw_scheduler_task_retry", "pw_scheduler_task_set_city_code"):
        assert f"esp_err_t {fn}(" in source, fn
    assert source.count("post_event(") >= 4  # stop + retry + set_city + helper
    # The worker dispatches RETRY through the cycle evaluation and applies
    # the queued city code via the core's single-owner function.
    retry_handler = source.split("case EVENT_RETRY:", 1)
    assert len(retry_handler) == 2 and "pw_scheduler_on_timer(&s_scheduler)" in retry_handler[1]
    set_city_handler = source.split("case EVENT_SET_CITY:", 1)
    assert len(set_city_handler) == 2
    assert "pw_scheduler_set_city_code(&s_scheduler, event.code)" in set_city_handler[1]
    # The enqueue-time cheap validation rejects NULL/empty/oversized codes.
    assert "strlen(code)" in source and "length >= PW_SCHED_CITY_CODE_MAX" in source


def test_cycle_buffers_are_instance_owned():
    """I3 (stack budget): the scheduler core declares no pw_location_t /
    pw_weather_snapshot_t stack locals — the ~120 B location and ~470 B
    snapshot ride the instance-owned scratch buffers instead (the fixture's
    _Static_asserts pin the fields; projects/AGENTS.md caps task-stack
    aggregates at 128 B)."""
    source = (COMPONENT / "src" / "pw_scheduler.c").read_text(encoding="utf-8")
    offenders = re.findall(
        r"(?m)^\s+pw_(?:location_t|weather_snapshot_t)\s+\w+\s*;", source
    )
    assert offenders == [], f"large stack locals in pw_scheduler.c: {offenders}"
    # The cycle actually uses the instance scratch buffers.
    assert "sch->scratch_loc" in source and "sch->scratch_snap" in source
    # init zeroes them so nothing reads uninitialized bytes.
    assert "memset(&sch->scratch_snap" in source


def test_scheduler_sources_have_no_logging():
    """Component convention (pinned by tests/test_app_weather.py): nothing in
    app_weather logs — request URLs can carry city names. The main.c notify
    callback owns state logging."""
    for name in ("pw_scheduler.c", "pw_scheduler_task.c"):
        source = (COMPONENT / "src" / name).read_text(encoding="utf-8")
        assert "ESP_LOG" not in source, name
        assert "esp_log.h" not in source, name


if __name__ == "__main__":
    test_app_scheduler_host_fixture()
    test_scheduler_public_interface()
    test_glue_routes_external_actions_through_queue()
    test_cycle_buffers_are_instance_owned()
    test_scheduler_sources_have_no_logging()
    print("driver OK")