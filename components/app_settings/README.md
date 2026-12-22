# app_settings

Owns Pixel Weather's configuration storage. Two strictly separated sources:

- **Vibe shared keys (read-only).** `shared/city_code`, `shared/wifi_ssid` and
  `shared/wifi_password` are read through the public `mosaico_shared_get()` API
  (provision in Vibe Mode > Settings > Shared information); `vibe_prefs/brightness`
  (u32) is read directly from the `sysmeta` partition with a read-only handle.
  This module never writes, migrates or erases Vibe keys and never logs values.
- **App-private NVS (read-write).** Namespace `pixel_weather` in the default `nvs`
  partition holds the city-code mirror (`city_code`, written only by
  `pw_city_code_set()`), entered Wi-Fi credentials (`wifi_ssid`,
  `wifi_password`, written only by `pw_wifi_prefs_set()`) and the Auto Dim at
  Night toggle (`autodim`, u8 0/1, written only by `pw_autodim_set()`). Entered
  credentials are a fallback for devices without Vibe-provisioned shared
  configuration.

## Resolution order

- `pw_city_code_get()`: shared `city_code` first, app-private mirror second.
  Contents are returned as-is; validation belongs to the weather client
  (Task 5). Empty values count as unconfigured (`ESP_ERR_NOT_FOUND`); a stored
  value that does not fit the caller buffer returns `ESP_ERR_NVS_INVALID_LENGTH`.
- `pw_wifi_prefs_get()`: the Vibe pair when both keys exist and validate
  (SSID 1..32 bytes; password empty for an open network, 8..63 printable ASCII
  or 64 hex digits — the `app_config` rules), otherwise the app-private pair
  (SSID 1..32 bytes; password up to 64 printable ASCII bytes). An oversized or
  invalid Vibe password is never an "open network": the result is
  `ESP_ERR_NOT_FOUND` (or `ESP_ERR_INVALID_ARG` for a corrupt app-private pair).
  Failures zeroize the output; the caller owns and should clear the snapshot.
- `pw_brightness_get()`: clamps to 20..100; a missing key, wrong type or any
  read error yields the documented fallback 80 with `ESP_OK`.
- `pw_autodim_get()`: 0 (off) for a missing key, a corrupt value or any read
  error, with `ESP_OK`; `pw_autodim_set()` validates 0/1 before writing.

## Usage

Call `pw_settings_init()` once from task context after `nvs_flash_init()`
(both are idempotent; it also initializes the `sysmeta` partition for
read-only use). Every function opens its NVS handles per access and closes
them before returning — no handles are retained. Call from task context with
exclusive access to the outputs; concurrent callers share no component state.
The module performs no logging at all, so credentials cannot reach a log
stream; callers log status only.

## Tests

Host-side unit tests live in `tests/` (workspace `host_boot` pattern: the real
source compiled against stub SDK headers with a fake NVS layer that enforces
the read-only Vibe contract and handle hygiene). Run
`python3 -m pytest tests/` or `python3 tests/test_app_settings.py`; see
`tests/README.md` for the approach decision.
