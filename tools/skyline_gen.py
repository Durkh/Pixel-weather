#!/usr/bin/env python3
"""Pixel Weather skyline asset generator (host-side, Pillow).

Renders 480x480 pixel-art city-skyline frames for every weather state x
day/night palette, assembles horizontal sprite sheets and writes a JSON
manifest consumed by the app UI scenes (Task 7) and the weather-state
selector (Task 5, ``pw_weather_state_from_code``).

Art model
---------
The scene is authored on a 120x120 virtual grid (one virtual pixel =
4x4 device pixels, chunky 16-bit pixel-art look) and upscaled with
nearest-neighbour to 480x480.

Layout (virtual rows, device = virtual * 4):

* ``0..27``   pure black — top UI / R60 safe margin (a few stars at night)
* ``28..99``  sky band — banded day/night gradient, sun/moon, clouds,
              precipitation, fog, lightning
* skyline     two silhouette layers whose roofs poke into the band;
              building bodies end at row 100
* ``100..119`` pure black — bottom UI margin (AMOLED)

Everything important stays out of the R60 rounded-corner mask: the
corners of every frame are pure black by construction.

State ids are a stable public contract: Task 5's ``pw_weather_state_from_code``
returns exactly the keys of ``manifest.json`` (without day/night suffix;
``is_day`` picks the sheet). Do not rename ids without updating Tasks 5/7.

Usage
-----
    python3 tools/skyline_gen.py            # regenerate all assets
    python3 tools/skyline_gen.py --check    # validate committed assets
    python3 tools/skyline_gen.py --preview OUT.png
        # optional contact sheet (one mid-cycle frame per state, day+night)
        # for visual inspection; not part of the committed assets
"""

from __future__ import annotations

import argparse
import json
import math
import random
import sys
from pathlib import Path

from PIL import Image, ImageDraw

# --------------------------------------------------------------------------
# Geometry constants
# --------------------------------------------------------------------------

SIZE = 480              # device frame edge, px
VIRT = 120              # virtual grid edge (1 virtual px = 4 device px)
SCALE = SIZE // VIRT    # 4

BAND_TOP = 28           # first virtual row of the sky band
BAND_BOTTOM = 100       # building baseline / last sky row (exclusive)

FRAMES = 8              # frames per sheet (full animation cycle)
SHEET_COLS = 4          # sprite-sheet grid columns
SHEET_ROWS = 2          # sprite-sheet grid rows
SHEET_W = SHEET_COLS * SIZE
SHEET_H = SHEET_ROWS * SIZE

ASSETS_DIR = Path(__file__).resolve().parent.parent / "components" / "app_ui" / "assets" / "skyline"
SHEETS_DIR = ASSETS_DIR / "sheets"
MANIFEST_PATH = ASSETS_DIR / "manifest.json"

SEED = 20261221         # fixed seed: identical skyline in every frame/state

BLACK = (0, 0, 0)

# --------------------------------------------------------------------------
# Cloud drift — exact, pop-free 8-frame loop
#
# Closure: every cloud must be back at its start position after FRAMES
# frames, i.e. FRAMES * CLOUD_STEP must be a whole number of wrap spans.
# With CLOUD_SPAN = 208 the step must be a multiple of
# CLOUD_SPAN / gcd(FRAMES, CLOUD_SPAN) = 26; 26 is the smallest such step.
#
# Pop-free wrap: the widest cloud in CLOUD_SPECS is 36 virtual px, so
#   CLOUD_MARGIN >= CLOUD_STEP + 36 - 1
# keeps every post-wrap position (x in [-CLOUD_MARGIN, CLOUD_STEP -
# CLOUD_MARGIN)) fully offscreen left, and
#   CLOUD_SPAN - CLOUD_STEP - CLOUD_MARGIN >= VIRT
# keeps every pre-wrap position fully offscreen right. check() asserts
# both inequalities plus the closure modulo, and compares a clouds-only
# render of frame FRAMES against frame 0 pixel-for-pixel.
#
# The step is uniform on purpose: a faster dark-cloud step (the previous
# 2:1 split) is incompatible with a pop-free 8-frame loop — the dark step
# would need CLOUD_SPAN >= 120 + 2*step + CLOUD_MARGIN while still
# dividing 8*step, which has no solution below ~39 px/frame light /
# ~78 px/frame dark. Uniform 26 px/frame is the slowest clean option.
# --------------------------------------------------------------------------

CLOUD_SPAN = 208        # wrap-space width in virtual px: (x0 + drift) % CLOUD_SPAN
CLOUD_MARGIN = 61       # clouds wrap this many virtual px offscreen on both sides
CLOUD_STEP = 26         # virtual px per frame; 8 x 26 == 1 x CLOUD_SPAN -> exact closure

# --------------------------------------------------------------------------
# Weather states — stable public contract (manifest keys)
#
# ``wmo`` lists the Open-Meteo WMO interpretation codes that map to the
# state. ``haze`` has no WMO code; Task 5 maps it from low-visibility +
# no-precipitation conditions. Keep ids stable: Tasks 5 and 7 consume them.
# --------------------------------------------------------------------------

STATES: list[dict] = [
    {"id": "clear",             "wmo": [0],          "desc": "Clear sky"},
    {"id": "mainly_clear",      "wmo": [1],          "desc": "Mainly clear"},
    {"id": "partly_cloudy",     "wmo": [2],          "desc": "Partly cloudy"},
    {"id": "overcast",          "wmo": [3],          "desc": "Overcast"},
    {"id": "fog",               "wmo": [45, 48],     "desc": "Fog"},
    {"id": "haze",              "wmo": [],           "desc": "Haze (mapped from low visibility)"},
    {"id": "drizzle",           "wmo": [51, 53, 55], "desc": "Drizzle"},
    {"id": "freezing_drizzle",  "wmo": [56, 57],     "desc": "Freezing drizzle"},
    {"id": "light_rain",        "wmo": [61],         "desc": "Light rain"},
    {"id": "rain",              "wmo": [63],         "desc": "Rain"},
    {"id": "heavy_rain",        "wmo": [65],         "desc": "Heavy rain"},
    {"id": "freezing_rain",     "wmo": [66, 67],     "desc": "Freezing rain"},
    {"id": "light_snow",        "wmo": [71, 77],     "desc": "Light snow / snow grains"},
    {"id": "snow",              "wmo": [73],         "desc": "Snow"},
    {"id": "heavy_snow",        "wmo": [75],         "desc": "Heavy snow"},
    {"id": "snow_showers",      "wmo": [85, 86],     "desc": "Snow showers"},
    {"id": "showers",           "wmo": [80, 81],     "desc": "Rain showers"},
    {"id": "heavy_showers",     "wmo": [82],         "desc": "Heavy rain showers"},
    {"id": "thunderstorm",      "wmo": [95],         "desc": "Thunderstorm"},
    {"id": "thunderstorm_hail", "wmo": [96, 99],     "desc": "Thunderstorm with hail"},
]

STATE_IDS = [s["id"] for s in STATES]

# --------------------------------------------------------------------------
# Palettes
# --------------------------------------------------------------------------

def _hex(bands: list[str]) -> list[tuple[int, int, int]]:
    return [tuple(int(c[i:i + 2], 16) for i in (0, 2, 4)) for c in bands]


# Banded sky gradients, top (row BAND_TOP) -> bottom (horizon). The first
# band is always pure black so the gradient grows out of the AMOLED black.
SKY_DAY = _hex([
    "000000", "1a4a8c", "2a6bb0", "3f8cc9", "5faad8", "8ac6e8", "b8e0f2", "d8f0fa",
])
SKY_NIGHT = _hex([
    "000000", "02040c", "050a1c", "08102c", "0c183c", "122250", "1a2e66", "243a78",
])

# Per-state sky overrides (day, night); falls back to SKY_DAY/SKY_NIGHT.
SKY_OVERRIDE: dict[str, tuple[list[str], list[str]]] = {
    "overcast": (
        ["000000", "1a1e24", "2c323c", "3e4652", "525c6a", "687482", "7e8a98", "96a2ae"],
        ["000000", "0c0e12", "14181e", "1c222a", "262e38", "303a46", "3c4652", "485462"],
    ),
    "fog": (
        ["000000", "20262c", "343c44", "48545e", "5e6c78", "76848f", "8e9aa4", "a6b2ba"],
        ["000000", "0e1013", "181c21", "242a31", "323a43", "424c57", "54606c", "687480"],
    ),
    "haze": (
        ["000000", "241a10", "3d2c18", "5c4222", "7d5c30", "a3784a", "c99a68", "e0b988"],
        ["000000", "0a0806", "14100a", "1e180e", "2a2214", "38301c", "4a4028", "5c5236"],
    ),
    "thunderstorm": (
        ["000000", "0a0e16", "121a26", "1a2636", "243448", "2e4258", "3a5068", "466078"],
        ["000000", "060810", "0c101a", "121a26", "1a2432", "223040", "2c3c50", "364a60"],
    ),
    "thunderstorm_hail": (
        ["000000", "0a0e16", "121a26", "1a2636", "243448", "2e4258", "3a5068", "466078"],
        ["000000", "060810", "0c101a", "121a26", "1a2432", "223040", "2c3c50", "364a60"],
    ),
    "heavy_rain": (
        ["000000", "0c1420", "16243a", "203452", "2c4668", "3a5a82", "4e74a0", "6690bc"],
        ["000000", "04060e", "080c1a", "0c1428", "121c38", "182648", "203058", "2a3c68"],
    ),
    "heavy_showers": (
        ["000000", "0c1420", "16243a", "203452", "2c4668", "3a5a82", "4e74a0", "6690bc"],
        ["000000", "04060e", "080c1a", "0c1428", "121c38", "182648", "203058", "2a3c68"],
    ),
    # muted slate for ordinary rain / drizzle / freezing precip
    "drizzle": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    "freezing_drizzle": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    "light_rain": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    "rain": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    "freezing_rain": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    "showers": (
        ["000000", "182238", "263a54", "365270", "486a8c", "5e84a6", "78a0bc", "94b8d0"],
        ["000000", "04060e", "080e1c", "0e1628", "142038", "1c2c4a", "263a5c", "32486e"],
    ),
    # cool grey-blue for snow states (slightly lifted at night: snow bounce)
    "light_snow": (
        ["000000", "1e2a38", "2e4254", "425a70", "587488", "7290a4", "8eacc0", "aac4d4"],
        ["000000", "06080e", "0c1018", "121824", "1a222e", "242e3c", "303a48", "3e4856"],
    ),
    "snow": (
        ["000000", "1e2a38", "2e4254", "425a70", "587488", "7290a4", "8eacc0", "aac4d4"],
        ["000000", "06080e", "0c1018", "121824", "1a222e", "242e3c", "303a48", "3e4856"],
    ),
    "heavy_snow": (
        ["000000", "1e2a38", "2e4254", "425a70", "587488", "7290a4", "8eacc0", "aac4d4"],
        ["000000", "06080e", "0c1018", "121824", "1a222e", "242e3c", "303a48", "3e4856"],
    ),
    "snow_showers": (
        ["000000", "1e2a38", "2e4254", "425a70", "587488", "7290a4", "8eacc0", "aac4d4"],
        ["000000", "06080e", "0c1018", "121824", "1a222e", "242e3c", "303a48", "3e4856"],
    ),
}

PAL = {
    "day": {
        "far_bld": (65, 83, 122),      # hazy blue-grey distant layer
        "near_bld": (35, 47, 77),      # dark navy near layer
        "window": (22, 30, 52),        # unlit window holes
        "window_lit": (111, 134, 184), # rare reflective panes
        "antenna": (28, 38, 62),
        "beacon": (200, 60, 60),
        "cloud": (238, 244, 248),
        "cloud_shadow": (176, 196, 214),
        "storm_cloud": (58, 70, 90),
        "storm_cloud_dark": (40, 50, 68),
        "rain": (159, 212, 255),
        "rain_dim": (110, 160, 210),
        "snow": (255, 255, 255),
        "snow_dim": (206, 228, 244),
        "ice": (190, 226, 255),
        "fog": (206, 216, 222),
        "haze_tint": (224, 185, 136),
        "sun_core": (255, 224, 130),
        "sun_edge": (255, 157, 59),
        "moon": (244, 241, 222),
        "moon_crater": (206, 202, 182),
        "star": (230, 236, 248),
        "bolt": (255, 255, 240),
        "flash": (214, 228, 248),
    },
    "night": {
        "far_bld": (19, 28, 48),
        "near_bld": (10, 15, 28),
        "window": (17, 24, 40),
        "window_lit": (255, 215, 94),
        "window_lit2": (255, 179, 71),
        "window_tv": (159, 212, 255),
        "antenna": (14, 20, 36),
        "beacon": (255, 80, 80),
        "cloud": (52, 62, 88),
        "cloud_shadow": (36, 44, 66),
        "storm_cloud": (30, 38, 54),
        "storm_cloud_dark": (20, 26, 40),
        "rain": (120, 170, 226),
        "rain_dim": (84, 124, 176),
        "snow": (226, 236, 248),
        "snow_dim": (170, 190, 214),
        "ice": (150, 200, 246),
        "fog": (96, 108, 124),
        "haze_tint": (92, 82, 54),
        "sun_core": (255, 224, 130),
        "sun_edge": (255, 157, 59),
        "moon": (244, 241, 222),
        "moon_crater": (206, 202, 182),
        "star": (230, 236, 248),
        "bolt": (255, 255, 240),
        "flash": (150, 170, 210),
    },
}

# --------------------------------------------------------------------------
# Static skyline geometry (generated once, identical in every frame)
# --------------------------------------------------------------------------

class Building:
    __slots__ = ("layer", "x", "w", "roof", "antenna", "tank", "windows")

    def __init__(self, layer, x, w, roof, antenna, tank, windows):
        self.layer = layer      # 0 = far, 1 = near
        self.x = x
        self.w = w
        self.roof = roof         # virtual row of the roof line
        self.antenna = antenna   # antenna height in virtual px, 0 = none
        self.tank = tank         # rooftop water tank, bool
        self.windows = windows   # list[(wx, wy, kind)] kind: 0 dark, 1 lit, 2 lit2, 3 tv


def _gen_windows(rng: random.Random, x: int, w: int, roof: int, near: bool) -> list:
    wins = []
    if not near:
        return wins
    step_x, step_y = 4, 5
    margin = 2
    for wy in range(roof + 3, BAND_BOTTOM - 3, step_y):
        for wx in range(x + margin, x + w - margin - 1, step_x):
            r = rng.random()
            if r < 0.62:
                kind = 0 if r < 0.30 else (1 if r < 0.50 else (2 if r < 0.58 else 3))
                wins.append((wx, wy, kind))
    return wins


def _gen_city() -> list[Building]:
    rng = random.Random(SEED)
    buildings: list[Building] = []
    # Far layer: dense, low, hazy.
    x = -2
    while x < VIRT + 2:
        w = rng.randint(7, 14)
        roof = rng.randint(70, 84)
        buildings.append(Building(0, x, w, roof, 0, False, []))
        x += w + rng.randint(0, 2)
    # Near layer: fewer, taller, with windows/antennas/tanks.
    x = -3
    while x < VIRT + 3:
        w = rng.randint(9, 16)
        roof = rng.randint(58, 82)
        antenna = rng.choice([0, 0, 0, 4, 6, 8])
        tank = rng.random() < 0.3
        wins = _gen_windows(rng, x, w, roof, True)
        buildings.append(Building(1, x, w, roof, antenna, tank, wins))
        x += w + rng.randint(1, 3)
    return buildings


CITY = _gen_city()

# --------------------------------------------------------------------------
# Drawing helpers (all on the 120x120 virtual canvas)
# --------------------------------------------------------------------------

def draw_sky(img: ImageDraw.ImageDraw, state_id: str, night: bool) -> None:
    if state_id in SKY_OVERRIDE:
        day_b, night_b = SKY_OVERRIDE[state_id]
        bands = _hex(day_b if not night else night_b)
    else:
        bands = SKY_NIGHT if night else SKY_DAY
    n = len(bands)
    band_h = (BAND_BOTTOM - BAND_TOP) / n
    for i, color in enumerate(bands):
        y0 = BAND_TOP + int(i * band_h)
        y1 = BAND_TOP + int((i + 1) * band_h)
        img.rectangle([0, y0, VIRT, y1 - 1], fill=color)


def draw_stars(img: ImageDraw.ImageDraw, frame: int, pal: dict) -> None:
    rng = random.Random(SEED + 7)
    for i in range(46):
        x = rng.randint(1, VIRT - 2)
        y = rng.randint(2, BAND_BOTTOM - 2)
        if BAND_TOP <= y < BAND_TOP + 10:
            continue  # keep the gradient's top rows clean
        tw = (i + frame) % 5
        if tw == 0:
            continue  # twinkle: some stars blink off each frame
        bright = pal["star"] if tw != 1 else (150, 158, 176)
        img.point((x, y), fill=bright)
        if i % 9 == 0 and tw in (2, 3):
            img.point((x + 1, y), fill=(120, 128, 148))
            img.point((x - 1, y), fill=(120, 128, 148))


def draw_sun(img: ImageDraw.ImageDraw, cx: int, cy: int, r: int, pal: dict, dim: bool = False) -> None:
    core = pal["sun_core"] if not dim else (214, 178, 110)
    edge = pal["sun_edge"] if not dim else (178, 122, 62)
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            d = math.hypot(dx, dy)
            if d <= r - 1.2:
                img.point((cx + dx, cy + dy), fill=core)
            elif d <= r + 0.4:
                img.point((cx + dx, cy + dy), fill=edge)
    # rays
    for dx, dy in ((r + 2, 0), (-r - 2, 0), (0, r + 2), (0, -r - 2),
                   (r + 1, r + 1), (-(r + 1), r + 1), (r + 1, -(r + 1)), (-(r + 1), -(r + 1))):
        img.point((cx + dx, cy + dy), fill=edge)


def draw_moon(img: ImageDraw.ImageDraw, cx: int, cy: int, r: int, pal: dict) -> None:
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            if math.hypot(dx, dy) <= r:
                img.point((cx + dx, cy + dy), fill=pal["moon"])
    # craters + a bite out of the lower-left for character
    for dx, dy in ((1, -2), (-2, 1), (2, 2)):
        img.point((cx + dx, cy + dy), fill=pal["moon_crater"])
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            if math.hypot(dx + r - 1, dy - r + 1) <= r * 0.72:
                img.point((cx + dx, cy + dy), fill=BLACK)


def draw_cloud(img: ImageDraw.ImageDraw, x: int, y: int, w: int, pal: dict,
               dark: bool = False) -> None:
    body = pal["storm_cloud_dark"] if dark else pal["cloud"]
    shade = pal["storm_cloud"] if dark else pal["cloud_shadow"]
    h = max(3, w // 4)
    # lumpy top
    bumps = [(0, h - 1, w, 2), (1, h - 3, w - 2, 2)]
    for bx, by, bw, bh in bumps:
        img.rectangle([x + bx, y + by, x + bx + bw - 1, y + by + bh - 1], fill=body)
    lobes = max(2, w // 5)
    for i in range(lobes):
        lx = x + 1 + int(i * (w - 3) / max(1, lobes - 1)) if lobes > 1 else x + w // 2
        lr = 1 + (i % 2)
        img.ellipse([lx - lr, y - lr - 1, lx + lr, y + lr + 1], fill=body)
    img.rectangle([x, y + h - 1, x + w - 1, y + h], fill=shade)


def draw_clouds(img: ImageDraw.ImageDraw, frame: int, pal: dict,
                clouds: list[tuple[int, int, int, bool]], speed: int = 1) -> None:
    for (x0, y, w, dark) in clouds:
        x = int((x0 + frame * speed * CLOUD_STEP) % CLOUD_SPAN) - CLOUD_MARGIN
        draw_cloud(img, x, y, w, pal, dark)


def draw_skyline(img: ImageDraw.ImageDraw, pal: dict, night: bool, frame: int = 0) -> None:
    for b in CITY:
        if b.layer != 0:
            continue
        color = pal["far_bld"]
        img.rectangle([b.x, b.roof, b.x + b.w - 1, BAND_BOTTOM - 1], fill=color)
    for b in CITY:
        if b.layer != 1:
            continue
        color = pal["near_bld"]
        img.rectangle([b.x, b.roof, b.x + b.w - 1, BAND_BOTTOM - 1], fill=color)
        if b.antenna:
            ax = b.x + b.w // 2
            img.rectangle([ax, b.roof - b.antenna, ax, b.roof - 1], fill=pal["antenna"])
            # aircraft-warning beacon blinks with period 2 (every frame flips)
            if (b.roof + ax) % 3 == 0:
                beacon = pal["beacon"] if ((ax + frame * 2) % 4 < 2) else pal["antenna"]
                img.point((ax, b.roof - b.antenna), fill=beacon)
        if b.tank:
            tx = b.x + 2
            img.rectangle([tx, b.roof - 3, tx + 3, b.roof - 1], fill=color)
            img.rectangle([tx, b.roof - 3, tx + 3, b.roof - 3], fill=pal["antenna"])
        for (wx, wy, kind) in b.windows:
            if not night:
                # day: mostly dark holes, a few reflective panes
                fill = pal["window_lit"] if kind == 3 else pal["window"]
            else:
                fill = {0: pal["window"], 1: pal["window_lit"],
                        2: pal["window_lit2"], 3: pal["window_tv"]}[kind]
            img.rectangle([wx, wy, wx + 1, wy + 1], fill=fill)


def draw_rain(img: ImageDraw.ImageDraw, frame: int, pal: dict, count: int,
              heavy: bool = False, slant: int = 1) -> None:
    rng = random.Random(SEED + 11)
    band_h = BAND_BOTTOM - BAND_TOP
    color = pal["rain"] if not heavy else pal["rain"]
    dim = pal["rain_dim"]
    length = 4 if heavy else 3
    # 5/8 of the band per frame: 8 frames cover exactly one band -> seamless loop
    step = band_h * 5 // FRAMES
    for i in range(count):
        x0 = rng.randint(1, VIRT - 2)
        phase = rng.random()
        y = int((phase * band_h + frame * step) % band_h) + BAND_TOP
        x = x0
        for k in range(length):
            yy = y + k
            if yy >= BAND_BOTTOM:
                break
            xx = x - k * slant
            if 0 <= xx < VIRT:
                img.point((xx, yy), fill=color if k == 0 else dim)
        if heavy and i % 4 == 0:
            # splash glints on the skyline
            img.point((x0, BAND_BOTTOM - 2), fill=dim)


def draw_drizzle(img: ImageDraw.ImageDraw, frame: int, pal: dict, count: int) -> None:
    rng = random.Random(SEED + 13)
    band_h = BAND_BOTTOM - BAND_TOP
    step = band_h * 3 // FRAMES  # 3/8 per frame -> seamless 8-frame loop
    for i in range(count):
        x0 = rng.randint(1, VIRT - 2)
        phase = rng.random()
        y = int((phase * band_h + frame * step) % band_h) + BAND_TOP
        img.point((x0, y), fill=pal["rain"])
        img.point((x0, y + 1), fill=pal["rain_dim"])


def draw_snow(img: ImageDraw.ImageDraw, frame: int, pal: dict, count: int,
              big: bool = False) -> None:
    rng = random.Random(SEED + 17)
    band_h = BAND_BOTTOM - BAND_TOP
    step = band_h // FRAMES  # exactly 1/8 of the band per frame -> seamless loop
    for i in range(count):
        x0 = rng.randint(1, VIRT - 2)
        phase = rng.random()
        y = int((phase * band_h + frame * step) % band_h) + BAND_TOP
        sway = int(2.2 * math.sin(2 * math.pi * (frame / FRAMES + phase)))
        x = min(VIRT - 2, max(1, x0 + sway))
        color = pal["snow"] if i % 3 else pal["snow_dim"]
        img.point((x, y), fill=color)
        if big:
            img.point((x - 1, y), fill=color)
            img.point((x + 1, y), fill=color)
            img.point((x, y - 1), fill=color)
            img.point((x, y + 1), fill=color)


def draw_hail(img: ImageDraw.ImageDraw, frame: int, pal: dict, count: int) -> None:
    rng = random.Random(SEED + 19)
    band_h = BAND_BOTTOM - BAND_TOP
    step = band_h * 5 // FRAMES  # matches rain speed -> seamless 8-frame loop
    for i in range(count):
        x0 = rng.randint(1, VIRT - 2)
        phase = rng.random()
        y = int((phase * band_h + frame * step) % band_h) + BAND_TOP
        img.point((x0, y), fill=pal["ice"])
        img.point((x0, y + 1), fill=pal["snow_dim"])


def draw_fog(img: ImageDraw.ImageDraw, frame: int, pal: dict, tint: tuple | None = None) -> None:
    color = pal["fog"]
    band_h = BAND_BOTTOM - BAND_TOP
    rows = [BAND_TOP + int(band_h * f) for f in (0.30, 0.48, 0.66, 0.84)]
    for i, y in enumerate(rows):
        drift = int(6 * math.sin(2 * math.pi * (frame / FRAMES + i * 0.25)))
        seg_w = 26 + (i % 2) * 10
        for sx in range(-10, VIRT + 10, seg_w + 6):
            x0 = sx + drift + (i % 2) * 9
            x1 = min(VIRT - 1, x0 + seg_w)
            x0 = max(0, x0)
            if x1 > x0:
                img.rectangle([x0, y, x1, y + 1], fill=color)
                if x1 - 3 >= x0 + 3:
                    img.rectangle([x0 + 3, y + 2, x1 - 3, y + 2], fill=tint or color)


def draw_lightning(img: ImageDraw.ImageDraw, frame: int, pal: dict) -> None:
    """Flash on frames 3-4 of the cycle; bolt on frame 3 only."""
    if frame not in (3, 4):
        return
    flash = pal["flash"] if frame == 3 else tuple(c // 2 for c in pal["flash"])
    # wash the sky band lightly
    for y in range(BAND_TOP, BAND_BOTTOM):
        for x in range(0, VIRT, 2):
            if (x + y + frame) % 3 == 0:
                img.point((x, y), fill=flash)
    if frame != 3:
        return
    # zig-zag bolt from the cloud deck to the skyline
    rng = random.Random(SEED + 23)
    x = rng.randint(30, 90)
    y = BAND_TOP + 8
    while y < 74:
        img.point((x, y), fill=pal["bolt"])
        img.point((x + 1, y), fill=pal["bolt"])
        y += rng.randint(2, 4)
        x += rng.choice([-3, -2, -1, 1, 2, 3])
        x = max(4, min(VIRT - 5, x))
    # branch
    bx, by = x, 60
    for _ in range(4):
        img.point((bx, by), fill=pal["bolt"])
        bx += 2
        by += 2


# --------------------------------------------------------------------------
# Per-state composition
# --------------------------------------------------------------------------

# state -> cloud specs keyed by palette
# cloud spec: list of (x0, y, width, dark?) — x0 is the wrap-space origin
CLOUD_SPECS: dict[str, dict] = {
    "mainly_clear": {
        "day": [(72, 40, 10, False)],
        "night": [(72, 40, 10, True)],
    },
    "partly_cloudy": {
        "day": [(10, 36, 16, False), (62, 46, 12, False)],
        "night": [(10, 36, 16, True), (62, 46, 12, True)],
    },
    "overcast": {
        "day": [(0, 32, 26, False), (30, 30, 30, False), (66, 33, 26, False),
                (14, 42, 22, False), (78, 44, 24, False)],
        "night": [(0, 32, 26, True), (30, 30, 30, True), (66, 33, 26, True),
                  (14, 42, 22, True), (78, 44, 24, True)],
    },
    "drizzle": {
        "day": [(6, 34, 24, False), (58, 38, 26, False)],
        "night": [(6, 34, 24, True), (58, 38, 26, True)],
    },
    "freezing_drizzle": {
        "day": [(6, 34, 24, False), (58, 38, 26, False)],
        "night": [(6, 34, 24, True), (58, 38, 26, True)],
    },
    "light_rain": {
        "day": [(4, 32, 28, False), (56, 36, 28, False)],
        "night": [(4, 32, 28, True), (56, 36, 28, True)],
    },
    "rain": {
        "day": [(2, 32, 30, False), (54, 34, 32, False)],
        "night": [(2, 32, 30, True), (54, 34, 32, True)],
    },
    "heavy_rain": {
        "day": [(0, 30, 34, True), (44, 32, 36, True), (86, 30, 30, True)],
        "night": [(0, 30, 34, True), (44, 32, 36, True), (86, 30, 30, True)],
    },
    "freezing_rain": {
        "day": [(0, 30, 34, False), (44, 32, 36, False), (86, 30, 30, False)],
        "night": [(0, 30, 34, True), (44, 32, 36, True), (86, 30, 30, True)],
    },
    "showers": {
        "day": [(8, 34, 24, False), (52, 32, 28, False), (92, 38, 20, False)],
        "night": [(8, 34, 24, True), (52, 32, 28, True), (92, 38, 20, True)],
    },
    "heavy_showers": {
        "day": [(4, 32, 28, True), (50, 30, 32, True), (90, 34, 26, True)],
        "night": [(4, 32, 28, True), (50, 30, 32, True), (90, 34, 26, True)],
    },
    "snow_showers": {
        "day": [(8, 34, 24, False), (52, 32, 28, False), (92, 38, 20, False)],
        "night": [(8, 34, 24, True), (52, 32, 28, True), (92, 38, 20, True)],
    },
    "thunderstorm": {
        "day": [(0, 30, 32, True), (40, 28, 36, True), (84, 30, 32, True)],
        "night": [(0, 30, 32, True), (40, 28, 36, True), (84, 30, 32, True)],
    },
    "thunderstorm_hail": {
        "day": [(0, 30, 32, True), (40, 28, 36, True), (84, 30, 32, True)],
        "night": [(0, 30, 32, True), (40, 28, 36, True), (84, 30, 32, True)],
    },
}

# precipitation intensity per state
PRECIP: dict[str, dict] = {
    "drizzle":           {"kind": "drizzle", "count": 40},
    "freezing_drizzle":  {"kind": "drizzle_ice", "count": 36},
    "light_rain":        {"kind": "rain", "count": 34},
    "rain":              {"kind": "rain", "count": 64},
    "heavy_rain":        {"kind": "rain_heavy", "count": 110},
    "freezing_rain":     {"kind": "rain_ice", "count": 70},
    "light_snow":        {"kind": "snow", "count": 30},
    "snow":              {"kind": "snow", "count": 64, "big": True},
    "heavy_snow":        {"kind": "snow", "count": 110, "big": True},
    "snow_showers":      {"kind": "snow", "count": 40, "big": True},
    "showers":           {"kind": "rain", "count": 52},
    "heavy_showers":     {"kind": "rain_heavy", "count": 92},
    "thunderstorm":      {"kind": "rain_heavy", "count": 84},
    "thunderstorm_hail": {"kind": "hail_rain", "count": 70},
}

SUN_STATES = {"clear", "mainly_clear", "partly_cloudy", "haze"}

# States whose cloud deck is always storm-dark regardless of palette.
STORM_STATES = {"heavy_rain", "heavy_showers", "thunderstorm",
                "thunderstorm_hail", "freezing_rain"}


def clouds_for(state_id: str, night: bool) -> list[tuple[int, int, int, bool]]:
    """Cloud specs for a state/palette; storm states force every cloud dark.

    Single source of truth for both ``render_frame`` and the loop-closure
    check, so the two can never drift apart.
    """
    spec = CLOUD_SPECS.get(state_id)
    if not spec:
        return []
    clouds = spec["night" if night else "day"]
    if state_id in STORM_STATES:
        clouds = [(x, y, w, True) for (x, y, w, _d) in clouds]
    return clouds


def render_clouds_only(state_id: str, frame: int, night: bool) -> Image.Image:
    """Virtual canvas with just sky + drifting clouds.

    Used by :func:`check` to prove the cloud wrap closes exactly over the
    frame cycle without other animated elements interfering.
    """
    pal = PAL["night" if night else "day"]
    virt = Image.new("RGB", (VIRT, VIRT), BLACK)
    d = ImageDraw.Draw(virt)
    draw_sky(d, state_id, night)
    clouds = clouds_for(state_id, night)
    if clouds:
        draw_clouds(d, frame, pal, clouds)
    return virt


def render_frame(state_id: str, frame: int, night: bool) -> Image.Image:
    """Render one 480x480 frame as an RGB image."""
    pal = PAL["night" if night else "day"]
    virt = Image.new("RGB", (VIRT, VIRT), BLACK)
    d = ImageDraw.Draw(virt)

    draw_sky(d, state_id, night)

    if night and state_id in ("clear", "mainly_clear", "partly_cloudy", "haze"):
        draw_stars(d, frame, pal)

    # sun / moon
    if state_id in SUN_STATES:
        if night:
            if state_id != "haze":
                draw_moon(d, 88, 42, 7, pal)
        else:
            dim = state_id == "haze"
            draw_sun(d, 88 if not dim else 84, 44 if not dim else 48, 8, pal, dim=dim)

    # clouds
    clouds = clouds_for(state_id, night)
    if clouds:
        draw_clouds(d, frame, pal, clouds)

    # haze bands sit in the sky, behind precipitation and the skyline
    if state_id == "haze":
        draw_fog(d, frame, pal, tint=pal["haze_tint"])

    # lightning behind precipitation reads better over the wash
    if state_id in ("thunderstorm", "thunderstorm_hail"):
        draw_lightning(d, frame, pal)

    # precipitation
    p = PRECIP.get(state_id)
    if p:
        kind = p["kind"]
        if kind == "drizzle":
            draw_drizzle(d, frame, pal, p["count"])
        elif kind == "drizzle_ice":
            draw_drizzle(d, frame, pal, p["count"])
            for i in range(0, p["count"], 6):
                d.point((random.Random(SEED + i).randint(1, VIRT - 2),
                         BAND_TOP + (i * 7) % (BAND_BOTTOM - BAND_TOP)), fill=pal["ice"])
        elif kind == "rain":
            draw_rain(d, frame, pal, p["count"])
        elif kind == "rain_heavy":
            draw_rain(d, frame, pal, p["count"], heavy=True)
        elif kind == "rain_ice":
            draw_rain(d, frame, pal, p["count"])
            draw_drizzle(d, frame, pal, 20)
            # ice glints twinkling in the rain (fixed positions, blink by frame)
            rng_ice = random.Random(SEED + 29)
            glints = [(rng_ice.randint(1, VIRT - 2),
                       rng_ice.randint(BAND_TOP + 1, BAND_BOTTOM - 3))
                      for _ in range(18)]
            for gi, (ix, iy) in enumerate(glints):
                if (gi + frame) % 3 == 0:
                    d.point((ix, iy), fill=pal["ice"])
        elif kind == "snow":
            draw_snow(d, frame, pal, p["count"], big=p.get("big", False))
        elif kind == "hail_rain":
            draw_rain(d, frame, pal, p["count"], heavy=True)
            draw_hail(d, frame, pal, 26)

    draw_skyline(d, pal, night, frame)

    # dense fog rolls in front of the city so the skyline shows through it
    if state_id == "fog":
        draw_fog(d, frame, pal)

    return virt.resize((SIZE, SIZE), Image.NEAREST)


# --------------------------------------------------------------------------
# Generation
# --------------------------------------------------------------------------

def generate(verbose: bool = True) -> None:
    SHEETS_DIR.mkdir(parents=True, exist_ok=True)
    manifest = {
        "version": 1,
        "frame_size": [SIZE, SIZE],
        "sheet_layout": {
            "columns": SHEET_COLS,
            "rows": SHEET_ROWS,
            "frame_size": [SIZE, SIZE],
            "order": "row-major: frame i at (i % cols, i // cols)",
        },
        "frames_per_state": FRAMES,
        "states": {},
    }
    for state in STATES:
        sid = state["id"]
        entry = {
            "frame_count": FRAMES,
            "description": state["desc"],
            "wmo_codes": state["wmo"],
        }
        for night, tag in ((False, "day"), (True, "night")):
            sheet = Image.new("RGB", (SHEET_W, SHEET_H), BLACK)
            for f in range(FRAMES):
                frame = render_frame(sid, f, night)
                sheet.paste(frame, ((f % SHEET_COLS) * SIZE, (f // SHEET_COLS) * SIZE))
            path = SHEETS_DIR / f"{sid}_{tag}.png"
            sheet.save(path, optimize=True)
            entry[f"sheet_{tag}"] = f"sheets/{sid}_{tag}.png"
        manifest["states"][sid] = entry
        if verbose:
            print(f"  {sid}: {FRAMES} frames x day/night")
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n")
    if verbose:
        print(f"wrote {MANIFEST_PATH.relative_to(ASSETS_DIR.parent.parent.parent)}")


# --------------------------------------------------------------------------
# Validation
# --------------------------------------------------------------------------

def check() -> int:
    errors: list[str] = []

    if not MANIFEST_PATH.exists():
        print(f"FAIL: missing manifest {MANIFEST_PATH}")
        return 1
    try:
        manifest = json.loads(MANIFEST_PATH.read_text())
    except json.JSONDecodeError as exc:
        print(f"FAIL: manifest does not parse: {exc}")
        return 1

    # Manifest shape
    if manifest.get("version") != 1:
        errors.append("manifest version != 1")
    if manifest.get("frame_size") != [SIZE, SIZE]:
        errors.append(f"manifest frame_size != [{SIZE}, {SIZE}]")
    layout = manifest.get("sheet_layout", {})
    cols, rows = layout.get("columns"), layout.get("rows")
    if (cols, rows) != (SHEET_COLS, SHEET_ROWS):
        errors.append(f"sheet_layout != {SHEET_COLS}x{SHEET_ROWS}")
    states = manifest.get("states", {})
    if set(states) != set(STATE_IDS):
        errors.append(f"state ids mismatch: missing={set(STATE_IDS) - set(states)} "
                      f"extra={set(states) - set(STATE_IDS)}")

    for sid in STATE_IDS:
        entry = states.get(sid)
        if not entry:
            continue
        if entry.get("frame_count") != FRAMES:
            errors.append(f"{sid}: frame_count != {FRAMES}")
        for tag in ("day", "night"):
            rel = entry.get(f"sheet_{tag}")
            if not rel:
                errors.append(f"{sid}: missing sheet_{tag}")
                continue
            path = ASSETS_DIR / rel
            if not path.exists():
                errors.append(f"{sid}: missing sheet file {rel}")
                continue
            img = Image.open(path)
            if img.mode != "RGB":
                errors.append(f"{sid}/{tag}: mode {img.mode} != RGB")
            if img.size != (cols * SIZE, rows * SIZE):
                errors.append(f"{sid}/{tag}: size {img.size} != "
                              f"({cols * SIZE}, {rows * SIZE})")
                continue
            # per-frame checks
            for f in range(FRAMES):
                fx, fy = (f % cols) * SIZE, (f // cols) * SIZE
                frame = img.crop((fx, fy, fx + SIZE, fy + SIZE))
                px = frame.load()
                # opaque 480x480 (RGB mode implies opacity) and black
                # background: all four corners pure black
                for cx, cy in ((0, 0), (SIZE - 1, 0), (0, SIZE - 1), (SIZE - 1, SIZE - 1)):
                    if px[cx, cy] != BLACK:
                        errors.append(f"{sid}/{tag} frame {f}: corner "
                                      f"({cx},{cy}) = {px[cx, cy]} != black")
                        break
                # top/bottom UI margins must be pure black bands
                for y in (0, SIZE - 1):
                    for x in range(0, SIZE, 16):
                        if px[x, y] != BLACK:
                            errors.append(f"{sid}/{tag} frame {f}: row {y} not black "
                                          f"at x={x}: {px[x, y]}")
                            break
                    else:
                        continue
                    break

    # Cloud-loop closure. Three layers of proof:
    # 1. Analytic closure: FRAMES * CLOUD_STEP must be a whole number of
    #    wrap spans (otherwise the wrap teleports at frame 7 -> 0).
    # 2. Analytic pop-free wrap: the margin must cover the widest cloud and
    #    the span must leave a fully-offscreen right edge, so clouds only
    #    ever cross the wrap boundary while invisible.
    # 3. Empirical: for every cloud-bearing state x palette, a clouds-only
    #    render of frame FRAMES (the next cycle's frame 0) must be
    #    pixel-identical to frame 0 through the real drawing code path.
    if (FRAMES * CLOUD_STEP) % CLOUD_SPAN != 0:
        errors.append(f"cloud drift does not close: {FRAMES} x {CLOUD_STEP} "
                      f"is not a whole number of spans ({CLOUD_SPAN})")
    max_cloud_w = max((w for spec in CLOUD_SPECS.values()
                       for lst in spec.values() for (_x, _y, w, _d) in lst),
                      default=0)
    if CLOUD_MARGIN < CLOUD_STEP + max_cloud_w - 1:
        errors.append(f"cloud margin {CLOUD_MARGIN} < step + widest cloud - 1 "
                      f"({CLOUD_STEP} + {max_cloud_w} - 1): clouds would pop "
                      f"in at the left wrap boundary")
    if CLOUD_SPAN - CLOUD_STEP - CLOUD_MARGIN < VIRT:
        errors.append(f"cloud span {CLOUD_SPAN} - step {CLOUD_STEP} - margin "
                      f"{CLOUD_MARGIN} < {VIRT}: clouds would pop out at the "
                      f"right wrap boundary")
    cloud_states = 0
    for sid in STATE_IDS:
        if sid not in CLOUD_SPECS:
            continue
        cloud_states += 1
        for night in (False, True):
            tag = "night" if night else "day"
            first = render_clouds_only(sid, 0, night)
            wrapped = render_clouds_only(sid, FRAMES, night)
            if first.tobytes() != wrapped.tobytes():
                errors.append(f"{sid}/{tag}: cloud loop does not close "
                              f"(clouds-only frame {FRAMES} != frame 0)")
    if errors:
        print("FAIL:")
        for e in errors:
            print(f"  - {e}")
        return 1
    total = sum(1 for _ in SHEETS_DIR.glob("*.png"))
    print(f"OK: {len(STATE_IDS)} states x 2 palettes = {total} sheets, "
          f"{FRAMES} frames each, {SIZE}x{SIZE} frames, black corners/margins, "
          f"cloud loops close exactly ({cloud_states} cloud-bearing states x 2 "
          f"palettes), manifest parses")
    return 0


# --------------------------------------------------------------------------
# Optional preview contact sheet (not committed)
# --------------------------------------------------------------------------

def preview(out_path: Path) -> None:
    per_cell = 160
    n = len(STATE_IDS)
    cols = 5
    rows = math.ceil(n / cols)
    sheet = Image.new("RGB", (cols * per_cell, rows * per_cell * 2), BLACK)
    for i, sid in enumerate(STATE_IDS):
        cx, cy = (i % cols) * per_cell, (i // cols) * per_cell
        for night, oy in ((False, 0), (True, per_cell)):
            frame = render_frame(sid, FRAMES // 2, night)
            sheet.paste(frame.resize((per_cell, per_cell), Image.NEAREST),
                        (cx, cy + oy))
    sheet.save(out_path)
    print(f"wrote preview {out_path}")


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--check", action="store_true", help="validate committed assets")
    ap.add_argument("--preview", metavar="PNG", help="write a contact sheet for inspection")
    args = ap.parse_args()

    if args.check:
        return check()
    if args.preview:
        preview(Path(args.preview))
        return 0
    print("generating skyline assets ...")
    generate()
    return 0 if check() == 0 else 1


if __name__ == "__main__":
    sys.exit(main())