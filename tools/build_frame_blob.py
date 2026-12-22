#!/usr/bin/env python3
"""Pack the skyline PNG frames into one embedded blob (assets/skyline/frames.bin).

The controller animates the single "skyline" image object by submitting one
pre-encoded PNG frame per 500 ms tick through esp_gsp_set_image() (encoded
data, container sniffed, background decode — api-functions.md). The frames
live in app firmware rodata via target_add_binary_data(), so the scene needs
zero compiled animations and stays inside the default platform resource
profile (4 players / 2 MiB; the 40-APNG design needed 18.4 MB of canvas
budget vs ~11.8 MiB free PSRAM on the S31 480x480 target).

Blob layout (little-endian), committed next to the frames it packs:

    off  size  field
    0    4     magic "PWSF" (0x46535750)
    4    2     version = 1
    6    2     state_count (manifest order == pw_state_id_t order)
    8    2     variants = 2 (0 = day, 1 = night)
    10   2     frames_per_variant = 8
    12   4     reserved = 0
    16   ...   index: state_count*variants*frames entries of
               {u32 offset; u16 size; u16 pad}, absolute from blob start
    ...  ...   payload: PNG file bytes, index order

Usage:
    python3 tools/build_frame_blob.py          # build + self-verify
    python3 tools/build_frame_blob.py --check  # verify committed blob only
"""
import io
import json
import re
import struct
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SKYLINE = ROOT / "components" / "app_ui" / "assets" / "skyline"
FRAMES = SKYLINE / "frames"
HEADER = SKYLINE / "manifest.json"
WEATHER_H = ROOT / "components" / "app_weather" / "include" / "app_weather.h"
OUT = SKYLINE / "frames.bin"

MAGIC = 0x46535750  # "PWSF" as little-endian u32
VERSION = 1
VARIANTS = ("day", "night")
W, H = 480, 480
ENTRY = struct.Struct("<IHH")  # offset, size, pad
HEADER_FMT = "<IHHHHI"
HEADER_SIZE = struct.calcsize(HEADER_FMT)


def manifest() -> dict:
    return json.loads(HEADER.read_text())["states"]


def state_order_from_manifest() -> list[str]:
    return list(manifest().keys())


def state_order_from_header() -> list[str]:
    """PW_STATE_* enumerators of app_weather.h, minus the _COUNT sentinel.

    app_weather.h documents the enumerators as manifest keys in manifest
    order; the blob index is consumed by pw_state_id_t, so a drift here
    would silently swap skylines. Refuse to build on mismatch.
    """
    text = WEATHER_H.read_text()
    body = text.split("typedef enum {", 1)[1].split("}", 1)[0]
    names = re.findall(r"PW_STATE_([A-Z0-9_]+?)(?:\s*=\s*\d+)?\s*,", body)
    return [n.lower() for n in names if n != "COUNT"]


def frame_paths(state: str, day: str, count: int) -> list[Path]:
    frame_dir = FRAMES / f"{state}_{day}"
    paths = [frame_dir / f"f{i:02d}.png" for i in range(count)]
    missing = [str(p) for p in paths if not p.exists()]
    if missing:
        raise SystemExit(f"missing frames: {missing}")
    return paths


def build() -> bytes:
    states_meta = manifest()
    states = state_order_from_manifest()
    header_states = state_order_from_header()
    if states != header_states:
        raise SystemExit(
            "manifest/header state order drift:\n"
            f"  manifest: {states}\n  app_weather.h: {header_states}")

    counts = {states_meta[s]["frame_count"] for s in states}
    if len(counts) != 1:
        raise SystemExit(f"non-uniform frame counts: {counts}")
    frames = counts.pop()

    payload = bytearray()
    index: list[tuple[int, int]] = []
    payload_start = HEADER_SIZE + len(states) * len(VARIANTS) * frames * ENTRY.size
    for state in states:
        for day in VARIANTS:
            for path in frame_paths(state, day, frames):
                data = path.read_bytes()
                with Image.open(io.BytesIO(data)) as im:
                    if im.size != (W, H):
                        raise SystemExit(f"bad size {path}: {im.size}")
                index.append((payload_start + len(payload), len(data)))
                payload += data

    out = bytearray()
    out += struct.pack(HEADER_FMT, MAGIC, VERSION, len(states),
                       len(VARIANTS), frames, 0)
    for offset, size in index:
        out += ENTRY.pack(offset, size, 0)
    out += payload
    return bytes(out)


def verify(blob: bytes) -> None:
    states_meta = manifest()
    magic, version, states, variants, frames, _reserved = struct.unpack(
        HEADER_FMT, blob[:HEADER_SIZE])
    if magic != MAGIC or version != VERSION:
        raise SystemExit("bad magic/version")
    expected = (len(states_meta), len(VARIANTS),
                states_meta[state_order_from_manifest()[0]]["frame_count"])
    if (states, variants, frames) != expected:
        raise SystemExit(f"bad header geometry: got {(states, variants, frames)}, "
                         f"expected {expected}")
    for e in range(states * variants * frames):
        base = HEADER_SIZE + e * ENTRY.size
        offset, size, _pad = ENTRY.unpack(blob[base:base + ENTRY.size])
        if offset + size > len(blob):
            raise SystemExit(f"entry {e} out of bounds")
        with Image.open(io.BytesIO(blob[offset:offset + size])) as im:
            if im.size != (W, H):
                raise SystemExit(f"entry {e} bad size {im.size}")


def main() -> int:
    if "--check" in sys.argv:
        if not OUT.exists():
            print(f"missing {OUT}", file=sys.stderr)
            return 1
        blob = OUT.read_bytes()
    else:
        blob = build()
        OUT.write_bytes(blob)
    verify(blob)
    _magic, _ver, states, variants, frames, _r = struct.unpack(
        HEADER_FMT, blob[:HEADER_SIZE])
    n_entries = states * variants * frames
    payload_kib = (len(blob) - HEADER_SIZE - n_entries * ENTRY.size) / 1024
    print(f"frames.bin OK: {len(blob)} bytes, {n_entries} PNG frames, "
          f"{payload_kib:.0f} KiB payload")
    return 0


if __name__ == "__main__":
    sys.exit(main())