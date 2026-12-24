# SPDX-License-Identifier: Apache-2.0
"""Skyline blob contract tests: frames.bin variant slots vs. app mapping.

The blob (tools/build_frame_blob.py) packs, per state, variant slot 0 = day
and slot 1 = night, 8 frames each. The runtime must select slot 0 whenever
the live day flag is true (frame_copy in components/app_ui/src/
app_weather_ui.c). Round-10 shipped the swap inverted — the device showed
night art at noon — because the code and the blob disagreed and nothing
pinned the contract. These tests pin both sides:

  1. Blob geometry + per-state byte identity: slot 0 frames are the
     committed <state>_day source PNGs, slot 1 the <state>_night ones
     (catches a repack with swapped or drifted order).
  2. Palette sanity on the clear state: the day slot's sky band is bright
     and the night slot's is dark (catches swapped source directories).
  3. Source mapping: frame_copy selects slot 0 for day.

Run with pytest (``python -m pytest tests/`` from the project root) or
standalone with ``python3 tests/test_skyline_blob.py``.
"""
import re
import struct
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
BLOB = PROJECT_ROOT / "components" / "app_ui" / "assets" / "skyline" / "frames.bin"
FRAMES = PROJECT_ROOT / "components" / "app_ui" / "assets" / "skyline" / "frames"
MANIFEST = PROJECT_ROOT / "components" / "app_ui" / "assets" / "skyline" / "manifest.json"
UI_SRC = PROJECT_ROOT / "components" / "app_ui" / "src" / "app_weather_ui.c"

# Mirrors tools/build_frame_blob.py (HEADER_FMT "<IHHHHI", ENTRY "<IHH").
HEADER_FMT = "<IHHHHI"
ENTRY_FMT = "<IHH"
MAGIC = 0x46535750  # "PWSF" little-endian
HEADER_SIZE = struct.calcsize(HEADER_FMT)
ENTRY_SIZE = struct.calcsize(ENTRY_FMT)


def _blob():
    return BLOB.read_bytes()


def _header(blob):
    magic, version, states, variants, frames, reserved = struct.unpack_from(
        HEADER_FMT, blob, 0)
    return magic, version, states, variants, frames, reserved


def _frame(blob, state, variant, index):
    states, variants, frames, _ = _header(blob)[2:6]
    entry = (state * variants + variant) * frames + index
    base = HEADER_SIZE + entry * ENTRY_SIZE
    offset, size, _pad = struct.unpack_from(ENTRY_FMT, blob, base)
    return blob[offset:offset + size]


def test_blob_geometry_matches_packer():
    """Header geometry must match the packer contract (20 states, 2
    variants day-first, 8 frames) and the manifest state count."""
    import json
    blob = _blob()
    magic, version, states, variants, frames, reserved = _header(blob)
    assert magic == MAGIC, "bad magic"
    assert version == 1, "bad version"
    assert reserved == 0, "reserved must be zero"
    assert (states, variants, frames) == (20, 2, 8), (states, variants, frames)
    manifest_states = json.loads(MANIFEST.read_text())["states"]
    assert states == len(manifest_states), "blob state count != manifest"


def test_blob_slots_match_committed_source_frames():
    """Slot 0 must be the <state>_day source PNGs and slot 1 the
    <state>_night ones, byte for byte, for every state and frame."""
    import hashlib
    blob = _blob()
    states, variants, frames, _ = _header(blob)[2:6]
    checked = 0
    for state in range(states):
        # Resolve each state dir via manifest order (blob index == manifest order).
        day_src = sorted(FRAMES.joinpath(_state_dir(state, "day")).glob("f*.png"))
        night_src = sorted(FRAMES.joinpath(_state_dir(state, "night")).glob("f*.png"))
        assert len(day_src) == frames and len(night_src) == frames
        for i in range(frames):
            for variant, src in ((0, day_src[i]), (1, night_src[i])):
                assert _frame(blob, state, variant, i) == src.read_bytes(), (
                    f"state {state} slot {variant} frame {i} != {src.name}")
                checked += 1
    assert checked == states * variants * frames


def _state_dir(state, phase):
    """Map a blob state index to its source dir via manifest order."""
    import json
    manifest_states = list(json.loads(MANIFEST.read_text())["states"].keys())
    name = manifest_states[state]
    assert (FRAMES / f"{name}_{phase}").is_dir(), f"missing {name}_{phase}"
    return f"{name}_{phase}"


def test_clear_slot_palette_is_day_then_night():
    """Palette sanity on the clear state: the day slot's sky band is
    bright, the night slot's is dark. Guards against swapped source
    directories (the byte-identity test above cannot catch those)."""
    try:
        from PIL import Image
    except ImportError:  # standalone runs without Pillow skip the pixel half
        import pytest
        pytest.skip("Pillow not available")
    import io
    blob = _blob()

    def band_luma(state, variant):
        data = _frame(blob, state, variant, 0)
        im = Image.open(io.BytesIO(data)).convert("RGB")
        px = im.load()
        # Sky band only: virtual rows 28..100 => device rows 112..400;
        # sample the middle of the band, away from buildings and margins.
        total = count = 0
        for y in range(160, 320, 4):
            for x in range(0, 480, 8):
                r, g, b = px[x, y]
                total += (r * 299 + g * 587 + b * 114) // 1000
                count += 1
        return total // count

    day_l = band_luma(0, 0)   # clear, slot 0 (must be day)
    night_l = band_luma(0, 1)  # clear, slot 1 (must be night)
    assert day_l > 60, f"clear slot0 sky band too dark for day art: L={day_l}"
    assert night_l < 45, f"clear slot1 sky band too bright for night art: L={night_l}"
    assert day_l > night_l * 2, f"day sky not clearly brighter: {day_l} vs {night_l}"


def test_frame_copy_maps_day_to_slot_zero():
    """frame_copy must select variant slot 0 for day (the blob contract).
    Round-10 shipped 'day ? 1 : 0' and showed night art at noon."""
    source = UI_SRC.read_text()
    # Normalize whitespace so the assertion survives reformatting.
    normalized = re.sub(r"\s+", " ", source)
    assert "day ? 0 : 1" in normalized, (
        "frame_copy does not map day -> slot 0 (blob contract: 0 = day, "
        "1 = night per tools/build_frame_blob.py)")
    assert "day ? 1 : 0" not in normalized, (
        "frame_copy still contains the inverted day -> slot 1 mapping")


if __name__ == "__main__":
    test_blob_geometry_matches_packer()
    test_blob_slots_match_committed_source_frames()
    test_clear_slot_palette_is_day_then_night()
    test_frame_copy_maps_day_to_slot_zero()
    print("ALL SKYLINE BLOB TESTS PASSED")