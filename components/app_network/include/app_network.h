// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Minimal Wi-Fi station networking for Pixel Weather (Task 6).
 *
 * Responsibilities: bring up the ESP-TCP/IP + Wi-Fi driver stack, connect the
 * station from credentials supplied by the caller (app_settings resolves
 * Vibe-shared or app-entered pairs), track the got-IP/disconnected state and
 * start SNTP once an IP exists so time(NULL) reflects NTP. This component
 * never stores credentials and never touches Vibe NVS keys.
 *
 * Threading: pw_net_init/pw_net_connect are task-context calls; the
 * connection state is updated from the Wi-Fi/IP event callbacks and read
 * safely from any task (single bool). */

/* Longest SSID the station accepts (bytes incl. NUL), matching IEEE 802.11
 * and the app_settings contract. */
#define PW_NET_SSID_MAX 33

/* Blocking connect timeout used by pw_net_connect_blocking(). */
#define PW_NET_CONNECT_TIMEOUT_MS 20000

/* Initialize netif, the default event loop and the Wi-Fi driver in station
 * mode, and register the Wi-Fi/IP event handlers. Idempotent: later calls
 * return ESP_OK. Never starts a connection by itself. */
esp_err_t pw_net_init(void);

/* Start an async station connection to `ssid` (empty `password` = open
 * network). Returns ESP_OK when the connection attempt was handed to the
 * driver; the outcome arrives via events (pw_net_is_connected) or
 * pw_net_connect_blocking. Credentials are copied into the driver config and
 * never logged or persisted by this module (RAM-only Wi-Fi storage). */
esp_err_t pw_net_connect(const char *ssid, const char *password);

/* True from IP_EVENT_STA_GOT_IP until the station disconnects or loses its
 * IP. Safe to call from any task. */
bool pw_net_is_connected(void);

/* pw_net_connect plus a bounded wait for the IP event (100 ms poll steps,
 * PW_NET_CONNECT_TIMEOUT_MS cap). On timeout the pending connection attempt
 * is cancelled and ESP_ERR_TIMEOUT is returned. Task context only (blocks).
 * Signature-compatible with the scheduler ops' wifi_connect field. */
esp_err_t pw_net_connect_blocking(const char *ssid, const char *password);

#ifdef __cplusplus
}
#endif