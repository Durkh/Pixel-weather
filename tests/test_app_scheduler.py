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
    ):
        assert symbol in header, symbol
    # Timing contract constants.
    assert "PW_SCHED_POLL_INTERVAL_MS" in header
    assert "PW_SCHED_BACKOFF_START_MS" in header
    assert "PW_SCHED_BACKOFF_MAX_MS" in header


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
    test_scheduler_sources_have_no_logging()
    print("driver OK")