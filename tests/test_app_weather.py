# SPDX-License-Identifier: Apache-2.0
"""Host-side unit tests for components/app_weather.

Compiles the real component sources (everything except pw_http.c, which the
host fixture replaces with a fake pw_http_get()) against the stub SDK headers
in tests/host/sdk.h and runs them natively against the committed Open-Meteo
captures in tests/fixtures/. Follows the workspace host-test pattern
(submodule/esp-mosaico-utils/mosaico-tools/tests/host_boot); see tests/README.md.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_app_weather.py`` (no dependencies).
"""
import re
import subprocess
import tempfile
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
COMPONENT = PROJECT_ROOT / "components" / "app_weather"
APP_SETTINGS_HEADER = PROJECT_ROOT / "components" / "app_settings" / "include" / "app_settings.h"
FIXTURE = PROJECT_ROOT / "tests" / "host"
FIXTURES_DIR = PROJECT_ROOT / "tests" / "fixtures"
GENERATOR = PROJECT_ROOT / "tools" / "gen_wmo_table.py"

# pw_http.c is deliberately excluded: the fixture supplies its own
# pw_http_get(), so no network code is compiled or linked here.
COMPONENT_SOURCES = [
    COMPONENT / "src" / name
    for name in (
        "pw_cache.c",
        "pw_forecast.c",
        "pw_geo.c",
        "pw_json.c",
        "pw_parse.c",
        "pw_state.c",
        "pw_time.c",
    )
]

# The five brief-mandated cases must appear in the fixture output.
BRIEF_CASES = (
    "forecast_valid_parses_snapshot",
    "forecast_malformed_is_error",
    "geocode_name_brazil_priority",
    "geocode_latlng_direct_no_http",
    "geocode_invalid_id_not_found",
)


def _stub_headers(workdir: Path) -> None:
    """Write the stub SDK headers replaced by tests/host/sdk.h at compile
    time. app_settings.h is stubbed with the REAL namespace macro so the
    component's storage contract stays pinned to the app_settings convention.
    """
    for name in ("esp_err.h", "nvs.h"):
        header = workdir / name
        header.parent.mkdir(parents=True, exist_ok=True)
        header.write_text('#include "sdk.h"\n')
    match = re.search(r'#define\s+PW_APP_NAMESPACE\s+("[^"]*")',
                      APP_SETTINGS_HEADER.read_text(encoding="utf-8"))
    assert match is not None, f"PW_APP_NAMESPACE not found in {APP_SETTINGS_HEADER}"
    (workdir / "app_settings.h").write_text(
        "#pragma once\n#define PW_APP_NAMESPACE " + match.group(1) + "\n", encoding="utf-8"
    )


def _compile_and_run(workdir: Path) -> str:
    _stub_headers(workdir)
    output = workdir / "app_weather_test"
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
            "-I" + str(COMPONENT / "src"),  # private headers (pw_http.h, pw_parse.h, ...)
            *map(str, COMPONENT_SOURCES),
            str(FIXTURE / "app_weather_host_test.c"),
            "-o",
            str(output),
            "-lm",
        ],
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert result.returncode == 0, result.stdout + result.stderr
    result = subprocess.run(
        [str(output), str(FIXTURES_DIR)], capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout


def test_app_weather_host_fixture():
    with tempfile.TemporaryDirectory() as tmp:
        stdout = _compile_and_run(Path(tmp))
    for case in BRIEF_CASES:
        assert f"PASS {case}" in stdout, stdout
    assert "ALL" in stdout and "TESTS PASSED" in stdout, stdout


def test_wmo_table_matches_manifest():
    """The generated wmo->state table must match the committed skyline
    manifest (the generator also verifies enum order against the public
    header, so drift fails loudly here)."""
    result = subprocess.run(
        ["python3", str(GENERATOR), "--check"], capture_output=True, text=True, timeout=30
    )
    assert result.returncode == 0, result.stdout + result.stderr


def test_component_has_no_logging():
    """Request URLs can carry city names and no secrets may reach a log
    stream; the component never logs."""
    for source in sorted((COMPONENT / "src").glob("*.c")):
        text = source.read_text(encoding="utf-8")
        assert "ESP_LOG" not in text, source
        assert "esp_log.h" not in text, source


def test_public_state_api_takes_visibility():
    """Controller ruling: the state selector signature carries visibility so
    the haze rule is expressible at the call site."""
    header = (COMPONENT / "include" / "app_weather.h").read_text(encoding="utf-8")
    assert re.search(
        r"pw_state_id_t\s+pw_weather_state_from_code\s*\(\s*int\s+wmo_code\s*,"
        r"\s*bool\s+is_day\s*,\s*float\s+visibility_m\s*\)",
        header,
    ), "pw_weather_state_from_code must take (wmo_code, is_day, visibility_m)"


if __name__ == "__main__":
    test_app_weather_host_fixture()
    test_wmo_table_matches_manifest()
    test_component_has_no_logging()
    test_public_state_api_takes_visibility()
    print("driver OK")