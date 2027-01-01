# app_network

Minimal Wi-Fi station networking for Pixel Weather (Task 6).

## Responsibilities

- Brings up ESP-TCP/IP (`esp_netif`), the default event loop and the Wi-Fi
  driver in station mode (`pw_net_init`, idempotent).
- Starts connections from credentials handed in by the caller
  (`pw_net_connect` async, `pw_net_connect_blocking` = connect + bounded wait
  for the IP event). The signature of `pw_net_connect_blocking` matches the
  scheduler ops' `wifi_connect` field, so `main` wires it directly.
- Tracks connection state (`pw_net_is_connected`): set on
  `IP_EVENT_STA_GOT_IP`, cleared on station disconnect / IP loss.
- Starts SNTP on the first IP so `time()` reflects NTP for the scheduler's
  day/night computation and snapshot timestamps.

- Runs asynchronous scans even while connected. The event loop publishes
  sorted records for the UI to copy. Selecting a new network only disconnects
  the previous one when the worker starts the requested connection.

## Non-responsibilities

- **No credential storage.** Wi-Fi config storage is RAM-only; credentials
  come from `app_settings` (Vibe shared keys are read-only; app-entered pairs
  live in the app-private NVS namespace). Nothing is ever logged.
- No provisioning UI, no reconnect policy — the poll scheduler
  retries on its own cadence and reconnects from the current prefs each cycle.

## Dependencies

`esp_event`, `esp_netif`, `esp_wifi`, `esp_timer`, `lwip` (SNTP), `log`.
Depended on by `main` and `app_ui` (the scheduler consumes it through injected ops,
so `app_weather` has no sibling dependency).

## Minimal usage

```c
ESP_ERROR_CHECK(pw_net_init());
ESP_ERROR_CHECK(pw_net_connect_blocking("MySSID", "password")); /* "" = open */
if (pw_net_is_connected()) { /* ... */ }
```