#!/usr/bin/env python3
"""Generate components/app_ui/ui/main.json for the Pixel Weather app.

Single source of truth for the UI scene layout. Edit this script, then run:
    python3 tools/gen_scene.py
The generated JSON is committed; do not hand-edit main.json.

Design baseline: docs/mockups/DESIGN-NOTES.md (user-approved v4).

Architecture (ledger, Task 7b native):
- One scene 'weather'; scene-level swipe disabled.
- Horizontal paging: page_flow 'flow' over Home/Hourly/Multi-Day (cyclic
  warp at the ends). Vertical exits are controller-driven (pointer
  observer), NOT chips: Home swipe-up opens Details, swipe-down opens
  System; any vertical swipe on Details or System returns Home (user
  ruling 2026-12-23). The original ▲/▼ axis-chip buttons were removed
  (round-1 user feedback: gesture-only navigation, no indicators).
- Details and System are full-screen root layers outside the flow.
- Wi-Fi and City setup are full-screen overlay layers with
  block_scene_swipe; CANCEL commits nothing.
- One built-in keyboard composite shared by both overlays; the controller
  attaches it to the active input bind (wifi_pass / city_input).
- Skyline: ONE full-screen image object bound to "skyline" (resource bind).
  The controller animates it at runtime: a 500 ms tick submits the next
  pre-encoded PNG frame (embedded in app firmware as assets/skyline/frames.bin
  by tools/build_frame_blob.py) through esp_gsp_set_image(). No compiled
  animations, so the scene stays inside the default platform resource profile
  (4 players / 2 MiB) and the ~11.8 MiB free PSRAM of the S31 480x480 target
  (esp-gsp hardware-benchmark.md). Placeholder = clear_day frame 0 until the
  controller's first update.
- All child coordinates are PARENT-RELATIVE (GSP semantics).

Button policy: buttons carry no text of their own; child labels carry the
visible text, so a tap anywhere on the button hits the button.
"""
import json
import math
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "components" / "app_ui" / "ui" / "main.json"
SKYLINE_PLACEHOLDER = "../assets/skyline/frames/clear_day/f00.png"

W = H = 480
SAFE = 28  # R60 safe margin
BLACK = "#000000"
PANEL = "#0A0F1A"
PANEL_BORDER = "#1A2436"
WHITE = "#FFFFFF"
DIM = "#8A93A6"
CYAN = "#22D3EE"
GREEN = "#4ADE80"
ORANGE = "#FB923C"
SKY = "#38BDF8"

FONT = "fonts/DejaVuSans.ttf"
FONT_BOLD = "fonts/DejaVuSans-Bold.ttf"

objects = []


def add(o):
    objects.append(o)
    return len(objects) - 1


def label(x, y, w, h, text, size=16, color=WHITE, bold=False, align="left",
          name=None, bind=None, parent=-1, hidden=False, dynamic=None,
          **extra):
    o = {"type": "label", "parent": parent, "x": x, "y": y, "w": w, "h": h,
         "text": text, "font_size": size, "fg_color": color,
         "font": FONT_BOLD if bold else FONT, "text_align": align}
    if name:
        o["name"] = name
    if bind:
        o["bind"] = bind
        # Image binds (forecast icons) carry no bind_target; the controller
        # submits PNGs through esp_gsp_set_image(). Text binds default here.
        if o["type"] != "image":
            o["bind_target"] = "text"
    if dynamic:
        o["dynamic"] = dynamic
    if hidden:
        o["hidden"] = True
    o.update(extra)
    return add(o)


def container(x, y, w, h, color=PANEL, radius=0, parent=-1, name=None,
              bind=None, hidden=False, dynamic=None, **extra):
    o = {"type": "container", "parent": parent, "x": x, "y": y, "w": w, "h": h,
         "bg_color": color, "radius": radius}
    if name:
        o["name"] = name
    if bind:
        o["bind"] = bind
        o["bind_target"] = "visible"
    if dynamic:
        o["dynamic"] = dynamic
    if hidden:
        o["hidden"] = True
    o.update(extra)
    return add(o)


def scrim(x, y, w, h, opacity, parent=-1):
    """Black dimming layer over the skyline art."""
    return container(x, y, w, h, color=BLACK, parent=parent, bg_opacity=opacity)


def image(x, y, w, h, image_path, name=None, bind=None, parent=-1):
    """Runtime-submitted image slot (forecast icons). The controller swaps
    the PNG via esp_gsp_set_image() on `bind`; the authored image is only
    the placeholder shown before the first submit."""
    o = {"type": "image", "parent": parent, "x": x, "y": y, "w": w, "h": h,
         "image": image_path, "fit": "native"}
    if name:
        o["name"] = name
    if bind:
        o["bind"] = bind
    return add(o)


def button(x, y, w, h, callback, name=None, parent=-1, color=PANEL_BORDER,
           radius=8, dynamic=None):
    o = {"type": "button", "parent": parent, "x": x, "y": y, "w": w,
         "h": h, "bg_color": color, "radius": radius,
         "callback": callback}
    if name:
        o["name"] = name
    if dynamic:
        o["dynamic"] = dynamic
    return add(o)


def panel(x, y, w, h, parent=-1, name=None, hidden=False):
    o = {"type": "container", "parent": parent, "x": x, "y": y, "w": w, "h": h,
         "bg_color": PANEL, "radius": 10, "border_color": PANEL_BORDER,
         "border_width": 1}
    if name:
        o["name"] = name
    if hidden:
        o["hidden"] = True
    return add(o)


def layer(x, y, w, h, name=None, parent=-1, hidden=False, color=None,
          opacity=None, block_scene_swipe=False, clip_children=False,
          dynamic=None, **extra):
    o = {"type": "layer", "parent": parent, "x": x, "y": y, "w": w, "h": h}
    if color:
        o["bg_color"] = color
    if opacity is not None:
        o["bg_opacity"] = opacity
    if name:
        o["name"] = name
    if hidden:
        o["hidden"] = True
    if block_scene_swipe:
        o["block_scene_swipe"] = True
    if clip_children:
        o["clip_children"] = True
    if dynamic:
        o["dynamic"] = dynamic
    o.update(extra)
    return add(o)


def skyline():
    """Single full-screen skyline image; the controller swaps encoded PNG
    frames at runtime via esp_gsp_set_image() on the "skyline" resource bind
    (see build_frame_blob.py). Placeholder shows clear_day frame 0."""
    add({"type": "image", "parent": -1, "x": 0, "y": 0, "w": W, "h": H,
         "image": SKYLINE_PLACEHOLDER, "fit": "cover",
         "name": "skyline", "bind": "skyline"})


# ============================================================== HOME PAGE
def build_home(flow_idx):
    home = layer(0, 0, W, H, name="home_page", parent=flow_idx)

    # Temperature hero (largest element) + clock companion + date
    label(SAFE, 16, 240, 90, "24°C", size=76, bold=True,
          name="home_temp", bind="home_temp", parent=home)
    label(SAFE, 106, 160, 44, "14:32", size=38, bold=True,
          name="home_clock", bind="home_clock", parent=home)
    label(SAFE + 4, 152, 300, 24, "MON, DEC 21  ·  SÃO PAULO", size=17,
          color=DIM, name="home_date", bind="home_date", parent=home)

    # AQI chip (tappable -> Details). Round-9: the promised runtime color
    # (green good / orange moderate / red poor) is real now. Label
    # fg_color is NOT runtime-mutable in GSP, so three stacked category
    # labels carry the colors (the controller shows one, hides the others)
    # and the chip background tints to match (aqi_btn bg_color dynamic).
    # All three start hidden: gspc only emits a set_visible setter for
    # objects carrying hidden:true, and the controller paints the chip on
    # its first publish (green "AQI --" placeholder until real AQI lands).
    aqi_btn = button(300, 26, 152, 40, "nav_details", name="aqi_btn",
                     parent=home, color="#00321E", radius=10,
                     dynamic=["bg_color"])
    label(0, 6, 152, 28, "AQI --", size=15, color=GREEN, bold=True,
          align="center", name="home_aqi_good", bind="home_aqi_good",
          parent=aqi_btn, hidden=True)
    label(0, 6, 152, 28, "AQI --", size=15, color=ORANGE, bold=True,
          align="center", name="home_aqi_moderate", bind="home_aqi_moderate",
          parent=aqi_btn, hidden=True)
    label(0, 6, 152, 28, "AQI --", size=15, color="#F87171", bold=True,
          align="center", name="home_aqi_poor", bind="home_aqi_poor",
          parent=aqi_btn, hidden=True)
    label(W - SAFE - 150, 76, 150, 20, "Updated 14:20", size=12,
          color="#78829A", align="right", name="home_updated",
          bind="home_updated", parent=home)

    # Condition + feels-like over the skyline (dark duplicate = shadow).
    # Round-9: the shadows carry binds so the controller keeps them in
    # sync with the main labels (a stale shadow peeked out when the text
    # length changed).
    label(SAFE + 3, 224, 300, 36, "Clear sky", size=26, color=BLACK, bold=True,
          name="home_condition_shadow", bind="home_condition_shadow",
          parent=home)
    label(SAFE + 2, 222, 300, 36, "Clear sky", size=26, bold=True,
          name="home_condition", bind="home_condition", parent=home)
    label(SAFE + 3, 260, 300, 26, "Feels like 26°C", size=19, color=BLACK,
          name="home_feels_shadow", bind="home_feels_shadow", parent=home)
    label(SAFE + 2, 258, 300, 26, "Feels like 26°C", size=19, color="#DCE4F0",
          name="home_feels", bind="home_feels", parent=home)

    # Stale indicator (hidden until the controller flags stale data)
    label(SAFE, 300, 300, 22, "STALE — last known data", size=13, color=ORANGE,
          bold=True, name="home_stale", bind="home_stale", parent=home,
          hidden=True)

    # Metric row (tappable -> Details). The three metric icons are real
    # pixel-art image slots (icons.bin entries 10/11/12: drop/wind/gauge,
    # round-6 — the old plain colored containers read as "broken" once the
    # value-only labels removed the word prefixes). Authored before the
    # labels so they paint on top (GSP paint order = array order).
    # Round-8: wind and pressure moved LEFT (user: the pressure text ran
    # outside the box). The cells are evenly spread across the 424 px row:
    # humidity 34..124, wind 162..292, pressure 300..424 — the widest value
    # ("1014 hPa", ~95 px at 18 px bold) ends at ~397, inside the box.
    metrics = button(SAFE, 356, W - 2 * SAFE, 56, "nav_details",
                     name="metrics_row", parent=home, color="#060A12",
                     radius=10)
    image(8, 16, 24, 24, "../assets/icons/icon_drop.png",
          name="home_icon_humidity", parent=metrics)
    label(34, 6, 90, 26, "55%", size=18, bold=True,
          name="home_humidity", bind="home_humidity", parent=metrics)
    label(34, 32, 90, 18, "Humidity", size=12, color=DIM, parent=metrics)
    image(128, 16, 24, 24, "../assets/icons/icon_wind.png",
          name="home_icon_wind", parent=metrics)
    label(162, 6, 130, 26, "12 km/h", size=18, bold=True,
          name="home_wind", bind="home_wind", parent=metrics)
    label(162, 32, 130, 18, "Wind", size=12, color=DIM, parent=metrics)
    image(266, 16, 24, 24, "../assets/icons/icon_gauge.png",
          name="home_icon_pressure", parent=metrics)
    label(300, 6, 124, 26, "1014 hPa", size=18, bold=True,
          name="home_pressure", bind="home_pressure", parent=metrics)
    label(300, 32, 124, 18, "Pressure", size=12, color=DIM, parent=metrics)

    # No axis row on Home (committed-scene ruling): vertical navigation is
    # gesture-only (swipe up -> Details, swipe down -> System) and the
    # page_flow draws its own bar (bar_height 0 hides it).
    # (Hourly/Multi-Day keep the dimmed ▲▼ chips marking these exits as
    # unavailable on those pages.)
    return home


# ============================================================ HOURLY PAGE
def build_hourly(flow_idx):
    hourly = layer(480, 0, W, H, name="hourly_page", parent=flow_idx)
    scrim(0, 0, W, H, 179, parent=hourly)  # art dimmed to ~30%
    label(SAFE, 30, 300, 34, "HOURLY", size=26, bold=True, parent=hourly)
    label(SAFE, 66, 380, 22, "Next 6 hours · rain probability", size=14,
          color=DIM, parent=hourly)
    y = 104
    for i, (hour, temp, pop) in enumerate(
            [("15:00", "24°", "10%"), ("16:00", "24°", "10%"),
             ("17:00", "23°", "20%"), ("18:00", "22°", "30%"),
             ("19:00", "21°", "30%"), ("20:00", "20°", "20%")]):
        row = panel(SAFE, y, W - 2 * SAFE, 48, parent=hourly)
        # Mockup geometry (generate_mockups.py hourly()): icon slot at 14,
        # time at 70, condition over the 150-wide precip bar at 150, pop %
        # after the bar, temp right-aligned at row-local 404. The icon slot
        # is a runtime image bind (tools/build_icons.py -> icons.bin); the
        # controller submits one PNG per row on its 2 Hz tick.
        image(14, 12, 24, 24, "../assets/icons/icon_sun.png",
              name=f"hourly_icon_{i}", bind=f"hourly_icon_{i}", parent=row)
        label(70, 6, 70, 26, hour, size=20, bold=True,
              name=f"hourly_time_{i}", bind=f"hourly_time_{i}", parent=row)
        label(150, 9, 150, 20, "Clear", size=16, color=DIM,
              name=f"hourly_cond_{i}", bind=f"hourly_cond_{i}", parent=row)
        container(150, 32, 150, 6, color="#1C2434", radius=3, parent=row)
        pct = max(4, int(pop.rstrip("%")) * 150 // 100)
        container(150, 32, pct, 6, color=CYAN, radius=3,
                  name=f"hourly_popbar_{i}", parent=row, dynamic=["w"])
        label(282, 26, 44, 18, pop, size=14, color=CYAN,
              name=f"hourly_pop_{i}", bind=f"hourly_pop_{i}", parent=row)
        label(350, 8, 54, 32, temp, size=24, bold=True,
              align="right", name=f"hourly_temp_{i}", bind=f"hourly_temp_{i}",
              parent=row)
        y += 54
    # No vertical-exit chips on Hourly (committed-scene ruling: gesture-only
    # navigation; the dimmed chips were removed with the Home axis row).
    return hourly


# ========================================================== MULTI-DAY PAGE
def build_multiday(flow_idx):
    multiday = layer(960, 0, W, H, name="multiday_page", parent=flow_idx)
    scrim(0, 0, W, H, 184, parent=multiday)  # art dimmed to ~28%
    label(SAFE, 30, 300, 34, "MULTI-DAY", size=26, bold=True, parent=multiday)
    label(SAFE, 66, 380, 22, "5-day outlook · temperature range", size=14,
          color=DIM, parent=multiday)
    # Reserved label columns: min right-aligned at x=250, track 262..382,
    # max from x=394 (user overlap fix).
    y = 100
    for i, (day, lo, hi, pop) in enumerate(
            [("MON", 18, 27, "10%"), ("TUE", 19, 28, "20%"),
             ("WED", 18, 26, "60%"), ("THU", 17, 24, "80%"),
             ("FRI", 16, 23, "40%")]):
        row = panel(SAFE, y, W - 2 * SAFE, 54, parent=multiday)
        # Runtime icon slot (see hourly rows); placeholder = icon_sun.
        image(16, 15, 24, 24, "../assets/icons/icon_sun.png",
              name=f"daily_icon_{i}", bind=f"daily_icon_{i}", parent=row)
        label(56, 14, 70, 26, day, size=20, bold=True,
              name=f"daily_day_{i}", bind=f"daily_day_{i}", parent=row)
        label(118, 18, 44, 22, pop, size=15,
              color=CYAN if pop != "0%" else DIM,
              name=f"daily_pop_{i}", bind=f"daily_pop_{i}", parent=row)
        track_x0, track_w = 262, 120
        tx0 = track_x0 + (lo - 15) * track_w // 13
        tx1 = track_x0 + (hi - 15) * track_w // 13
        container(track_x0, 24, track_w, 6, color="#1C2434", radius=3,
                  parent=row)
        container(tx0, 22, max(tx1 - tx0, 8), 10, color=ORANGE, radius=4,
                  name=f"daily_range_{i}", parent=row, dynamic=["x", "w"])
        label(210, 16, 40, 22, f"{lo}°", size=17, color=DIM, align="right",
              name=f"daily_lo_{i}", bind=f"daily_lo_{i}", parent=row)
        label(394, 16, 44, 22, f"{hi}°", size=17, bold=True,
              name=f"daily_hi_{i}", bind=f"daily_hi_{i}", parent=row)
        y += 60
    label(120, 398, 240, 20, "MIN  ·  WEEK RANGE  ·  MAX", size=12,
          color="#6E788A", align="center", parent=multiday)
    # No vertical-exit chips on Multi-Day (committed-scene ruling, see
    # build_hourly).
    return multiday


# ============================================================ DETAILS PAGE
def build_details():
    # block_scene_swipe: horizontal swipes on Details cycle the wind variants
    # (controller gesture); they must never leak to the page_flow behind.
    details = layer(0, 0, W, H, name="details", hidden=True,
                    block_scene_swipe=True, dynamic=["visible"])
    scrim(0, 0, W, H, 189, parent=details)  # art dimmed to ~26%
    label(SAFE, 30, 300, 34, "DETAILS", size=26, bold=True, parent=details)

    # --- Sun arc panel (round-7: panels moved up 12 px so the wind
    # compass/histogram/bars sit higher; the static wind speed/direction
    # readout moved down with them, below the variant area) ---
    sun_panel = panel(SAFE, 64, 208, 200, parent=details)
    label(14, 12, 80, 22, "SUN", size=15, color=CYAN, bold=True,
          parent=sun_panel)
    label(108, 12, 86, 22, "11h 36m", size=14, color=DIM, align="right",
          name="sun_duration", bind="sun_duration", parent=sun_panel)
    # semicircle arc as pixel dots, radius 78x66 around panel-local (104,140)
    for deg in range(0, 181, 20):
        rad = math.radians(deg)
        ax = 104 - int(78 * math.cos(rad))
        ay = 140 - int(66 * math.sin(rad))
        container(ax - 3, ay - 3, 6, 6, color="#3A4458", radius=3,
                  parent=sun_panel)
    # sun marker at ~60% of the day arc (runtime: set_position)
    sun_deg = math.radians(110)
    sx = 104 - int(78 * math.cos(sun_deg))
    sy = 140 - int(66 * math.sin(sun_deg))
    container(sx - 7, sy - 7, 14, 14, color=ORANGE, radius=7,
              name="sun_marker", parent=sun_panel, dynamic=["x", "y"])
    container(14, 142, 180, 3, color="#3A4458", radius=1, parent=sun_panel)
    label(14, 156, 80, 22, "06:12", size=16, bold=True, name="sun_rise",
          bind="sun_rise", parent=sun_panel)
    label(14, 178, 80, 18, "sunrise", size=12, color=DIM, parent=sun_panel)
    label(110, 156, 84, 22, "17:48", size=16, bold=True, name="sun_set",
          bind="sun_set", parent=sun_panel)
    label(110, 178, 84, 18, "sunset", size=12, color=DIM, parent=sun_panel)

    # --- Wind panel (variants cycle in-place: compass -> gusts -> history;
    # the dots are buttons with dynamic colors for the active indicator.
    # Round-5: 10 px targets were too small to tap reliably on the device —
    # 16 px dots on a 24 px pitch, right-aligned in the panel header.
    # Round-7: opaque variant containers are authored BEFORE the header so
    # the WIND label and dots paint on top (GSP paint order = objects array
    # order; the containers used to cover them). The native needle widget
    # was replaced by a raster-line image rotated at runtime: the device
    # needle did not align with the ring, and the image rotation property
    # gives exact center-to-edge geometry (user suggestion, round 7).) ---
    wind_panel = panel(248, 64, W - SAFE - 248, 200, parent=details)

    # Variant 0: compass (visible by default). Ring center at panel-local
    # (102, 88); the needle image is a raster line cast from the pivot to
    # the ring edge (assets/icons/needle.png, 88x88) rotated around its
    # bounding-box center by the controller (0 deg = up/north, clockwise).
    compass = container(0, 0, 204, 200, parent=wind_panel, name="wind_compass",
                        dynamic=["visible"])
    add({"type": "arc", "parent": compass, "x": 58, "y": 44, "w": 88, "h": 88,
         "min": 0, "max": 360, "value": 360, "start_angle": 0, "sweep": 360,
         "thickness": 3, "bg_color": "#5A6478", "fg_color": "#5A6478",
         "interactive": False, "name": "wind_ring"})
    # Needle toward SE (wind FROM NW); the controller overrides the rotation.
    add({"type": "image", "parent": compass, "x": 58, "y": 44, "w": 88, "h": 88,
         "image": "../assets/icons/needle.png", "fit": "native",
         "name": "wind_needle",
         "rotation": {"default": 135, "min": -180, "max": 180}})
    # Pivot dot exactly at the ring center: 96+6 = 102, 82+6 = 88.
    container(96, 82, 12, 12, color=WHITE, radius=6, parent=compass)
    # NSEW labels deterministically outside the ring (ring spans x 58..146,
    # y 44..132 around center 102, 88): N above, S below, W left, E right.
    label(94, 18, 16, 16, "N", size=12, color=DIM, align="center",
          parent=compass)
    label(94, 138, 16, 16, "S", size=12, color=DIM, align="center",
          parent=compass)
    label(32, 82, 16, 16, "W", size=12, color=DIM, align="center",
          parent=compass)
    label(156, 82, 16, 16, "E", size=12, color=DIM, align="center",
          parent=compass)

    # Variant 1: gusts (hidden). Round-9: real gusts — the rows are
    # NOW/+1H/+2H (hourly[0..2] wind_gusts_10m); the bar widths and the
    # km/h labels are runtime values (dynamic w / text bind). The authored
    # widths/text are the pre-fetch placeholder.
    gusts = container(0, 0, 204, 200, parent=wind_panel, name="wind_gusts",
                      hidden=True, dynamic=["visible"])
    for i, tag in enumerate(["NOW", "+1H", "+2H"]):
        label(14, 36 + i * 40, 90, 20, tag, size=13, color=DIM,
              parent=gusts)
        container(52, 40 + i * 40, 130, 10, color="#1C2434", radius=5,
                  parent=gusts)
        container(52, 40 + i * 40, 120 - i * 22, 10, color=CYAN, radius=5,
                  name=f"gust_bar_{i}", parent=gusts, dynamic=["w"])
        label(52, 52 + i * 40, 130, 18, "-- km/h", size=13, color=WHITE,
              name=f"gust_label_{i}", bind=f"gust_label_{i}", parent=gusts)

    # Variant 2: wind history (hidden). Round-9: real next-8h wind speed
    # (hourly wind_speed_10m); the bars grow up from the y=122 baseline via
    # dynamic y/h. The authored heights are the pre-fetch placeholder.
    history = container(0, 0, 204, 200, parent=wind_panel, name="wind_history",
                        hidden=True, dynamic=["visible"])
    for i, hgt in enumerate([30, 44, 26, 52, 38, 60, 34, 48]):
        container(20 + i * 22, 122 - hgt, 14, hgt, color=SKY, radius=3,
                  name=f"hist_bar_{i}", parent=history, dynamic=["y", "h"])
    label(14, 130, 180, 18, "next 8 hours · km/h", size=12, color=DIM,
          parent=history)

    # Panel header LAST so it paints on top of the opaque variant containers
    # (round-7 paint-order fix; same rule as the System rows).
    label(14, 12, 80, 22, "WIND", size=15, color=CYAN, bold=True,
          parent=wind_panel)
    for i in range(3):
        add({"type": "button", "parent": wind_panel, "x": 140 + i * 24,
             "y": 9, "w": 16, "h": 16, "bg_color": CYAN if i == 0 else "#465060",
             "radius": 8, "callback": f"wind_v{i}", "name": f"wind_dot_{i}",
             "dynamic": ["bg_color"]})

    # Speed/direction readouts (shared by all variants): moved DOWN below
    # the variant area (user round-7: static text down, graphics up).
    label(14, 168, 120, 24, "12 km/h", size=18, bold=True,
          name="details_wind", bind="details_wind", parent=wind_panel)
    label(120, 170, 60, 20, "NW", size=14, color=CYAN, bold=True,
          name="details_wind_dir", bind="details_wind_dir", parent=wind_panel)

    # --- Bottom chips: visibility / UV / precip today (caption + value
    # stack; the value label carries the controller bind name).
    # Round-8: each chip carries its pixel-art icon (icons.bin entries
    # 13/14/15: eye/uv/raindrop), authored BEFORE the labels so they paint
    # on top (GSP paint order = array order). The controller submits the
    # accent PNGs at runtime; the placeholder matches the glyph color.
    # Round-9: the value labels got their binds — the controller writes the
    # real visibility/UV/precipitation values (the authored "--" is the
    # pre-fetch placeholder; the old mockup numbers were never replaced). ---
    for cx, cw, cap, val, vname, icon, accent in [
            (SAFE, 130, "Visibility", "--", "details_vis",
             "eye", "#22D3EE"),
            (SAFE + 148, 110, "UV", "--", "details_uv",
             "uv", "#FBBF24"),
            (SAFE + 276, 148, "Precip. today", "--", "details_precip",
             "raindrop", "#22D3EE")]:
        chip = panel(cx, 300, cw, 54, parent=details)
        image(10, 15, 24, 24, f"../assets/icons/icon_{icon}.png",
              name=f"chip_icon_{vname}", bind=f"chip_icon_{vname}",
              parent=chip)
        label(40, 8, cw - 48, 16, cap, size=12, color=DIM, parent=chip)
        label(40, 26, cw - 48, 22, val, size=17, bold=True, name=vname,
              bind=vname, parent=chip)

    # No nav chips (committed-scene ruling): Details dismisses on any
    # vertical swipe (either direction); horizontal swipes cycle the wind
    # variants (see pointer_sample in app_weather_ui.c).
    return details


# ============================================================== SYSTEM PAGE
def build_system():
    system = layer(0, 0, W, H, name="system", hidden=True, color=BLACK,
                   dynamic=["visible"])
    label(SAFE, 30, 300, 34, "SYSTEM", size=26, bold=True, parent=system)

    # Wi-Fi row (tap -> Wi-Fi overlay). Paint order: the opaque button is
    # authored BEFORE its labels so the labels paint on top (GSP paint order
    # = objects array order; a button authored after its labels covers them —
    # round-6 regression).
    wifi_btn = button(SAFE, 80, W - 2 * SAFE, 76, "open_wifi", name="wifi_btn",
                      parent=system, color=PANEL, radius=10)
    wifi_row = panel(SAFE, 80, W - 2 * SAFE, 76, parent=system)
    # Round-9: connection-state dot — the controller recolors it (green
    # connected / gray disconnected) together with the Wi-Fi row text.
    container(16, 20, 26, 26, color=GREEN, radius=13, parent=wifi_row,
              name="wifi_dot", dynamic=["bg_color"])
    label(60, 14, 200, 26, "Wi-Fi", size=20, bold=True, parent=wifi_row)
    label(60, 42, 260, 22, "Connected · MosaicoNet", size=15, color=DIM,
          name="system_wifi", bind="system_wifi", parent=wifi_row)
    label(W - 2 * SAFE - 80 - 16, 26, 64, 26, "OPEN", size=16, color=CYAN,
          bold=True, align="right", parent=wifi_row)

    # City row (tap -> city overlay; battery panel removed per user decision)
    city_btn = button(SAFE, 168, W - 2 * SAFE, 76, "open_city", name="city_btn",
                      parent=system, color=PANEL, radius=10)
    city_row = panel(SAFE, 168, W - 2 * SAFE, 76, parent=system)
    container(16, 20, 26, 26, color=ORANGE, radius=13, parent=city_row)
    label(60, 14, 200, 26, "City", size=20, bold=True, parent=city_row)
    label(60, 42, 300, 22, "São Paulo · set from host config", size=15,
          color=DIM, name="system_city", bind="system_city", parent=city_row)
    label(W - 2 * SAFE - 96 - 16, 26, 80, 26, "CHANGE", size=16, color=CYAN,
          bold=True, align="right", parent=city_row)

    # Brightness panel. The slider widget owns the track position and
    # delivers the authored value (10..100) in the event arg on
    # brightness_touch; the controller clamps/applies and mirrors the
    # percent into the system_brightness label (session value prefilled
    # from vibe_prefs/brightness).
    panel(SAFE, 256, W - 2 * SAFE, 84, parent=system)
    label(SAFE + 18, 268, 200, 26, "Brightness", size=18, bold=True,
          parent=system)
    label(W - SAFE - 90, 268, 72, 26, "80%", size=18, color=CYAN, bold=True,
          align="right", name="system_brightness", bind="system_brightness",
          parent=system)
    track_w = W - 2 * SAFE - 36
    add({"type": "slider", "parent": system,
         "name": "system_brightness_slider",
         "bind": "system_brightness_slider", "bind_target": "value",
         "x": SAFE + 18, "y": 292, "w": track_w, "h": 38,
         "min": 10, "max": 100, "value": 80, "track_size": 10, "radius": 8,
         "bg_color": "#1C2434", "fg_color": CYAN, "knob_color": WHITE,
         "callback": "brightness_touch"})

    # Auto-dim toggle panel. The native toggle widget owns the checked
    # state (the framework flips it on click; the controller reads it back
    # through gsp_weather_autodim_toggle_widget_get_checked) and fires the
    # autodim_toggle callback. The ON/OFF label is a separate system label
    # (the widget carries no text; button policy). The panel backlight
    # driver is not owned by this app yet (session-only dim; see ledger).
    panel(SAFE, 352, W - 2 * SAFE, 68, parent=system)
    label(SAFE + 18, 362, 300, 26, "Auto Dim at Night", size=18, bold=True,
          parent=system)
    label(SAFE + 18, 390, 200, 20, "23:00 – 07:00", size=14, color=DIM,
          parent=system)
    add({"type": "toggle", "parent": system, "name": "autodim_toggle_widget",
         "x": W - SAFE - 78, "y": 368, "w": 60, "h": 32, "checked": False,
         "track_size": 32, "radius": 16, "bg_color": "#003C1E",
         "fg_color": GREEN, "knob_color": WHITE,
         "callback": "autodim_toggle"})
    label(W - SAFE - 66, 376, 20, 16, "ON", size=12, color=GREEN, bold=True,
          align="center", name="autodim_label", bind="autodim_label",
          parent=system)

    # No nav chip (committed-scene ruling): a swipe down on System returns
    # Home (user ruling 2026-12-23; Details is reached from Home only).
    return system


# ============================================================= WIFI OVERLAY
def build_wifi_overlay():
    ov = layer(0, 0, W, H, name="wifi_overlay", hidden=True, color=BLACK,
               opacity=128, block_scene_swipe=True, clip_children=True,
               dynamic=["visible"])
    label(SAFE, 26, 280, 30, "WI-FI SETUP", size=24, bold=True, parent=ov)
    cancel = button(356, 26, 96, 34, "wifi_cancel", name="wifi_cancel",
                    parent=ov, color="#1A2436", radius=8)
    label(0, 6, 96, 22, "CANCEL", size=14, color=DIM, bold=True,
          align="center", parent=cancel)
    label(SAFE, 60, 420, 20, "Tap a network, then type the password",
          size=12, color=DIM, parent=ov)

    # Scan list (controller binds runtime scan results; a row tap fires the
    # wifi_select CALL event carrying the item index). The authored item
    # count is the row template: the controller binds a real row binder
    # (esp_gsp_list_bind_component + esp_gsp_row_text) and resizes with
    # esp_gsp_list_set_total once a scan completes. 12 = PW_NET_SCAN_MAX.
    add({"type": "list", "parent": ov, "x": SAFE, "y": 88, "w": W - 2 * SAFE,
         "h": 92, "item_height": 44,
         "items": [f"Network {i + 1:02d}" for i in range(12)],
         "name": "wifi_scan", "callback": "wifi_select", "font_size": 16,
         "bg_color": PANEL, "fg_color": WHITE, "border_color": PANEL_BORDER,
         "border_width": 1, "radius": 10})

    # Password box (hidden until a network is selected)
    pbox = container(SAFE, 188, W - 2 * SAFE, 46, color="#060A12", radius=10,
                     parent=ov, name="wifi_pass_box", hidden=True,
                     dynamic=["visible"], border_color=CYAN, border_width=1)
    # Round-9: shows the tapped network's SSID (the controller sets it on
    # wifi_select); the literal "SSID" placeholder never identified the
    # network. The width stops before the input field at x=96.
    label(12, 13, 82, 20, "", size=13, color=WHITE, name="wifi_ssid_label",
          bind="wifi_ssid_label", parent=pbox)
    label(96, 8, 200, 30, "Password", size=17, color="#5A6478",
          name="wifi_pass_input", bind="wifi_pass", parent=pbox, input=True)
    go = button(306, 7, 84, 32, "wifi_connect", name="wifi_connect",
                parent=pbox, color="#00522E", radius=8)
    label(0, 5, 84, 22, "CONNECT", size=13, color=GREEN, bold=True,
          align="center", parent=go)

    # Footer: RESCAN right (v4), hint left
    rescan = button(332, 430, 120, 36, "wifi_rescan", name="wifi_rescan",
                    parent=ov, color="#1A2436", radius=8)
    label(0, 7, 120, 22, "RESCAN", size=14, color=CYAN, bold=True,
          align="center", parent=rescan)
    label(SAFE, 438, 260, 20, "Credentials stay on this device", size=12,
          color="#6E788A", parent=ov)
    # Status line beside the title ("Connecting...", "Connect failed",
    # scan-unavailable notices); the controller keeps it visible while the
    # keyboard is shown. Added last so it stays on top of the list rows.
    label(190, 34, 160, 20, "", size=13, color=DIM, align="right",
          name="wifi_status", bind="wifi_status", parent=ov)
    return ov


# ============================================================== CITY OVERLAY
def build_city_overlay():
    ov = layer(0, 0, W, H, name="city_overlay", hidden=True, color=BLACK,
               block_scene_swipe=True, clip_children=True, dynamic=["visible"])
    label(SAFE, 26, 200, 30, "CITY", size=24, bold=True, parent=ov)
    cancel = button(356, 26, 96, 34, "city_cancel", name="city_cancel",
                    parent=ov, color="#1A2436", radius=8)
    label(0, 6, 96, 22, "CANCEL", size=14, color=DIM, bold=True,
          align="center", parent=cancel)
    label(SAFE, 62, 424, 20, "Fallback entry — primary setup is host config:",
          size=13, color=DIM, parent=ov)
    label(SAFE, 82, 424, 20, "Vibe Settings > Shared information, or the "
          "set_city RPC", size=13, color=DIM, parent=ov)

    # Input field with cyan border (user types via the shared keyboard)
    field = container(SAFE, 112, W - 2 * SAFE, 52, color="#060A12", radius=10,
                      parent=ov, border_color=CYAN, border_width=2)
    label(16, 11, W - 2 * SAFE - 32, 30, "City code or lat,lng", size=19,
          color="#5A6478", name="city_input", bind="city_input", parent=field,
          input=True)

    label(SAFE, 172, 424, 20, "3448439  ·  -23.55,-46.63  ·  São Paulo",
          size=13, color=DIM, parent=ov)
    save = button(SAFE, 198, 120, 36, "city_save", name="city_save",
                  parent=ov, color="#00522E", radius=8)
    label(0, 7, 120, 22, "SAVE", size=14, color=GREEN, bold=True,
          align="center", parent=save)
    label(SAFE + 140, 206, 280, 20, "Swiping is locked during setup",
          size=12, color="#6E788A", parent=ov)
    return ov


# ================================================================= KEYBOARD
def build_keyboard():
    """Shared composite keyboard inside a toggleable container layer; drawn
    last so it stays on top. The keyboard composite itself carries no
    runtime visibility property (gspc rejects dynamic visible for
    keyboards), so the controller toggles kb_layer and attaches the
    keyboard to the active input bind when an overlay opens."""
    kb_layer = layer(0, 242, W, 238, name="kb_layer", hidden=True,
                     dynamic=["visible"])
    add({"type": "keyboard", "parent": kb_layer, "x": 0, "y": 0, "w": W,
         "h": 238, "name": "onscreen_keyboard",
         "font_size": 12, "bg_color": "#05070C", "fg_color": WHITE,
         "key_color": "#1A2436", "function_color": "#0E3A4A",
         "ok_color": "#00522E", "key_radius": 6,
         "ok_label": "DONE", "delete_label": "DEL",
         "space_label": "space", "shift_label": "shift",
         "symbols_label": "123", "letters_label": "ABC"})
    return kb_layer


def main():
    skyline()

    # `enabled: true` opts the flow into the runtime enabled property so the
    # controller can disable paging while Details is open (round-6: a
    # horizontal swipe on Details cycled the wind variant but also paged the
    # flow behind it). The controller toggles it via
    # esp_gsp_component_set_enabled(GSP_WEATHER_OBJ_KEY_FLOW, ...).
    flow = add({"type": "page_flow", "parent": -1, "x": 0, "y": 0, "w": W,
                "h": H, "name": "flow", "page_count": 3, "selected": 0,
                "axis": "horizontal", "cyclic": True, "bar_height": 0,
                "enabled": True,
                "pages": ["home_page", "hourly_page", "multiday_page"]})
    build_home(flow)
    build_hourly(flow)
    build_multiday(flow)
    build_details()
    build_system()
    build_wifi_overlay()
    build_city_overlay()
    build_keyboard()  # last => topmost

    scene = {
        "screen": "weather",
        "w": W,
        "h": H,
        "screen_bg": BLACK,
        "font": FONT,
        "font_charset": (
            " !\"#$%&'()*+,-./0123456789:;<=>?@"
            "ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
            "abcdefghijklmnopqrstuvwxyz{|}~"
            "°·▲▼→←↔"
            "ãõáéíóúàâêôç"
            "ÕÁÉÍÓÚÀÂÊÔÇ"
        ),
        "default_font_size": 16,
        "swipe": False,
        "objects": objects,
    }
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(json.dumps(scene, indent=2) + "\n")
    print(f"scene written: {OUT} ({len(objects)} objects, 1 skyline image)")


if __name__ == "__main__":
    main()