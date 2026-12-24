# SPDX-License-Identifier: Apache-2.0
"""Wind gust-bar window contract: the Details gust bars show +1H..+3H.

The always-visible details_wind readout carries the current sustained
wind, so the gust bars cover the next three hours: hourly[1..3] (hourly[0]
is the current hour). Scene and controller must agree — a drift either
side re-creates the round-10/11 class of silent mismatch (bars labelled
+2H but fed hourly[1], or labels back on NOW while the feed shifted).

Pinned here:
  1. Scene: the wind_gusts variant's static row labels are +1H/+2H/+3H
     in row order, and the gust bar/label set is complete.
  2. Controller: the gust loop reads hourly[i + 1].wind_gusts_kmh with
     an hourly_count > 1 guard — never hourly[i] for the bars.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_wind_gust_window.py``.
"""
import json
import re
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
SCENE = PROJECT_ROOT / "components" / "app_ui" / "ui" / "main.json"
UI_SRC = PROJECT_ROOT / "components" / "app_ui" / "src" / "app_weather_ui.c"


def _scene_objects():
    return json.loads(SCENE.read_text())["objects"]


def _gust_variant_children():
    objects = _scene_objects()
    gusts = [o for o in objects if o.get("name") == "wind_gusts"]
    assert len(gusts) == 1, "expected exactly one wind_gusts container"
    gust_id = objects.index(gusts[0])
    children = {i: o for i, o in enumerate(objects) if o.get("parent") == gust_id}
    return objects, gust_id, children


def test_gust_row_labels_are_next_three_hours():
    """Static row labels must read +1H/+2H/+3H top to bottom (the current
    hour is already on the details_wind readout, not a bar row)."""
    objects, gust_id, children = _gust_variant_children()
    labels = [o for o in children.values()
              if o.get("type") == "label" and "bind" not in o]
    labels.sort(key=lambda o: o["y"])
    assert [o["text"] for o in labels] == ["+1H", "+2H", "+3H"], (
        f"gust row labels drifted: {[o['text'] for o in labels]}")
    # The labels must sit inside the wind_gusts container (parent id ok).
    assert gust_id >= 0


def test_gust_bar_and_label_sets_complete():
    """Three dynamic bars (gust_bar_N) and three bound labels
    (gust_label_N) must exist in the variant."""
    _, gust_id, children = _gust_variant_children()
    names = [o.get("name") for o in children.values()]
    for i in range(3):
        assert f"gust_bar_{i}" in names, f"missing gust_bar_{i}"
        bound = [o for o in children.values()
                 if o.get("name") == f"gust_label_{i}"]
        assert bound and bound[0].get("bind_target") == "text", (
            f"gust_label_{i} must bind its text")


def test_controller_feeds_bars_from_hourly_offset_one():
    """The gust loop must read hourly[i + 1] (next hours) guarded by
    hourly_count > 1, and must not read hourly[i] for the bars."""
    src = UI_SRC.read_text()
    assert re.search(r"hourly\[i \+ 1\]\.wind_gusts_kmh", src), (
        "gust bars must be fed from hourly[i + 1] (+1H..+3H)")
    assert re.search(r"hourly_count > 1", src), (
        "gust loop needs the hourly_count > 1 guard before indexing i + 1")
    assert not re.search(r"hourly\[i\]\.wind_gusts_kmh", src), (
        "the bars must not read hourly[i] (the current hour) again")


if __name__ == "__main__":
    for name, fn in sorted(globals().items()):
        if name.startswith("test_") and callable(fn):
            fn()
            print(f"PASS {name}")
    print("all wind-gust-window contract tests passed")