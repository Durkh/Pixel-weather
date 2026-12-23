#!/usr/bin/env python3
"""Generate the forecast weather icons and pack them into icons.bin.

The hourly and multi-day rows show a 24x24 pixel-art icon per row, driven by
the WMO weather code of each point. The icons are the mockup's 12x12 grids
(docs/mockups/generate_mockups.py ICONS) rendered at 2 px per cell in two
accent variants, matching the mockup rows:

    sun    #FFE082   cloudy   #3F8CC9
    cloud  #DCE4F0   rain     #22D3EE
    snow   #FFFFFF   storm    #FB923C

The PNGs are packed into one embedded blob (assets/icons/icons.bin) with the
same layout as the skyline frames blob (tools/build_frame_blob.py); the
controller copies one PNG per row image bind through esp_gsp_set_image().

Blob layout (little-endian):

    off  size  field
    0    4     magic "PWIC" (0x43495750)
    4    2     version = 1
    6    2     count (icons below, fixed order)
    8    4     reserved = 0
    12   ...   index: count entries of {u32 offset; u16 size; u16 pad}
         ...   payload: PNG file bytes, index order

Icon order (fixed; the controller maps WMO codes onto it):
    0 sun    1 cloud    2 rain    3 snow    4 storm
    5 sun_alt    6 cloud_alt    7 rain_alt    8 snow_alt    9 storm_alt
    (alt variants use the row accent: sun/cloud/rain/snow/storm accents above)
    10 drop    11 wind    12 gauge   (Home metric-row icons, round-6;
     accent-only #38BDF8 glyphs, appended last to keep 0-9 stable)

Usage:
    python3 tools/build_icons.py           # generate + pack + self-verify
    python3 tools/build_icons.py --check   # verify committed blob only
"""
import io
import struct
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "components" / "app_ui" / "assets" / "icons"
OUT = ASSETS / "icons.bin"

MAGIC = 0x43495750  # "PWIC" as little-endian u32
VERSION = 1
PX = 2              # pixels per grid cell (12x12 grid -> 24x24 icon)
WHITE = (255, 255, 255, 255)
ENTRY = struct.Struct("<IHH")
HEADER_FMT = "<IHHI"
HEADER_SIZE = struct.calcsize(HEADER_FMT)

# The five mockup grids ('#' = white, 'o' = accent).
GRIDS = {
    "sun": [
        ".....##.....",
        "..#..##..#..",
        "...######...",
        "..##oooo##..",
        "...oooooo...",
        "...oooooo...",
        "..##oooo##..",
        "...######...",
        "..#..##..#..",
        ".....##.....",
        "............",
        "............",
    ],
    "cloud": [
        "............",
        "............",
        "...####.....",
        "..##oo##.#..",
        ".##oooo####.",
        "##oooooooo##",
        "##oooooooo##",
        ".##########.",
        "............",
        "............",
        "............",
        "............",
    ],
    "rain": [
        "............",
        "...####.....",
        "..##oo##.#..",
        ".##oooo####.",
        "##oooooooo##",
        ".##########.",
        "..#..#..#...",
        ".#..#..#..#.",
        "#..#..#..#..",
        "............",
        "............",
        "............",
    ],
    "snow": [
        "............",
        "...####.....",
        "..##oo##.#..",
        ".##oooo####.",
        "##oooooooo##",
        ".##########.",
        "..#.#..#.#..",
        "............",
        "..#.#..#.#..",
        "............",
        "............",
        "............",
    ],
    "storm": [
        "............",
        "...####.....",
        "..##oo##.#..",
        ".##oooo####.",
        "##oooooooo##",
        ".##########.",
        "....##......",
        "...##.......",
        "..######....",
        "....##......",
        "...##.......",
        "............",
    ],
    # Home metric-row icons (round-6): the mockup's drop/wind/gauge grids,
    # accent-only ('o' cells) so they read as colored glyphs on the metric
    # row's dark panel. Rendered at the same 2 px/cell as the forecast icons.
    "drop": [
        "............",
        "............",
        "....##......",
        "...####.....",
        "...####.....",
        "..######....",
        "..######....",
        ".########...",
        ".########...",
        "..######....",
        "............",
        "............",
    ],
    "wind": [
        "............",
        "............",
        "............",
        "########....",
        "............",
        "..######....",
        "........##..",
        "########....",
        "............",
        "...####.....",
        "............",
        "............",
    ],
    "gauge": [
        "............",
        "...####.....",
        "..#....#....",
        ".#..oo..#...",
        "#...oo...#..",
        "#...oo...#..",
        "#..oooo..#..",
        ".#..oo..#...",
        "..#....#....",
        "...####.....",
        "............",
        "............",
    ],}

# (name, accent) pairs in blob order: the five white-accent icons first,
# then the five row-accent variants used by the hourly/multi-day rows.
VARIANTS = [
    ("sun", (255, 224, 130)),     # #FFE082
    ("cloud", (220, 228, 240)),   # #DCE4F0
    ("rain", (34, 211, 238)),     # #22D3EE
    ("snow", (255, 255, 255)),    # #FFFFFF
    ("storm", (251, 146, 60)),    # #FB923C
    ("sun", (255, 157, 59)),      # #FF9D3B (row accent, mockup hourly sun)
    ("cloud", (63, 140, 201)),    # #3F8CC9 (row accent, mockup hourly cloud)
    ("rain", (34, 211, 238)),     # #22D3EE (row accent)
    ("snow", (255, 255, 255)),    # #FFFFFF
    ("storm", (251, 146, 60)),    # #FB923C
    # Home metric-row icons (round-6), accent-only glyphs in the mockup's
    # metric blue. Appended last so forecast indices 0-9 stay stable.
    ("drop", (56, 189, 248)),     # #38BDF8
    ("wind", (56, 189, 248)),     # #38BDF8
    ("gauge", (56, 189, 248)),    # #38BDF8
]


def render(grid_name: str, accent) -> bytes:
    grid = GRIDS[grid_name]
    assert len(grid) == 12 and all(len(r) == 12 for r in grid), grid_name
    img = Image.new("RGBA", (12 * PX, 12 * PX), (0, 0, 0, 0))
    px = img.load()
    for y, row in enumerate(grid):
        for x, ch in enumerate(row):
            if ch not in "#o":
                continue
            color = WHITE if ch == "#" else (*accent, 255)
            for dx in range(PX):
                for dy in range(PX):
                    px[x * PX + dx, y * PX + dy] = color
    buf = io.BytesIO()
    img.save(buf, format="PNG")
    return buf.getvalue()


def build() -> bytes:
    payload = bytearray()
    index = []
    payload_start = HEADER_SIZE + len(VARIANTS) * ENTRY.size
    for name, accent in VARIANTS:
        data = render(name, accent)
        with Image.open(io.BytesIO(data)) as im:
            assert im.size == (24, 24)
        index.append((payload_start + len(payload), len(data)))
        payload += data
    out = bytearray()
    out += struct.pack(HEADER_FMT, MAGIC, VERSION, len(VARIANTS), 0)
    for offset, size in index:
        out += ENTRY.pack(offset, size, 0)
    out += payload
    return bytes(out)


def verify(blob: bytes) -> None:
    magic, version, count, _reserved = struct.unpack(HEADER_FMT, blob[:HEADER_SIZE])
    if magic != MAGIC or version != VERSION:
        raise SystemExit("bad magic/version")
    if count != len(VARIANTS):
        raise SystemExit(f"bad count: {count}")
    for e in range(count):
        base = HEADER_SIZE + e * ENTRY.size
        offset, size, _pad = ENTRY.unpack(blob[base:base + ENTRY.size])
        if offset + size > len(blob):
            raise SystemExit(f"entry {e} out of bounds")
        with Image.open(io.BytesIO(blob[offset:offset + size])) as im:
            if im.size != (24, 24) or im.mode != "RGBA":
                raise SystemExit(f"entry {e} bad image {im.size} {im.mode}")


def main() -> int:
    if "--check" in sys.argv:
        if not OUT.exists():
            print(f"missing {OUT}", file=sys.stderr)
            return 1
        blob = OUT.read_bytes()
    else:
        ASSETS.mkdir(parents=True, exist_ok=True)
        blob = build()
        OUT.write_bytes(blob)
    verify(blob)
    print(f"icons.bin OK: {len(blob)} bytes, {len(VARIANTS)} PNG icons")
    return 0


if __name__ == "__main__":
    sys.exit(main())