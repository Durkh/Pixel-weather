# Pixel Weather — UI Mockups (Task 7a design gate)

Status: **for user approval — no production UI code has been written.**
Rendered 2026-12-21 at exactly 480×480 (device resolution) with Pillow.
Generator: `generate_mockups.py` in this folder (design tool, not shipped code).

All mockups use the **real generated skyline art** from
`components/app_ui/assets/skyline/sheets/` (4×2 frames, row-major).
Home uses `clear_day` frame 0 unmodified; the sun in the art is never
covered by UI. Sample data is a plausible São Paulo summer afternoon
(Mon, Dec 21 2026, 14:32, clear, 24 °C).

## Files

| File | Page | Background treatment |
|---|---|---|
| `01-home.png` | Home | Real `clear_day` skyline, full brightness (hero) |
| `02-hourly.png` | Hourly (next 6 h) | `clear_day` dimmed to 30 % behind opaque panel |
| `03-multi-day.png` | Multi-Day (5 days) | `partly_cloudy_day` dimmed to 28 % behind panel |
| `04-details.png` | Details | `clear_day` dimmed to 26 % behind panels |
| `05-system.png` | System | Pure black (settings page, no art) |
| `06-wifi-setup.png` | Wi-Fi scan/password overlay | `clear_night` dimmed to 50 % + scrim behind panel |
| `07-city-entry.png` | City-code entry + keyboard | Pure black |
| `08-safe-area.png` | Home + R60 mask overlay | Magenta = R60 screen edge; cyan dashes = 28 px working safe margin |

Verified programmatically: no UI pixel lies outside the R60 rounded rect on
any page; all text/controls sit inside a 28 px safe margin; the Home sun art
is fully unobstructed.

## Layout rationale

### 01 Home — the weather clock
The concept is a clock first, so time is the largest element: **14:32** at
62 px bold in the top black band of the art (the day frames are pure black
above row ~136, a natural HUD zone). Date + city under it; **AQI chip**
(`AQI 32 · GOOD`, green) top-right; subtle `Updated 14:20` under the chip.
The skyline is the hero: **24 °C / Clear sky / Feels like** are overlaid on
the left of the sky band with a 3 px black drop-shadow for legibility on any
of the 20 weather palettes; the sun (top-right of the art) stays visible.
The bottom black band (art ends ~row 400) carries a compact metric row —
humidity, wind, pressure — with chunky pixel icons, plus the 5 page dots.

### 02 Hourly
One panel over dimmed skyline: 6 rows of `time · pixel icon · condition ·
precip bar · temp`. Chunky cyan precip bars (0–100 %) instead of a separate
chart — faster to scan on a 480 px square.

### 03 Multi-Day
5 rows: day, icon, precip %, and a **week-range bar** (min–max mapped across
the 5 days) so the temperature swing is visible at a glance. Min/max labels
sit in **reserved columns** flanking the bar (fixed alignment, never
overlapping); a `MIN · WEEK RANGE · MAX` legend labels the scale. Same
panel treatment as Hourly for consistency.

### 04 Details
Two panels: **sun arc** (pixel-dot semicircle, horizon line, sun marker at
the current day fraction, sunrise/sunset times, daylight duration) and
**wind compass** (pixel ring, N/E/S/W, needle pointing downwind, speed +
direction) with the three **variant dots** (16 px, enlarged from the
original 12 px after round-5 feedback about tappable targets) cycling
compass → gusts → direction history in place. Bottom row: visibility /
UV / precipitation-today chips.

### 05 System
Pure black (no art — settings, not ambience). Stacked panels: **Wi-Fi row**
(status + `OPEN` → Wi-Fi overlay), **City row** (resolved city + `CHANGE` →
city fallback overlay; battery panel removed per user rework), brightness
slider (10–100 %, chunky white knob, live % readout), and the **Auto Dim at
Night (23:00–07:00)** toggle (pixel ON/OFF switch, green when on). Any vertical swipe returns to
Home (user ruling 2026-12-23).

### 06 Wi-Fi setup
Full-screen panel over a dimmed *night* skyline (first-boot context). Rows:
pixel signal bars, SSID, lock icon; the connected network is highlighted
green. Footer hint: tap a network → on-device keyboard for the password.
Refresh button top-right; **CANCEL** button top-left returns with no changes
committed (credentials are only written on a successful connection).
Credentials typed here live in app-private NVS only (never written back to
Vibe `shared`).

### 07 City entry
Title + explainer line stating this field is the **fallback** (primary
setup is the host-written `shared/city_code` entry), cyan-bordered text
field with typed value (`são paulo`) and block cursor, format hint
(`3448439 · -23.55,-46.63 · São Paulo`), then a full **pixel QWERTY
keyboard** (shift, backspace, 123, space, accent-colored DONE). Same
keyboard component serves Wi-Fi passwords. **CANCEL** button top-right
returns with no changes committed — the previously resolved city stays in
effect. Page swiping is locked during setup (noted on-screen).

## Style choices

- **AMOLED**: pure `#000000` backgrounds everywhere; no gray washes. Panels
  are near-black `#0A0E18` with 3 px accent edges. Accents sampled from the
  skyline art itself (sky blue `#3F8CC9`, sun `#FFE082`/`#FF9D3B`, navy
  buildings) plus high-contrast green/cyan/amber/red for status.
- **Pixel-art feel**: all icons are synthesized 12×12 grid sprites drawn as
  chunky squares (2–3 px per cell) — droplet, wind, gauge, Wi-Fi, lock,
  battery, bolt, sun, cloud, rain, storm, eye, UV, compass, gear, pin,
  backspace. Bars, knobs, toggles and the sun-arc are built from rectangles/
  dot steps, never smooth curves.
- **Fonts**: production would use the template's bundled
  `DejaVuSans.ttf` / `DejaVuSans-Bold.ttf`
  (`components/app_hello/ui/fonts/`); these mockups use the same TTFs so
  type sizes below are honest proxies for the GSP text renderer. Clock/temps
  58–62 px bold, titles 24–26 px, body 16–20 px, hints 12–13 px.
- **R60**: every page keeps text/controls inside a 28 px safe margin
  (08 shows the mask). Background art may run edge-to-edge — the R60 glass
  clips it, as the real device does.

## Navigation model (user rework, 2026-12-21 — supersedes the original 5-page swipe)

Two-axis navigation, no warping on the vertical axis. **Gesture-only**
(user ruling 2026-12-22, round-1 feedback): the ▲/▼ axis chips, the `H`
chip and the `V` page-direction chip were all removed from the scene —
navigation is swipes only, with no on-screen indicators.

- **Horizontal swipe (warps):** Home ↔ Hourly ↔ Multi-Day. Swiping past the
  ends wraps back to Home.
- **Swipe up → Details** (from Home). Details has **no horizontal paging**
  but a **horizontal swipe cycles the wind variants in place** (compass →
  gusts → direction history; left-swipe = next, right-swipe = previous,
  matching the three dot buttons). A **vertical** swipe on Details (either
  direction) dismisses it. System swipe **up → Home** (user ruling
  2026-12-23, supersedes the 2026-12-21 "System swipe up → Details": the
  user reported the System screen felt stateless — swiping up from System
  must return to the screen the user came from, Home; Details is reachable
  from Home only). The vertical exits are disabled on Hourly and Multi-Day.
- **System page:** battery panel **removed**; a **City** row added (shows the
  resolved city + "set from host config"). Tapping the **Wi-Fi** row opens
  the Wi-Fi setup overlay; tapping **City** opens the city fallback entry
  overlay.
- **Cancel/back:** both setup overlays carry a **CANCEL** button that returns
  to the previous page with **no changes committed** — Wi-Fi credentials are
  only written when a connection succeeds, and cancelling the city overlay
  keeps the previously resolved city in effect.
- Setup overlays still lock page swiping while open. First boot routing is
  unchanged: no Wi-Fi → Wi-Fi overlay; Wi-Fi but no city → city overlay;
  both set → Home.
- Tap targets on Home (AQI chip, metric row) remain tappable shortcuts into
  Details (resolved decision 3).

## Resolved decisions (user, 2026-12-21)

1. **Home hierarchy**: the **temperature is the largest element** (76 px
   bold hero in the top band); the clock is the companion (38 px). Mockup
   01/08 re-rendered accordingly.
2. **Details wind variants**: Details **cycles wind variants in-place** via
   tap/swipe within the page (compass → gusts → direction history). The
   static compass in 04 shows variant 1; production adds the cycle affordance.
3. **Home tap-through**: the AQI chip and the metric row are **tappable
   shortcuts into Details**.
4. **Multi-Day overlap fix**: min/max temperature labels now live in
   **reserved columns** (min right-aligned left of the range track, max
   left-aligned right of it) — bars can never collide with labels. A
   `MIN · WEEK RANGE · MAX` legend was added. (User-reported overlap of
   min-temp with humidity is resolved by this restructure.)
5. **City entry clarification**: the on-device field is the **fallback**
   path; the **primary** configuration path is a preconfigured
   `shared/city_code` NVS entry written from the host (Vibe Settings >
   Shared information, or the app's `set_city` RPC). Mockup 07 now states
   this on-screen.

## Round-5 production decisions (2026-12-23, device feedback)

- **Metric labels carry no category prefix.** Home humidity/wind/pressure
  show the value only (`"73%"`, `"10 km/h"`, `"1013 hPa"`); the chunky
  pixel icons on the metric row are the legend (user feedback: repeating
  "Wind"/"Humidity" next to the icon is redundant). Same rule applies to
  any future stat row.
- **Clock source is dual, not static.** The clock/date use the NTP-synced
  device clock once it is past `PW_SCHED_CLOCK_MIN_EPOCH` (1600000000,
  2020-09-13); before sync they fall back to the snapshot's city-local
  observation time (Open-Meteo `timezone=auto` → local wall time), so the
  clock is live on first fetch even with SNTP not yet locked. The date
  line reads `WD, MON DD  ·  CITY` — the city is part of the date line
  and refreshes with the resolved city on every scheduler state (the
  round-4 scene-default "São Paulo" could never be overwritten when the
  city name was empty; it is now bound to live data).
- **Wi-Fi scan-unavailable UX.** The ESP-IDF Wi-Fi driver cannot scan
  while the station is associated, so the System page Wi-Fi row shows the
  real associated SSID (`pw_net_ssid_get`, display-only, never logged),
  and the Wi-Fi overlay shows `Connected — scan needs disconnect` instead
  of a silently empty scan list. Disconnecting the station re-enables
  scanning.
- **Wind-variant dots are 16×16 px** (enlarged from 12 px after round-5
  feedback that the cycle affordance was hard to hit), and a horizontal
  swipe on Details cycles the same variants in place (see navigation
  model above).
- **Scene generator is the single source of truth.** `tools/gen_scene.py`
  regenerates `components/app_ui/ui/main.json`; hand edits to main.json
  are overwritten. The generator now also emits every button's `name`
  into the compiled API (round-5 fix — the button-name field was dropped
  by the helper), so scenarios and tooling can address objects by name.
- **Sim scenario drags must follow the device-observed pointer mapping.**
  The device pointer Y axis runs inverted (physical up-swipe yields
  dy > 0; round-2 flip, not rotation-aware). Scenarios authored before
  the flip (8, 10) used the old drag direction and had to be corrected
  (System opens on a 340→140 drag, Details on 140→340); scenario-1-probe
  is the reference for swipe directions.

## Round-6 production decisions (2026-12-23, device feedback)

- **The clock must tick every minute even when the device clock is
  frozen.** `clock_tick()` measures monotonic elapsed time (`esp_timer`)
  on every 2 Hz tick; when `time(NULL)` has not moved for ≥1 s (SNTP never
  locked, or the clock stopped advancing) it advances the last shown
  wall-clock time by the elapsed delta (integer calendar math via
  `pw_days_from_civil`), so the display keeps moving. A real `time(NULL)`
  jump (NTP sync) re-anchors immediately and wins.
- **Home metric icons are real glyphs, not placeholder containers.** The
  round-2 "blue circles" regression recurred because the generator still
  emitted plain `#38BDF8` containers; the metric row now uses three image
  slots (`home_icon_humidity/wind/pressure`, 24×24, fit:native) backed by
  new PWIC entries 10/11/12 (`drop`/`wind`/`gauge`, accent-only #38BDF8,
  appended last so forecast indices 0–9 stay stable). Placeholder PNGs are
  generated from the same grids as the forecast icons.
- **GSP paint order = objects array order; an opaque button authored
  AFTER its labels covers them.** The System row labels disappeared again
  (round-2 regression) because the generator authored the buttons after
  the row panels/labels. `build_system()` now authors `wifi_btn`/`city_btn`
  BEFORE their rows so the labels paint on top. Every regeneration is
  diffed against the known-good scene before commit.
- **Details owns horizontal swipes exclusively.** While Details is open
  the page_flow behind it is disabled (`enabled: true` in the scene +
  `esp_gsp_component_set_enabled(GSP_WEATHER_OBJ_KEY_FLOW, false)` on
  open, re-enabled on close), so a horizontal swipe cycles the wind
  variant without paging the screen behind. Verified in sim: scenario-14
  (Home↔Hourly paging works; Details swipes never change the page).

## Round-7 production decisions (2026-12-23, device feedback)

User feedback: clock still lagged ~2 min; compass pointer not aligned with
the circles; NSEW labels randomly placed; Details static text too high /
graphics too low. Home glyphs, System page and all swipes confirmed GOOD —
untouched.

- **Clock keep-alive reworked (root cause).** Round-6 froze the clock while
  `time(NULL)` stayed stationary, but on ESP-IDF an unsynced `time(NULL)`
  keeps advancing with uptime, so the anchor reset every tick and the
  keep-alive never fired (user saw 18:15 at 18:17 real time). `clock_tick()`
  now branches on sync (`now >= PW_SCHED_CLOCK_MIN_EPOCH`): synced → wall
  time via `localtime_r` + re-anchor; unsynced + `clock_valid` → ALWAYS
  accumulate `clock_frozen_ms` since the last anchor and display
  `anchor_epoch + frozen` through the Hinnant civil-from-days inverse. The
  snapshot path (first time source) anchors shown city-local time. The clock
  therefore ticks every minute whether or not SNTP ever syncs.
- **Compass needle is a rotated raster image (user's own suggestion).** The
  native needle widget could not be aligned with the ring on the device. The
  needle is now `assets/icons/needle.png` — an 88×88 RGBA raster line cast
  from the canvas center (pivot) to 1 px inside the ring edge plus a short
  tail, cyan `#22D3EE`, 0° = up — rotated around its bounding-box center by
  the image `rotation` property (clockwise, [-180, 180]) via the generated
  `gsp_weather_wind_needle_set_rotation()`. Pivot dot authored exactly at
  the ring center (102, 88).
- **LESSON — property codec quantizes rotation.** The image `rotation`
  property compiles with codec `range_0_100` (min -180, max 180, i32): the
  runtime stores whole percent of the range, so every rotation is quantized
  to 3.6° steps (-45° → 37.5% → 38% → -43.2° → **-43** observed). Max
  rendering artifact 1.8°. Controller math still sends exact values; sim
  `expect_property` checks on rotation must expect the quantized result.
- **NSEW labels deterministic.** N/S/W/E labels authored just outside the
  ring (ring spans x 58..146, y 44..132 in panel-local coords): N above,
  S below, W left, E right — no longer "randomly thrown on the box".
- **Details rebalanced (user: static text down, graphics up).** Sun/wind
  panels moved up 12 px (y 76 → 64); gusts rows and history bars lifted;
  `details_wind` / `details_wind_dir` moved down to y 168/170 below the
  variant area. Wind-panel header (WIND label + variant dots) authored LAST
  so it paints on top (same paint-order rule as Round-6).
- **Scenario maintenance.** scenario-2 dot taps updated to the dots' new
  coordinates after the panel moved up (396/420/444, 93 → 388/412/436, 73);
  scenario-15 (NEW) pins the compass needle rotation with the quantization
  note. Validation: scenario-15 PASS (run-91), scenario-14 PASS (run-92),
  scenario-1 PASS (run-93), scenario-2 PASS (run-95); 4 host suites PASS;
  firmware build GREEN.

## Round-8 production decisions (2026-12-23, device feedback)

User feedback: clock still not working; the pressure text ran outside its
box; Details bottom chips were missing icons; the "time of day" box never
worked (device showed >20h but the sun was still up); and the wind
direction read "E" beside the speed while the compass pointed "WNW" —
which is right? Home metric glyphs, the System page and all swipes were
confirmed GOOD — untouched (only the metric-row cell positions moved).

- **Clock root cause: the device never SNTP-synced.** `esp_sntp_init()`
  with no explicit servers relies on the DHCP option 42 NTP list; the
  user's router provides none, so there was never a real sync to re-anchor
  to and the clock ran on the unsynced keep-alive from a stale snapshot
  anchor (the round-6/7 machinery worked, but had nothing to lock onto). A
  3000-line device log snapshot contained zero SNTP sync events. Fix:
  configure an explicit public pool (`time.google.com`, then
  `time.cloudflare.com`) on the first IP event and log the synced epoch
  (`SNTP synced, epoch <n>`) so the clock state is directly observable in
  device logs — the round-8 diagnosis had to infer it. (Iris
  `clock_offset_us` / TIME_SYNC are monotonic host↔device only, not wall
  clock, so app-level SNTP is the only wall-clock source.)
- **Home metric row moved left (user: pressure ran outside the box).**
  Wind cell x 152→128 (icon) and 188→162 (label, text now value-only
  "12 km/h"); pressure icon 332→266, label 364→300 with width 100→124. The
  widest value ("1014 hPa", ~95 px at 18 px bold) now ends ~397, inside the
  424 px row.
- **Details bottom chips gained icons.** New PWIC entries 13/14/15
  (`eye`/`uv`/`raindrop`, accent-only glyphs in the chip accents
  #22D3EE/#FBBF24/#22D3EE, appended last so indices 0–12 stay stable).
  Each chip authors its 24×24 image BEFORE the labels (paint order) at
  x 10; the labels shift x 12→40 with width reduced. The controller
  submits the accent PNGs once at create (`chip_icons_submit`).
- **Details sun arc is now real data (it was a static mockup).** The arc
  labels and marker were authored constants with no code path — the "time
  of day" box never worked. The forecast URL now requests
  `daily.sunrise,sunset`; the parser stores city-local minutes-since-
  midnight in `snapshot.sunrise_min`/`sunset_min` (NaN when absent, e.g. an
  old NVS cache — the blob magic/size guard makes a grown snapshot
  auto-refetch). `sun_arc_render()` positions the marker on the same
  ellipse as the arc dots (x = 104 − 78 cos, y = 140 − 66 sin,
  panel-local) from the shown city-local minute-of-day, sets the
  sunrise/sunset/duration labels, and re-renders only when the minute
  changes (`sun_last_min` memo). Before sunrise / after sunset the marker
  parks at the corresponding horizon end.
- **Wind direction: both readings are right (user question).** The "E"
  label is the meteorological FROM bearing (Open-Meteo `wind_direction_10m`:
  wind FROM the east); the needle points downwind — WHERE the wind blows TO
  (FROM + 180°, here WNW-ish). They answer different questions; no code
  change. (The needle remains quantized to 3.6° steps by the range_0_100
  codec — the round-7 lesson.)
- **LESSON — sim waits count frames, not wall time.** The 500 ms skyline
  tick never fired in short scenarios (headless frames advance at ~60 fps
  wall-clock pace), so sun-arc/chip checks need a long wait (≥ ~45 frames).
  The sim host clock is the real host clock, so time-driven positions (the
  sun marker) are not statically assertable via `expect_property` — they are
  verified through report observation plus the host parser tests instead.
- **Validation.** scenario-16 (NEW) PASS (run-104): Details opens, the three
  chip icons are visible; regressions scenario-15/2/1 PASS (run-105/106/107);
  4 host suites PASS (sunrise/sunset parse + NaN degradation); firmware
  build GREEN (accepted partition-size warning only).

## Round-9 production decisions (2026-12-24, device feedback + mockup audit)

- **Clock showed UTC (user: "it shows 2:34, 3 hours from now").** Round-8's
  SNTP sync worked, but the synced branch rendered via `localtime_r` while
  the device never sets a TZ environment variable → UTC wall time. The sim
  host masked it (host TZ=-03). Fix: the snapshot already carries the
  city's `utc_offset_seconds` (Open-Meteo `timezone=auto`); the clock and
  the "Updated" stamp now compute `local_t = epoch + utc_offset_seconds`
  and render with `gmtime_r`. Anchor semantics (clock_anchor_ms/epoch_ms/
  frozen_ms) are unchanged.
- **Compass swipe inverted (user: "swiping left moves to the right").**
  Round-5 assumed left-swipe = next, pending device verification; the
  device proved it inverted. Fix: on Details, dx < 0 → next variant. The
  three affected scenario drags (scenario-2-wind-variants, scenario-14 ×2)
  were flipped; a full drag audit across all 18 scenarios found no other
  horizontal Details drags.
- **The histogram was static mockup art (user asked: "what does the
  histogram indicate, wind intensity?").** It indicated nothing — the bars
  and caption were authored constants baked into the scene. User chose
  real data: next-8h wind speed. The hourly fetch now requests
  `wind_speed_10m,wind_gusts_10m`; the 8 bars scale with speed
  (h = spd·90/50 clamped [3,90], y = 122−h) under a "next 8 hours · km/h"
  caption, and the gust panel shows real NOW/+1H/+2H bars
  (w = gust·130/45 clamped [8,130]) with km/h labels.
- **"Sunny" at night → "Clear" (user: it doesn't make sense at night).**
  `wmo_condition()` maps WMO 0–3 to "Sunny" by day and "Clear" when the
  point's `is_day` is false (Hourly rows — the screen the user flagged;
  Home keeps the skyline manifest's `state_condition()` text).
- **Mockup audit — every remaining static element is wired:**
  - Details chip values (Visibility km / UV / Precip. today) were
    name-only (no binds at all) → bound. UV is a new fetch field
    (`current=…,uv_index`); precip sums `daily[0]`. NaN keeps "--".
  - AQI chip runtime color (promised by the design comment) is real.
    Label fg_color is NOT runtime-mutable in GSP → three stacked category
    labels (green/orange/red) plus the chip background tint; the
    controller shows exactly one. All three are authored `hidden:true` —
    gspc only emits a `set_visible` setter for hidden objects — and the
    green "AQI --" placeholder stays up until real AQI lands, so the chip
    never goes blank between boot and the first fetch.
  - Wi-Fi: the status dot is green/gray by connection state, and the
    password box's SSID label shows the tapped network (was a literal
    "SSID").
  - Home condition/feels-like shadow duplicates carry binds now (a stale
    shadow peeked out when the text length changed).
  - **Known limitation (documented, not fixable):** the Multi-Day "0%"
    precip-probability dim rule cannot be wired — label fg_color is not
    runtime-mutable in GSP.
- **Data model growth.** `pw_hourly_point_t` gained `wind_speed_kmh` /
  `wind_gusts_kmh`; the snapshot gained `uv_index`. The NVS blob
  magic/size guard auto-refetches the grown snapshot (as designed). The
  fixture grew additively (synthetic wind columns; provenance documented
  in tests/fixtures/README.md); host tests assert per-index winds/gusts,
  uv and NaN degradation.
- **Stale scenario repairs (NOT round-9 regressions).** The first full
  suite run flagged 7 scenarios whose Home→System drag (140→340) predates
  the device-observed Y-inversion ruling (2026-12-23): that drag now opens
  Details, so their row taps landed on the overlay. The controller diff
  confirmed round-9 touched no vertical routing. Flipped the System-open
  drags in scenario-2-wifi-diag/3-wifi-named/4-live-hold/5-city-kb/
  5-city-hold/5b-kbprobe/9-autodim-window; scenario-7b-stale-hidden was a
  suite-harness env mistake (it asserts the *healthy* scheduler state but
  was run with PW_SIM_STALE=1). After the fixes and re-run: 18/18 PASS.
- **Validation.** scenario-15-round9-wiring (NEW) PASS: AQI three-label
  state (seeded AQI 32 → MODERATE), chip value objects present, swipe
  cycle compass → gusts → histogram, System page renders.
  scenario-2-wind-variants/14 PASS with the flipped drags; full suite
  18/18 PASS (reports/round9-suite); host suite PASS ("driver OK");
  firmware build GREEN (run 20261224-012131, bin 3,121,792 B, 1 warning =
  accepted vibe_mode partition-size note).

## Round-10 production decisions (2026-12-24, device feedback)

User feedback (verbatim): *"Remove the _label_ from the AQI, the
\"moderate\" is too big for the box, make just \"AQI XX\" like before.
Also, it is 8:00 and the home screeen shows a night time scene, is there
no day scenes?"*

- **AQI chip text reverted to "AQI XX" (user ruling).** The round-9
  `"AQI %d · %s"` text overflowed the chip box at the moderate bucket.
  The chip now reads just `AQI %d` (`AQI --` placeholder unchanged); the
  category stays encoded exactly as in round 9 — the visible stacked
  label's color (good/moderate/poor) and the `aqi_btn` bg tint. The
  three-label visibility mechanism and bucket thresholds are untouched.
- **Night-at-8:00 root cause: the poll scheduler stalled.** Day scenes
  exist (local hour window [06:00, 18:00), `pw_sched_is_day`) — the logic
  was correct. The retained device log showed a single cycle since boot
  (7.5 h of uptime): the UI was frozen on the 01:40 snapshot
  (`is_day=false`) under the live anchor clock (which is why the clock
  correctly read 8:00). An RPC probe proved the worker task alive (a
  forced cycle ran), isolating the failure to the one-shot `esp_timer`
  armed at the POLLING publish: it never fired. Reproduced — the second
  arming (city-restore cycle) also missed its deadline by 3.6 min. Two
  independent armings, zero callbacks: systematic on this
  device/build. Ruled out by source reads and greps: dispatch method
  (default `ESP_TIMER_TASK`), queue semantics (worker idle, queue empty,
  send cannot fail), power management (no `esp_pm`/light-sleep anywhere
  in app or BSP), app-level interference. Root cause remains at IDF
  level (pinned v6.2-dev IDF + ESP32-S31) — not further resolvable
  without alarm-level instrumentation.
- **Fix 1 — self-healing worker (pw_scheduler_task.c).** The worker's
  queue wait is now bounded by the same monotonic deadline
  (`esp_timer_get_time()`) the timer is armed with; when the deadline
  expires with no event, the cycle runs anyway. The `esp_timer` stays
  the primary wake; the deadline is the safety net, so the cadence no
  longer has a single point of failure. A deadline already past at the
  top of the loop polls non-blocking (a long cycle can overrun its own
  deadline). The arm result stays deliberately unchecked: the
  component's no-logging convention is test-enforced
  (`test_scheduler_sources_have_no_logging` — request URLs can carry
  city names), and with the bounded wait a failed arm is no longer a
  fault. (An initial arm-failure `ESP_LOGE` was caught by that test and
  removed — the bar was not lowered to accommodate the diagnostic.)
- **Fix 2 — day/night from the live clock (app_weather_ui.c).** The
  skyline variant, the day/night-aware state id and the auto-dim window
  are derived every 2 Hz render tick from the live city-local clock —
  `pw_sched_is_day(time(NULL), snapshot.utc_offset_seconds)` when the
  wall clock is synced (the scheduler's own helper: single source of
  truth for the [06:00, 18:00) window), else the flag the data already
  carries (matching the scheduler core's unsynced semantics). A stale or
  frozen snapshot can no longer show the night skyline (or dim the
  panel) at 8:00. The notify-published `pub.is_day` remains as the
  unsynced fallback.
- **Geocode-id lesson (probe incident, disclosed).** During diagnosis a
  diagnostic RPC sent city code `3478484` — a sim-seed-only value that
  is **not** a valid geocoding id against the real API. The 400 hit the
  core's NOT_FOUND path, which clears the in-memory city by design
  (NEEDS_CITY). The city was restored with the name `"São Paulo"`
  (resolving → polling verified in the log). Device probes must use
  `lat,lng` (parsed directly, no HTTP) or a name verified against the
  real API — never sim seed ids.
- **Sim determinism (platform_pc.c).** With the controller now reading
  the live wall clock, the preview pins `time()` to the seeded sample
  instant (2026-12-22, `PW_SIM_HOUR`:30 São Paulo local) so scenario
  outcomes never depend on the real time of day the sim runs. The sim
  bridge paces frames with `CLOCK_MONOTONIC` and never reads wall time,
  so the pin affects only the previewed app.
- **Validation.** Host suite PASS (4/4 drivers — the no-logging test
  initially flagged the arm-failure log; removed, convention upheld).
  scenario-9-autodim-window PASS with the pinned clock (deinit log
  `day=0` night skyline; auto-dim on → brightness sink 40%). Full suite
  18/18 PASS (run-111-round10-suite, per-scenario report dirs).
  Firmware build GREEN (run 20261224-100957, bin 3,122,384 B, 1 warning
  = accepted vibe_mode partition-size note).

### Addendum — device acceptance falsified Fix 1; root cause corrected (2026-12-24, later same day)

The round-10 build was installed and accepted (sha exact, boot
13796446257444248828, SNTP synced, resolving → polling). Both user-visible
fixes work on device (AQI chip text; live-clock day/night). **Fix 1
(self-healing worker) is falsified on device and must not be claimed as
a working cadence fix:**

- The 1200000 ms deadline armed at the boot POLLING publish was missed
  (~1215 s uptime). An RPC set_city probe (which proved the worker alive —
  a full event-driven cycle ran, resolving 2384777 → polling 2391557)
  re-armed a deadline that was then missed by **44+ minutes**. The binary
  was verified correct by disassembly (deadline write, bounded
  `xQueueReceive`, self-heal call all present): the bounded queue wait
  itself never expires.
- A fresh boot (8320501850253961804) then hung its first cycle at
  `resolving (9208)` for 30+ minutes — beyond `PW_HTTP_TIMEOUT_MS` (10 s,
  zero retries) — with the last lines ever being SNTP sync + `present_te`
  TE-overrun warnings (~12.7/13.2 s).
- **Corrected root cause:** it is not "the one-shot `esp_timer` flaked".
  The whole time-interrupt system — the FreeRTOS tick (systimer, core0,
  LVL1) and esp_timer dispatch (systimer, ISR CPU0) — stops functioning
  early in every boot (death window ≈ 13–19 s). Every timeout-based wake
  dies with it (one-shot timers, bounded queue waits, socket/DNS/HTTP
  timeouts); event-driven paths survive (Wi-Fi, DHCP, SNTP first
  response, RPC over USB, UI events). The `present_te` GPIO irqs are
  edge-triggered ~60 Hz — not a storm; its overrun warnings are symptoms
  of the degraded esp_timer dispatch. No PM/tickless is enabled and no
  `esp_pm` usage exists in app/BSP/Iris. The ISR-level killer is not yet
  identified; it needs an instrumented build (tick heartbeat / task
  run-time stats) or Espressif escalation (IDF v6.2-dev-2221-g7b9cc1ac79f
  + ESP32-S31).
- **Practical consequence:** the app polls correctly while the network
  never needs a timeout, and hangs forever the moment one is required.
  Fix 1 stays in the tree (sound code, wrong layer — it cannot survive a
  dead tick) but the 20-min cadence is **not fixed**. Evidence:
  `docs/evidence/device/post-round10-boot-log.txt` (boot history A–E +
  diagnosis), screenshots `post-round10-screen-1120/1125/1252.png`.

### Round-11 addendum — skyline day/night variant swap (root cause) + experiment-1 verdict (2026-12-24)

**Skyline "night at noon" — root cause found and fixed (not the timer).**
The round-10 live-clock fix was correct, but the skyline still showed
night art at 13:00 and 14:35 local. Root cause: `frame_copy` in
`components/app_ui/src/app_weather_ui.c` inverted the `frames.bin`
variant slot. Packer contract (`tools/build_frame_blob.py`,
`VARIANTS = ("day", "night")`): slot 0 = day, slot 1 = night; the code
computed `(day ? 1 : 0)`, so daytime rendered the night sheet. Proven
three independent ways: (1) blob slot-0 frames are byte-identical to the
committed `frames/<state>_day/` PNGs; (2) sky-band palette luma measures
slot 0 bright with a yellow sun (day art) and slot 1 dark navy with a
pale moon (night art); (3) the packer and `tools/skyline_gen.py` palettes
pin the same semantics. Fixed to `(day ? 0 : 1)` and guarded by
`tests/test_skyline_blob.py` (blob geometry, byte-identity of all 320
frames vs committed sources, clear-state palette sanity, source-mapping
assertion). Lesson: the sim suite checks `day=` log flags, never pixels,
so it passed throughout; the host backend shares the controller, so sim
pixels were inverted too.

**Experiment 1 (sdkconfig) verdict: MISS.** Moving the FreeRTOS tick to
systimer LVL3 and the esp_timer ISR to CPU1 did not revive the timeout
path: the 20-min deadline (armed ~14:16 local) never fired through
14:39 (~43–44 min uptime, past the 39.75-min late-fire precedent). Both
hypotheses (ISR masking, wedged CPU0 path) remain unconfirmed; the knobs
were reverted. Next attribution step: single-variable builds (tick-only
LVL3 vs affinity-only CPU1) or an instrumented build (tick heartbeat /
runtime stats). Web research found no public ESP32-S31 tick-freeze match
and no matching master fix since the pin; the pin is held (ESP-Iris
validates exactly 7b9cc1ac + esp32s31).

**Device state:** fix build installed ~15:10 local (boot
14170982463802113173, ELF f8cd333c... exact, first cycle OK). **User
visual read CONFIRMED (2026-12-24): "It is now day and the clock is
ticking"** — DAY skyline in the afternoon AND the clock advances live.
The ticking clock also narrows the timer-death blast radius: the GSP
500 ms UI timer subsystem is alive; only the scheduler's
timeout/deadline path is dead.

## Original open questions (resolved above)

1. **Home hierarchy**: is the big clock the right hero (time largest, temp
   second, as mocked), or should the temperature be the largest element
   with the clock smaller?
2. **Details wind variants**: the spec mentions "wind compass variants" —
   should Details cycle variants in-place (tap/swipe within the page, e.g.
   compass → gusts → direction history), or is the single static compass
   shown in the mockup enough?
3. **Home tap-through**: should the AQI chip / metric row on Home be tappable
   shortcuts (AQI → Details, metrics → Details), or is Home display-only?