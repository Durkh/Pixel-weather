#!/usr/bin/env python3
"""Pixel Weather UI mockups (Task 7a design gate).

Renders 480x480 PNG mockups using the REAL generated skyline frames as
background art. Design artifact only — no production UI code.
"""
import os
from PIL import Image, ImageDraw, ImageFont

# Design tool: repo-relative so mockups can be regenerated from any checkout.
ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "docs", "mockups")
SKY = os.path.join(ROOT, "components", "app_ui", "assets", "skyline", "sheets")
FONT_DIR = os.path.join(ROOT, "components", "app_hello", "ui", "fonts")

W = H = 480
R = 60  # native corner radius
SAFE = 28  # working safe margin from screen edge

# palette (sampled from the real skyline art + AMOLED accents)
BLACK = (0, 0, 0)
WHITE = (240, 244, 250)
SKY_BLUE = (63, 140, 201)
DEEP_BLUE = (26, 74, 140)
SUN = (255, 224, 130)
ORANGE = (255, 157, 59)
NAVY = (35, 47, 77)
NAVY_LIT = (65, 83, 122)
PANEL = (10, 14, 24)          # near-black panel over dimmed skyline
PANEL_EDGE = (42, 107, 176)   # 1px-ish accent edge (drawn 3px chunky)
DIM_TEXT = (150, 160, 178)
GREEN = (0, 230, 118)
AMBER = (255, 179, 0)
RED = (255, 82, 82)
CYAN = (64, 196, 255)
MAGENTA = (255, 64, 129)

_f_reg = os.path.join(FONT_DIR, "DejaVuSans.ttf")
_f_bold = os.path.join(FONT_DIR, "DejaVuSans-Bold.ttf")
_fc = {}


def font(size, bold=False):
    key = (size, bold)
    if key not in _fc:
        _fc[key] = ImageFont.truetype(_f_bold if bold else _f_reg, size)
    return _fc[key]


def frame(state, phase, idx=0):
    """Crop frame `idx` from a real 4x2 skyline sheet (row-major)."""
    sheet = Image.open(os.path.join(SKY, f"{state}_{phase}.png")).convert("RGB")
    col, row = idx % 4, idx // 4
    return sheet.crop((col * W, row * H, (col + 1) * W, (row + 1) * H))


def dim(img, factor):
    return img.point(lambda v: int(v * factor))


def text(d, xy, s, size, fill=WHITE, bold=False, anchor="la", shadow=None):
    if shadow:
        d.text((xy[0] + shadow[0], xy[1] + shadow[1]), s, font=font(size, bold),
               fill=shadow[2], anchor=anchor)
    d.text(xy, s, font=font(size, bold), fill=fill, anchor=anchor)


# ---------------------------------------------------------------- pixel icons
# 12x12 grids, '#'=fill 'o'=accent 'x'=dim  -> chunky pixels (px = size)
ICONS = {
    "drop": [
        "....##......",
        "...####.....",
        "...####.....",
        "..######....",
        "..##o.##....",
        ".##o...##...",
        ".##o...##...",
        ".##....##...",
        "..##..##....",
        "...####.....",
        "............",
        "............",
    ],
    "wind": [
        "............",
        "....#####...",
        "............",
        "##########..",
        "............",
        "..######....",
        "........##..",
        "##########..",
        "............",
        "...####.....",
        "............",
        "............",
    ],
    "gauge": [
        "...####.....",
        "..#....#....",
        ".#..o...#...",
        "#...o....#..",
        "#...o.....#.",
        "#...o.....#.",
        "#..oo....##.",
        ".#.........#",
        "..#.......#.",
        "...#####....",
        "............",
        "............",
    ],
    "wifi": [
        "............",
        ".##########.",
        "..########..",
        "....####....",
        "...######...",
        "....####....",
        ".....##.....",
        "....####....",
        "............",
        "............",
        "............",
        "............",
    ],
    "wifi_off": [
        "............",
        ".##########.",
        "..########..",
        "....####..#.",
        "...######.#.",
        "....####..#.",
        ".....##...#.",
        "....####....",
        "............",
        "............",
        "............",
        "............",
    ],
    "lock": [
        "............",
        "....####....",
        "...#....#...",
        "...#....#...",
        ".##########.",
        ".##########.",
        ".####o####..",
        ".####o####..",
        ".##########.",
        "............",
        "............",
        "............",
    ],
    "battery": [
        "............",
        "..########..",
        ".#........#.",
        ".#.######.#.",
        ".#.######.#.",
        ".#........#.",
        ".#........#.",
        ".##########.",
        "............",
        "............",
        "............",
        "............",
    ],
    "bolt": [
        "......##....",
        ".....##.....",
        "....##......",
        "....#####...",
        ".....##.....",
        "....##......",
        "...##.......",
        "...##.......",
        "..##........",
        "............",
        "............",
        "............",
    ],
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
    "eye": [
        "............",
        "............",
        "..########..",
        ".##oooooo##.",
        "###o####o###",
        ".##o####o##.",
        "..########..",
        "............",
        "............",
        "............",
        "............",
        "............",
    ],
    "uv": [
        ".....##.....",
        "..#..##..#..",
        "...######...",
        "..##....##..",
        "#..#....#..#",
        "..##.##.##..",
        "...######...",
        "..#..##..#..",
        ".....##.....",
        "............",
        "............",
        "............",
    ],
    "compass": [
        "....####....",
        "..##....##..",
        ".#...oo...#.",
        "#...oooo...#",
        "#..o.oo.o..#",
        "#..oooooo..#",
        "#...oooo...#",
        ".#...oo...#.",
        "..##....##..",
        "....####....",
        "............",
        "............",
    ],
    "gear": [
        "....####....",
        ".#.######.#.",
        ".##########.",
        "..##....##..",
        "###..##..###",
        "###..##..###",
        "..##....##..",
        ".##########.",
        ".#.######.#.",
        "....####....",
        "............",
        "............",
    ],
    "pin": [
        "............",
        "...####.....",
        "..##oo##....",
        ".##.oo.##...",
        ".##.oo.##...",
        "..##..##....",
        "...####.....",
        "....##......",
        "....##......",
        "............",
        "............",
        "............",
    ],
    "backspace": [
        "............",
        "............",
        ".#########..",
        "##.......#..",
        "#..#...#.#..",
        "#...#.#...#.",
        "#..#...#.#..",
        "##.......#..",
        ".#########..",
        "............",
        "............",
        "............",
    ],
}
ICON_COLORS = {"#": WHITE, "o": SKY_BLUE, "x": DIM_TEXT}


def icon(d, x, y, name, px=3, colors=None):
    grid = ICONS[name]
    cmap = dict(ICON_COLORS)
    if colors:
        cmap.update(colors)
    for gy, row in enumerate(grid):
        for gx, ch in enumerate(row):
            if ch in cmap:
                d.rectangle([x + gx * px, y + gy * px,
                             x + gx * px + px - 1, y + gy * px + px - 1],
                            fill=cmap[ch])


def icon_size(name, px=3):
    return len(ICONS[name][0]) * px, len(ICONS[name]) * px


# ---------------------------------------------------------------- chrome bits

def page_dots(d, active, cy=448, cx=240, r=4, gap=18):
    """Horizontal row indicator for the 3 warping pages (Home/Hourly/Multi-Day)."""
    n = 3
    x0 = cx - (n - 1) * gap // 2
    for i in range(n):
        c = CYAN if i == active else (70, 80, 96)
        d.rectangle([x0 + i * gap - r, cy - r, x0 + i * gap + r, cy + r], fill=c)


def axis_indicator(d, vertical_active):
    """Bottom-center nav hint: H (horizontal, warps) | V (vertical, no warp).

    Cyan = current axis direction available from this page; dim = the other.
    Resolved navigation model (user, 2026-12-21):
      - Horizontal swipe: Home <-> Hourly <-> Multi-Day, warps back to Home.
      - Vertical swipe up: Details (no warp). Vertical swipe down: System.
    """
    y = 442
    # H chip
    hx = 200
    h_on = not vertical_active
    d.rectangle([hx - 16, y - 13, hx + 16, y + 13],
                fill=(0, 40, 60) if h_on else (18, 22, 32),
                outline=CYAN if h_on else (70, 80, 96), width=2)
    text(d, (hx, y), "H", 15, fill=CYAN if h_on else (110, 120, 138),
         bold=True, anchor="mm")
    text(d, (hx, y + 24), "swipe ↔ warps", 11, fill=(110, 120, 138),
         anchor="mm")
    # V chip with direction arrow
    vx = 280
    v_on = vertical_active
    d.rectangle([vx - 16, y - 13, vx + 16, y + 13],
                fill=(0, 40, 60) if v_on else (18, 22, 32),
                outline=CYAN if v_on else (70, 80, 96), width=2)
    arrow = "▲" if vertical_active == "up" else ("▼" if vertical_active == "down" else "V")
    text(d, (vx, y), arrow, 15, fill=CYAN if v_on else (110, 120, 138),
         bold=True, anchor="mm")
    text(d, (vx, y + 24), "swipe ↕ no warp", 11, fill=(110, 120, 138),
         anchor="mm")


def chip(d, x, y, label, fg, bg=None, size=17, padx=12, pady=7, bold=True):
    f = font(size, bold)
    w = d.textlength(label, font=f)
    h = size + 6
    if bg:
        d.rectangle([x, y, x + w + 2 * padx, y + h + 2 * pady], fill=bg)
    text(d, (x + padx, y + pady), label, size, fill=fg, bold=bold)
    return w + 2 * padx, h + 2 * pady


def panel(d, x0, y0, x1, y1, fill=PANEL, edge=PANEL_EDGE, edge_w=3):
    d.rectangle([x0, y0, x1, y1], fill=fill)
    d.rectangle([x0, y0, x1, y1], outline=edge, width=edge_w)


def hud_shadow():
    return (3, 3, (0, 0, 0))


# ---------------------------------------------------------------- page 1: home

def home(background_state="clear", phase="day", with_mask=False):
    img = frame(background_state, phase, 0).convert("RGB")
    if phase == "night":
        img = dim(img, 1.0)  # night art is already dark; keep as-is
    d = ImageDraw.Draw(img)
    sh = hud_shadow()

    # --- top black band: temperature is the hero; clock is the companion ---
    # (user decision 2026-12-21: temperature largest, clock smaller)
    text(d, (SAFE, 18), "24°C", 76, fill=WHITE, bold=True, shadow=sh)
    text(d, (SAFE + 4, 104), "14:32", 38, fill=WHITE, bold=True)
    text(d, (SAFE + 4, 152), "MON, DEC 21  ·  SÃO PAULO", 17,
         fill=DIM_TEXT, bold=False)
    # AQI chip top-right (tappable shortcut -> Details) + last-updated under it
    chip(d, 300, 28, "AQI 32 · GOOD", GREEN, bg=(0, 40, 20), size=17)
    text(d, (W - SAFE, 80), "Updated 14:20", 12, fill=(120, 130, 148),
         anchor="ra")

    # --- sky band: condition + feels-like, left side (sun lives top-right) ---
    text(d, (SAFE + 2, 222), "Clear sky", 26, fill=WHITE, bold=True, shadow=sh)
    text(d, (SAFE + 2, 258), "Feels like 26°C", 19, fill=(220, 228, 240),
         shadow=sh)

    # --- bottom black band: metrics row (art ends at row ~400) ---
    # (user decision 2026-12-21: metric row is a tappable shortcut -> Details)
    my = 406
    items = [
        ("drop", "55%", "Humidity", SKY_BLUE),
        ("wind", "12 km/h NW", "Wind", SKY_BLUE),
        ("gauge", "1014 hPa", "Pressure", SKY_BLUE),
    ]
    # Humidity values are short (≤4 chars); wind column moved left so its
    # value can never reach the pressure icon (user fix 2026-12-21).
    xs = [SAFE + 6, 150, 330]
    for (ic, val, lab, col), x in zip(items, xs):
        icon(d, x, my, ic, px=2, colors={"#": col, "o": col})
        text(d, (x + 30, my - 4), val, 18, fill=WHITE, bold=True)
        text(d, (x + 30, my + 18), lab, 12, fill=DIM_TEXT)
    axis_indicator(d, "up")  # Home: horizontal warps + swipe up -> Details

    if with_mask:
        img = apply_safe_area(img)
    return img


def apply_safe_area(img):
    """Overlay the R60 mask: darken outside the rounded rect, mark the edge."""
    overlay = Image.new("RGBA", img.size, (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    # darken everything, then punch out the rounded rect
    od.rectangle([0, 0, W, H], fill=(120, 10, 60, 150))
    mask = Image.new("L", (W, H), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, W - 1, H - 1], radius=R,
                                           fill=255)
    # inside the rounded rect -> transparent; outside -> keep the dark fill
    overlay.putalpha(Image.composite(
        Image.new("L", (W, H), 0), overlay.getchannel("A"), mask))
    out = Image.alpha_composite(img.convert("RGBA"), overlay).convert("RGB")
    d = ImageDraw.Draw(out)
    # R60 boundary in magenta
    d.rounded_rectangle([1, 1, W - 2, H - 2], radius=R, outline=MAGENTA,
                        width=3)
    # working safe margin (28 px) in cyan dashes
    s = SAFE
    dash = 10
    for x in range(s, W - s, dash * 2):
        d.line([x, s, x + dash, s], fill=CYAN, width=2)
        d.line([x, H - s, x + dash, H - s], fill=CYAN, width=2)
    for y in range(s, H - s, dash * 2):
        d.line([s, y, s, y + dash], fill=CYAN, width=2)
        d.line([W - s, y, W - s, y + dash], fill=CYAN, width=2)
    text(d, (14, 8), "R60 SAFE AREA", 13, fill=MAGENTA, bold=True)
    return out


# ---------------------------------------------------------------- page 2: hourly

def hourly():
    img = dim(frame("clear", "day", 2), 0.30).convert("RGB")
    d = ImageDraw.Draw(img)
    # main panel over dimmed skyline
    panel(d, SAFE, 24, W - SAFE, 428)
    text(d, (SAFE + 20, 44), "NEXT 6 HOURS", 26, fill=WHITE, bold=True)
    text(d, (W - SAFE - 20, 52), "SÃO PAULO", 15, fill=DIM_TEXT,
         anchor="ra")

    rows = [
        ("15:00", "sun",   "Sunny",     "25°", "0%",  ORANGE),
        ("16:00", "sun",   "Sunny",     "25°", "5%",  ORANGE),
        ("17:00", "cloud", "Partly cloudy", "24°", "5%", SKY_BLUE),
        ("18:00", "cloud", "Partly cloudy", "23°", "10%", SKY_BLUE),
        ("19:00", "rain",  "Light rain", "22°", "40%", CYAN),
        ("20:00", "rain",  "Light rain", "21°", "45%", CYAN),
    ]
    y = 96
    for t, ic, cond, temp, pop, col in rows:
        icon(d, SAFE + 24, y, ic, px=2,
             colors={"#": WHITE, "o": col})
        text(d, (SAFE + 70, y - 2), t, 20, fill=WHITE, bold=True)
        text(d, (SAFE + 150, y + 1), cond, 16, fill=DIM_TEXT)
        # precipitation bar (chunky)
        bar_x, bar_w = SAFE + 150, 150
        pct = int(pop.rstrip("%"))
        d.rectangle([bar_x, y + 24, bar_x + bar_w, y + 30],
                    fill=(28, 36, 52))
        d.rectangle([bar_x, y + 24, bar_x + int(bar_w * pct / 100), y + 30],
                    fill=CYAN)
        text(d, (bar_x + bar_w + 10, y + 18), pop, 14, fill=CYAN)
        text(d, (W - SAFE - 20, y - 2), temp, 24, fill=WHITE, bold=True,
             anchor="ra")
        y += 54
    page_dots(d, 1)          # horizontal position: 2nd of 3 warping pages
    axis_indicator(d, None)  # Hourly: horizontal warps; vertical exits disabled
    return img


# ---------------------------------------------------------------- page 3: multi-day

def multi_day():
    img = dim(frame("partly_cloudy", "day", 4), 0.28).convert("RGB")
    d = ImageDraw.Draw(img)
    panel(d, SAFE, 24, W - SAFE, 428)
    text(d, (SAFE + 20, 44), "5-DAY FORECAST", 26, fill=WHITE, bold=True)

    rows = [
        ("TUE", "sun",  "0%",  17, 26),
        ("WED", "cloud","10%", 16, 24),
        ("THU", "rain", "70%", 15, 22),
        ("FRI", "rain", "40%", 16, 25),
        ("SAT", "sun",  "0%",  18, 27),
    ]
    # Temperature scale with RESERVED label columns: min labels live in a
    # fixed right-aligned column left of the track, max labels in a fixed
    # left-aligned column right of it. Bars can never collide with labels.
    lo_all, hi_all = 15, 27
    lo_col_x = 250          # min labels: right edge, right-aligned
    track_x0, track_w = 262, 120
    hi_col_x = track_x0 + track_w + 12   # max labels: left edge
    y = 100
    for day, ic, pop, lo, hi in rows:
        icon(d, SAFE + 24, y, ic, px=2,
             colors={"#": WHITE, "o": CYAN if ic in ("rain",) else ORANGE})
        text(d, (SAFE + 70, y - 2), day, 20, fill=WHITE, bold=True)
        text(d, (SAFE + 130, y + 2), pop, 15, fill=CYAN if pop != "0%" else DIM_TEXT)
        # range bar: week min..max mapped to track
        tx0 = track_x0 + int((lo - lo_all) / (hi_all - lo_all) * track_w)
        tx1 = track_x0 + int((hi - lo_all) / (hi_all - lo_all) * track_w)
        d.rectangle([track_x0, y + 10, track_x0 + track_w, y + 16],
                    fill=(28, 36, 52))
        d.rectangle([tx0, y + 8, max(tx1, tx0 + 8), y + 18], fill=ORANGE)
        text(d, (lo_col_x, y + 1), f"{lo}°", 17, fill=DIM_TEXT, anchor="rm")
        text(d, (hi_col_x, y + 1), f"{hi}°", 17, fill=WHITE, bold=True,
             anchor="lm")
        y += 62
    # legend clarifying the scale (min | bar | max)
    text(d, (240, 396), "MIN  ·  WEEK RANGE  ·  MAX", 12, fill=(110, 120, 138),
         anchor="mm")
    page_dots(d, 2)          # horizontal position: 3rd of 3 warping pages
    axis_indicator(d, None)  # Multi-Day: horizontal warps; vertical exits disabled
    return img


# ---------------------------------------------------------------- page 4: details

def details():
    img = dim(frame("clear", "day", 6), 0.26).convert("RGB")
    d = ImageDraw.Draw(img)
    text(d, (SAFE, 34), "DETAILS", 26, fill=WHITE, bold=True,
         shadow=hud_shadow())
    text(d, (W - SAFE, 42), "SÃO PAULO", 15, fill=DIM_TEXT, anchor="ra",
         shadow=hud_shadow())

    # --- sun arc panel (left) ---
    panel(d, SAFE, 80, 236, 268)
    text(d, (SAFE + 14, 92), "SUN", 15, fill=ORANGE, bold=True)
    # arc: pixel-dot semicircle
    cx, cy, rad = 138, 220, 78
    for a in range(180, -1, -6):
        import math
        x = cx + rad * math.cos(math.radians(a))
        y = cy - rad * math.sin(math.radians(a))
        d.rectangle([x - 2, y - 2, x + 2, y + 2], fill=(90, 100, 120))
    # horizon
    d.rectangle([SAFE + 14, cy, 236 - 14, cy + 2], fill=(60, 70, 90))
    # sun marker at ~62% of the day (14:32 of 05:54-19:52)
    import math
    frac = (14.53 - 5.9) / (19.87 - 5.9)
    a = 180 - frac * 180
    sx = cx + rad * math.cos(math.radians(a))
    sy = cy - rad * math.sin(math.radians(a))
    icon(d, int(sx) - 12, int(sy) - 12, "sun", px=2,
         colors={"#": SUN, "o": ORANGE})
    text(d, (SAFE + 14, 232), "05:54", 16, fill=WHITE, bold=True)
    text(d, (236 - 14, 232), "19:52", 16, fill=WHITE, bold=True, anchor="ra")
    text(d, (138, 248), "Daylight 13 h 58 m", 13, fill=DIM_TEXT, anchor="ma")

    # --- wind compass panel (right) ---
    panel(d, 248, 80, W - SAFE, 268)
    text(d, (262, 92), "WIND", 15, fill=CYAN, bold=True)
    # Compass shrunk (r 56->44) and readouts moved up so nothing overflows
    # the panel (user fix 2026-12-21: 'NW' previously clipped the bottom edge).
    ccx, ccy, crad = 358, 172, 44
    d.ellipse([ccx - crad, ccy - crad, ccx + crad, ccy + crad],
              outline=(90, 100, 120), width=3)
    for lbl, lx, ly in [("N", ccx, ccy - crad - 10), ("S", ccx, ccy + crad + 10),
                        ("E", ccx + crad + 10, ccy), ("W", ccx - crad - 10, ccy)]:
        text(d, (lx, ly), lbl, 13, fill=DIM_TEXT, bold=True, anchor="mm")
    # needle: wind FROM NW -> arrow points SE
    import math
    ang = math.radians(135)  # toward SE
    nx, ny = ccx + (crad - 8) * math.cos(ang), ccy + (crad - 8) * math.sin(ang)
    d.line([ccx, ccy, nx, ny], fill=CYAN, width=5)
    d.ellipse([ccx - 5, ccy - 5, ccx + 5, ccy + 5], fill=WHITE)
    text(d, (262, 226), "12 km/h", 18, fill=WHITE, bold=True)
    text(d, (262, 248), "NW", 14, fill=CYAN, bold=True)

    # --- bottom metric chips row ---
    chips = [
        ("eye", "10 km", "Visibility"),
        ("uv", "UV 8", "High"),
        ("drop", "0 mm", "Precip. today"),
    ]
    x = SAFE
    for ic, val, lab in chips:
        panel(d, x, 284, x + 132, 372, edge=(42, 60, 90), edge_w=2)
        icon(d, x + 12, 296, ic, px=2, colors={"#": WHITE, "o": SKY_BLUE})
        text(d, (x + 52, 296), val, 18, fill=WHITE, bold=True)
        text(d, (x + 12, 336), lab, 13, fill=DIM_TEXT)
        x += 142
    # wind variants cycle in-place (user decision 2026-12-21): tap the WIND
    # panel header or swipe left/right within the page: compass -> gusts ->
    # direction history. Small variant dots inside the panel:
    for i in range(3):
        vc = CYAN if i == 0 else (70, 80, 96)
        d.rectangle([344 + i * 14, 96, 350 + i * 14, 102], fill=vc)
    axis_indicator(d, "down")  # Details: swipe down -> System; no horizontal
    return img


# ---------------------------------------------------------------- page 5: system

def system():
    # User rework 2026-12-21: battery panel REMOVED; a City button added.
    # Tapping the Wi-Fi row opens the Wi-Fi setup overlay; tapping City opens
    # the city fallback entry overlay. Swipe up returns to Details.
    img = Image.new("RGB", (W, H), BLACK)
    d = ImageDraw.Draw(img)
    text(d, (SAFE, 34), "SYSTEM", 26, fill=WHITE, bold=True)
    icon(d, W - SAFE - 40, 36, "gear", px=3, colors={"#": DIM_TEXT, "o": DIM_TEXT})

    # --- Wi-Fi row (tap -> Wi-Fi setup overlay) ---
    panel(d, SAFE, 84, W - SAFE, 168)
    icon(d, SAFE + 18, 104, "wifi", px=3, colors={"#": GREEN, "o": GREEN})
    text(d, (SAFE + 66, 100), "Wi-Fi", 20, fill=WHITE, bold=True)
    text(d, (SAFE + 66, 128), "Connected · MosaicoNet", 16, fill=DIM_TEXT)
    text(d, (W - SAFE - 18, 112), "OPEN", 17, fill=CYAN, bold=True,
         anchor="ra")

    # --- City row (tap -> city fallback entry overlay) ---
    panel(d, SAFE, 180, W - SAFE, 252)
    icon(d, SAFE + 18, 200, "pin", px=3, colors={"#": ORANGE, "o": SUN})
    text(d, (SAFE + 66, 196), "City", 20, fill=WHITE, bold=True)
    text(d, (SAFE + 66, 224), "São Paulo · set from host config", 15,
         fill=DIM_TEXT)
    text(d, (W - SAFE - 18, 208), "CHANGE", 17, fill=CYAN, bold=True,
         anchor="ra")

    # --- brightness slider ---
    panel(d, SAFE, 264, W - SAFE, 348)
    text(d, (SAFE + 18, 278), "Brightness", 18, fill=WHITE, bold=True)
    text(d, (W - SAFE - 18, 278), "60%", 18, fill=CYAN, bold=True, anchor="ra")
    # chunky slider: 10%-100%
    tx0, tx1, ty = SAFE + 18, W - SAFE - 18, 322
    d.rectangle([tx0, ty - 5, tx1, ty + 5], fill=(28, 36, 52))
    kx = tx0 + int((tx1 - tx0) * 0.556)  # 60% of 10..100 -> (60-10)/90
    d.rectangle([tx0, ty - 5, kx, ty + 5], fill=CYAN)
    d.rectangle([kx - 8, ty - 14, kx + 8, ty + 14], fill=WHITE)

    # --- auto-dim toggle ---
    panel(d, SAFE, 360, W - SAFE, 428)
    text(d, (SAFE + 18, 374), "Auto Dim at Night", 18, fill=WHITE, bold=True)
    text(d, (SAFE + 18, 400), "23:00 – 07:00", 14, fill=DIM_TEXT)
    # toggle ON
    tg_x = W - SAFE - 78
    d.rectangle([tg_x, 384, tg_x + 60, 412], fill=(0, 60, 30),
                outline=GREEN, width=2)
    d.rectangle([tg_x + 34, 388, tg_x + 56, 408], fill=GREEN)
    text(d, (tg_x + 12, 398), "ON", 13, fill=GREEN, bold=True, anchor="mm")

    axis_indicator(d, "up")  # System: swipe up -> Details; no horizontal
    return img


# ---------------------------------------------------------------- overlay 6: wifi

def wifi_setup():
    img = dim(frame("clear", "night", 0), 0.5).convert("RGB")
    # dark scrim for list legibility
    scrim = Image.new("RGBA", (W, H), (0, 0, 0, 150))
    img = Image.alpha_composite(img.convert("RGBA"), scrim).convert("RGB")
    d = ImageDraw.Draw(img)
    panel(d, SAFE, 24, W - SAFE, 428)
    text(d, (SAFE + 20, 44), "WI-FI NETWORKS", 24, fill=WHITE, bold=True)
    # CANCEL button (top-right, user fix 2026-12-21): returns to the previous
    # page with NO changes committed. Credentials are only written when a
    # network's connection succeeds; cancel discards anything typed.
    d.rectangle([W - SAFE - 116, 40, W - SAFE - 16, 72], fill=(30, 36, 50),
                outline=(110, 120, 138), width=2)
    text(d, (W - SAFE - 66, 56), "CANCEL", 15, fill=WHITE, bold=True,
         anchor="mm")
    # refresh button moved to the footer right (was top-right, now occupied
    # by CANCEL)
    rx, ry = W - SAFE - 44, 384
    d.rectangle([rx, ry, rx + 28, ry + 24], outline=CYAN, width=3)
    d.polygon([(rx + 8, ry + 6), (rx + 20, ry + 12), (rx + 8, ry + 18)],
              fill=CYAN)
    text(d, (rx - 10, ry + 12), "RESCAN", 13, fill=CYAN, bold=True,
         anchor="rm")

    nets = [
        ("MosaicoNet", True, 3, None),        # connected
        ("ODI_ELEC_5G", False, 3, "lock"),
        ("Café Central", False, 2, "lock"),
        ("Família Silva", False, 2, "lock"),
        ("VIVO-WIFI_2G", False, 1, "lock"),
    ]
    y = 92
    for ssid, connected, bars, lock in nets:
        if connected:
            d.rectangle([SAFE + 10, y - 6, W - SAFE - 10, y + 46],
                        fill=(0, 40, 22), outline=GREEN, width=2)
        # signal bars (pixel)
        bx = SAFE + 26
        for i in range(3):
            h = 6 + i * 6
            on = i < bars
            d.rectangle([bx + i * 8, y + 34 - h, bx + i * 8 + 5, y + 34],
                        fill=GREEN if (connected and on) else
                        (WHITE if on else (60, 68, 84)))
        text(d, (bx + 40, y + 4), ssid, 20, fill=WHITE, bold=True)
        if connected:
            text(d, (W - SAFE - 22, y + 8), "CONNECTED", 14, fill=GREEN,
                 bold=True, anchor="ra")
        elif lock:
            icon(d, W - SAFE - 44, y + 8, lock, px=2,
                 colors={"#": DIM_TEXT, "o": DIM_TEXT})
        y += 62
    # footer hint + manual entry button
    text(d, (240, 396), "Tap a network to enter its password", 15,
         fill=DIM_TEXT, anchor="mm")
    return img


# ---------------------------------------------------------------- overlay 7: city entry

def city_entry():
    img = Image.new("RGB", (W, H), BLACK)
    d = ImageDraw.Draw(img)
    text(d, (SAFE, 30), "SETUP · CITY", 22, fill=WHITE, bold=True)
    # CANCEL button (top-right): returns with NO changes committed — the
    # previously resolved city stays in effect (user request 2026-12-21).
    d.rectangle([W - SAFE - 100, 24, W - SAFE, 56], fill=(30, 36, 50),
                outline=(110, 120, 138), width=2)
    text(d, (W - SAFE - 50, 40), "CANCEL", 15, fill=WHITE, bold=True,
         anchor="mm")
    text(d, (SAFE, 62), "City code, coordinates or name", 15, fill=DIM_TEXT)
    # Fallback-path clarification (user question 2026-12-21): the primary
    # config path is a preconfigured shared/city_code NVS entry written from
    # the host (Vibe Settings > Shared information, or the app's set_city
    # RPC). This field is for changing the city on-device.
    text(d, (SAFE, 82), "Primary setup: shared city code from host config. "
         "Use this field to change city.", 12, fill=(110, 120, 138))

    # text field with entered value + cursor
    fx0, fy0, fx1, fy1 = SAFE, 106, W - SAFE, 152
    d.rectangle([fx0, fy0, fx1, fy1], fill=(12, 16, 26), outline=CYAN,
                width=3)
    text(d, (fx0 + 14, fy0 + 11), "são paulo", 22, fill=WHITE, bold=True)
    cx = fx0 + 14 + int(d.textlength("são paulo", font=font(22, True))) + 4
    d.rectangle([cx, fy0 + 10, cx + 3, fy1 - 10], fill=CYAN)
    text(d, (SAFE, 160), "e.g. 3448439  ·  -23.55,-46.63  ·  São Paulo",
         13, fill=(110, 120, 138))

    # --- pixel QWERTY keyboard (fits inside x 28..452) ---
    kx0 = SAFE                      # 28
    avail = W - 2 * SAFE            # 424
    kw, kh, kgap = 37, 44, 5
    rows = [list("qwertyuiop"), list("asdfghjkl"), list("zxcvbnm")]
    y = 184
    # row 1: 10 keys -> centered
    x = kx0 + (avail - (10 * (kw + kgap) - kgap)) // 2
    for ch in rows[0]:
        key(d, x, y, kw, kh, ch)
        x += kw + kgap
    y += kh + kgap
    # row 2: 9 keys -> centered
    x = kx0 + (avail - (9 * (kw + kgap) - kgap)) // 2
    for ch in rows[1]:
        key(d, x, y, kw, kh, ch)
        x += kw + kgap
    y += kh + kgap
    # row 3: shift + 7 letters + backspace -> centered
    x = kx0 + (avail - (48 + 7 * (kw + kgap) + 48 + 2 * kgap)) // 2
    key(d, x, y, 48, kh, "⇧", special=True)
    x += 48 + kgap
    for ch in rows[2][:7]:
        key(d, x, y, kw, kh, ch)
        x += kw + kgap
    key(d, x, y, 48, kh, "", special=True, icon_name="backspace")
    y += kh + kgap
    # bottom row: 123 / space / done -> fills the safe width
    key(d, kx0, y, 64, kh, "123", special=True)
    key(d, kx0 + 64 + kgap, y, avail - 64 - 88 - 2 * kgap, kh, "space")
    key(d, W - SAFE - 88, y, 88, kh, "DONE", special=True, accent=True)

    text(d, (240, 398), "Swipe pages stay locked during setup", 13,
         fill=(110, 120, 138), anchor="mm")
    return img


def key(d, x, y, w, h, label, special=False, accent=False, icon_name=None):
    face = (24, 46, 74) if accent else ((30, 36, 50) if special else (16, 20, 30))
    edge = CYAN if accent else ((70, 82, 104) if special else (52, 62, 82))
    d.rectangle([x, y, x + w, y + h], fill=face, outline=edge, width=2)
    if icon_name:
        iw, ih = icon_size(icon_name, 2)
        icon(d, x + (w - iw) // 2, y + (h - ih) // 2, icon_name, px=2,
             colors={"#": WHITE, "o": DIM_TEXT})
    else:
        col = CYAN if accent else WHITE
        text(d, (x + w / 2, y + h / 2), label, 17 if len(label) <= 1 else 14,
             fill=col, bold=True, anchor="mm")


# ---------------------------------------------------------------- main

def main():
    os.makedirs(OUT, exist_ok=True)
    pages = {
        "01-home.png": home("clear", "day"),
        "02-hourly.png": hourly(),
        "03-multi-day.png": multi_day(),
        "04-details.png": details(),
        "05-system.png": system(),
        "06-wifi-setup.png": wifi_setup(),
        "07-city-entry.png": city_entry(),
        "08-safe-area.png": home("clear", "day", with_mask=True),
    }
    for name, img in pages.items():
        assert img.size == (W, H), (name, img.size)
        img.save(os.path.join(OUT, name))
        print("wrote", name)


if __name__ == "__main__":
    main()