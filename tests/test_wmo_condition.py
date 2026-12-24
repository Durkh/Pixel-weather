# SPDX-License-Identifier: Apache-2.0
"""WMO code-0 contract: Clear sky must render, not fall into the
absent-code fallback (round-12 guard fix).

WMO code 0 is a valid condition (Clear sky). The absent sentinel is
-1 (PW_WMO_CODE_ABSENT). The round-11/12 guards keyed on ``code <= 0``,
which swallowed code 0 into the fallback: Hourly rows for clear hours
showed a blank condition label (wmo_condition) and a cloud icon
(wmo_to_icon) instead of "Sunny"/"Clear" and the sun icon. Both
mappings now key the fallback on ``code < 0`` so 0 maps with the 1-3
clear group, mirroring the DESIGN-NOTES WMO grouping.

Pinned here (source-level, per the test_wind_gust_window precedent —
the sim seed cannot reach code 0 through the scheduler alone):
  1. wmo_condition() blanks only on code < 0 and keeps the 1-3 branch
     returning "Sunny"/"Clear".
  2. wmo_to_icon() falls back to cloud only on code < 0.
  3. wmo_to_icon()'s code <= 3 branch returns PWIC_SUN, so code 0
     lands on the sun icon (hourly AND daily rows share this mapping).

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_wmo_condition.py``.
"""
import re
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
UI_SRC = PROJECT_ROOT / "components" / "app_ui" / "src" / "app_weather_ui.c"

CONDITION_SIG = "static const char *wmo_condition(int16_t code, bool is_day)"
ICON_SIG = "static uint32_t wmo_to_icon(int16_t code)"


def _fn_body(src, signature):
    """Extract a top-level function body (signature through its closing
    brace at column 0)."""
    start = src.index(signature)
    end = src.index("\n}", start)
    return src[start:end]


def test_condition_blank_only_for_absent():
    """wmo_condition must blank only the absent sentinel (code < 0);
    code 0 is Clear sky and must map with the 1-3 group."""
    body = _fn_body(UI_SRC.read_text(), CONDITION_SIG)
    assert re.search(r"if \(code < 0\)", body), (
        "wmo_condition must key the blank fallback on code < 0 "
        "(the -1 absent sentinel), not code <= 0")
    assert not re.search(r"code <= 0", body), (
        "code <= 0 swallows valid WMO 0 (Clear sky) into the blank "
        "fallback — the round-12 Hourly blank-field bug")
    assert re.search(r"code <= 3\)\s*\{\s*return is_day \? \"Sunny\" : \"Clear\"",
                     body), (
        "the 1-3 branch must still return Sunny/Clear for code 0..3")


def test_icon_fallback_only_for_absent():
    """wmo_to_icon must fall back to cloud only for the absent sentinel;
    code 0 must not render as cloud."""
    body = _fn_body(UI_SRC.read_text(), ICON_SIG)
    assert re.search(r"if \(code < 0\)", body), (
        "wmo_to_icon must key the cloud fallback on code < 0, not code <= 0")
    assert not re.search(r"code <= 0", body), (
        "code <= 0 renders valid WMO 0 (Clear sky) as a cloud icon")


def test_icon_maps_zero_with_clear_group():
    """The code <= 3 branch must return PWIC_SUN so code 0 (Clear sky)
    lands on the sun icon, matching wmo_condition's Sunny/Clear label."""
    body = _fn_body(UI_SRC.read_text(), ICON_SIG)
    assert re.search(r"code <= 3\)\s*\{\s*return PWIC_SUN", body), (
        "codes 0-3 (clear / mainly clear) must map to PWIC_SUN")


if __name__ == "__main__":
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            fn()
            print(f"PASS {name}")
    print("all wmo-condition contract tests passed")