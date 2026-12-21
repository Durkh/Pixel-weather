# SPDX-License-Identifier: Apache-2.0
"""Host-side unit tests for components/app_settings.

Compiles the real component source against stub SDK headers and runs the
fake-NVS fixture natively, following the workspace host-test pattern
(submodule/esp-mosaico-utils/mosaico-tools/tests/host_boot). See tests/README.md
for why this approach was chosen over GSP-sim snapshot injection.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_app_settings.py`` (no dependencies).
"""
import subprocess
import tempfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
COMPONENT = PROJECT_ROOT / "components" / "app_settings"
FIXTURE = PROJECT_ROOT / "tests" / "host"

# Stub SDK headers replaced by tests/host/sdk.h at compile time. The fake
# mosaico_shared_get() mirrors the pinned esp_mosaico_app_recovery semantics.
STUB_HEADERS = [
    "esp_err.h",
    "nvs.h",
    "nvs_flash.h",
    "mosaico_shared.h",
    "mbedtls/platform_util.h",
]

# The five brief-mandated cases must appear in the fixture output.
BRIEF_CASES = (
    "city_code_missing_is_not_found",
    "city_code_garbage_returned_as_is",
    "wifi_vibe_oversized_password_is_not_found",
    "brightness_low_clamps_to_min",
    "brightness_absent_falls_back_to_80",
)


def _compile_and_run(workdir: Path) -> str:
    for name in STUB_HEADERS:
        header = workdir / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "sdk.h"\n')
    output = workdir / "app_settings_test"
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
            str(COMPONENT / "src" / "app_settings.c"),
            str(FIXTURE / "app_settings_host_test.c"),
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


def test_app_settings_host_fixture():
    with tempfile.TemporaryDirectory() as tmp:
        stdout = _compile_and_run(Path(tmp))
    for case in BRIEF_CASES:
        assert f"PASS {case}" in stdout, stdout
    assert "ALL" in stdout and "TESTS PASSED" in stdout, stdout


def test_settings_source_has_no_logging():
    """The module never logs; passwords must not reach any log stream."""
    source = (COMPONENT / "src" / "app_settings.c").read_text()
    assert "ESP_LOG" not in source
    assert "esp_log.h" not in source


if __name__ == "__main__":
    test_app_settings_host_fixture()
    test_settings_source_has_no_logging()
    print("driver OK")
