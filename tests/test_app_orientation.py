# SPDX-License-Identifier: Apache-2.0
"""Host-side unit tests for the app_orientation decision core.

Compiles the real, pure decision source (components/app_orientation/src/
pw_orientation_logic.c) together with the host fixture and runs it natively. The
core has no BSP/FreeRTOS/ESP-IDF dependency, so no SDK stubs are needed (unlike
the app_settings fixture). See tests/README.md for the host-test approach.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_app_orientation.py`` (no dependencies).
"""
import subprocess
import tempfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
COMPONENT_SRC = PROJECT_ROOT / "components" / "app_orientation" / "src"
FIXTURE = PROJECT_ROOT / "tests" / "host"

# The decision cases the fixture must exercise (mirrors tests/host table).
BRIEF_CASES = (
    "suggest_maps_four_upright_edges",
    "update_holds_while_flat",
    "update_commits_after_dwell",
    "update_rejects_brief_tilt",
    "update_hysteresis_blocks_shallow_change",
    "update_ignores_glitches_without_resetting_dwell",
    "update_flat_interrupt_resets_dwell",
)


def _compile_and_run(workdir: Path) -> str:
    output = workdir / "app_orientation_test"
    result = subprocess.run(
        [
            "cc",
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I" + str(COMPONENT_SRC),
            "-I" + str(FIXTURE),
            str(COMPONENT_SRC / "pw_orientation_logic.c"),
            str(FIXTURE / "pw_orientation_logic_host_test.c"),
            "-lm",
            "-o",
            str(output),
        ],
        capture_output=True,
        text=True,
        timeout=60,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run([str(output)], capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_app_orientation_host_fixture():
    with tempfile.TemporaryDirectory() as tmp:
        stdout = _compile_and_run(Path(tmp))
    for case in BRIEF_CASES:
        assert f"PASS {case}" in stdout, stdout
    assert "ALL" in stdout and "TESTS PASSED" in stdout, stdout


def test_logic_core_is_pure():
    """The decision core must stay free of device headers so it remains
    host-testable and the driver stays the only hardware boundary."""
    for name in ("pw_orientation_logic.c", "pw_orientation_logic.h"):
        source = (COMPONENT_SRC / name).read_text()
        for forbidden in ("bsp/", "freertos/", "esp_log", "esp_err", "sdkconfig", "driver/"):
            assert forbidden not in source, f"{name} must not include {forbidden!r}"


if __name__ == "__main__":
    test_app_orientation_host_fixture()
    test_logic_core_is_pure()
    print("driver OK")