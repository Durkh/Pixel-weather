# app_weather

Open-Meteo data client and poll scheduler for Pixel Weather.

## Responsibilities

- **Geocoding/forecast client** (`pw_geo.c`, `pw_forecast.c`, `pw_parse.c`,
  `pw_state.c`, transport in `pw_http.c`): resolves a city code (geocoding id,
  `lat,lng` or Brazil-prioritized name search) to a `pw_location_t`, fetches
  current + hourly + daily + air-quality in one `pw_weather_snapshot_t`,
  maps WMO codes to skyline states, and persists/loads the last-good snapshot
  in the app-private NVS namespace `pixel_weather`. See `include/app_weather.h`
  for the full contracts; host tests in `tests/` pin them.
- **Poll scheduler** (`pw_scheduler.c` core + `pw_scheduler_task.c` device
  glue): the app runtime state machine
  `IDLE -> NEEDS_WIFI -> NEEDS_CITY -> RESOLVING -> POLLING -> STALE` with
  20-minute polling, exponential backoff (5 min start, capped 60 min) on
  failure while the last-good cache stays on screen (STALE), boot routing,
  and day/night (`is_day`) computed from the snapshot's `utc_offset_seconds`
  at the NTP-synced clock — never the device UTC hour. See
  `include/app_scheduler.h`.

## Design constraints

- The scheduler core is **pure logic**: all outside-world operations arrive
  through the injected `pw_scheduler_ops_t` table, so host tests drive it
  with a virtual clock (`tests/test_app_scheduler.py`). The device glue adds
  a worker task (blocking network cycles never run in timer context) and a
  one-shot `esp_timer` armed from the published retry delay; `esp_timer` is
  monotonic, so the cadence is stable across NTP clock jumps.
- **No logging anywhere in this component** (pinned by
  `tests/test_app_weather.py` / `tests/test_app_scheduler.py`): request URLs
  can carry city names. State logging belongs to the caller's notify
  callback (`main.c`).
- The core allocates nothing and keeps no globals; the instance is owned by
  the caller (the glue holds one static instance).

## Dependencies

- Public: `esp_common`, `app_settings` (the scheduler ops contract carries
  `pw_wifi_prefs_t`).
- Private: `esp_http_client`, `nvs_flash`, `esp_timer`, `freertos` (glue only).
- Depended on by `main` only. Wi-Fi and settings reach the scheduler through
  `main`-wired ops, so there is no sibling dependency on `app_network`.

## Minimal usage (device)

```c
/* main wires every dependency (see main/main.c): */
const esp_err_t err = pw_scheduler_task_start(&ops, my_notify, NULL);
/* UI binds via pw_scheduler_get_state/_get_snapshot/_get_is_day/... */
```