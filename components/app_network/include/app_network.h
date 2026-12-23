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

/* SSID of the network the station is associated with, copied into `out`
 * (NUL-terminated, at most `cap` bytes). Empty string when disconnected or
 * no connection was attempted. Display-only (the System page Wi-Fi row);
 * never logs the value. Safe to call from any task. */
void pw_net_ssid_get(char *out, size_t cap);

/* pw_net_connect plus a bounded wait for the IP event (100 ms poll steps,
 * PW_NET_CONNECT_TIMEOUT_MS cap). On timeout the pending connection attempt
 * is cancelled and ESP_ERR_TIMEOUT is returned. Task context only (blocks).
 * Signature-compatible with the scheduler ops' wifi_connect field. */
esp_err_t pw_net_connect_blocking(const char *ssid, const char *password);

/* Latest Wi-Fi scan results, for the Wi-Fi overlay list (Task 7).
 *
 * pw_net_scan_start() must run AFTER pw_net_connect_blocking() failed or
 * returned already (a station cannot scan while associated; the scan is
 * cancelled automatically when a connection succeeds). Results arrive
 * asynchronously via WIFI_EVENT_SCAN_DONE; poll pw_net_scan_copy() from the
 * UI task (it returns ESP_ERR_INVALID_STATE until a scan has completed).
 *
 * A scan result is the driver's raw record: SSID as broadcast, Rssi as
 * reported, authmode as scanned. The UI renders SSID + signal bars; the
 * connect path passes the raw SSID/password pair straight to
 * pw_net_connect_blocking(). */
#define PW_NET_SCAN_MAX 12

typedef struct {
    char ssid[PW_NET_SSID_MAX];
    int8_t rssi;         /* dBm; negative. */
    uint8_t authmode;    /* wifi_auth_mode_t */
} pw_net_scan_result_t;

/* Request an async scan (task context; ESP_ERR_INVALID_STATE before init).
 * Returns ESP_ERR_INVALID_ARG when called while the station is connected. */
esp_err_t pw_net_scan_start(void);

/* Copy up to `cap` cached results into `out`; returns ESP_ERR_INVALID_STATE
 * until a scan has completed, otherwise the number of entries written
 * (sorted by descending RSSI). */
size_t pw_net_scan_copy(pw_net_scan_result_t *out, size_t cap);

/* Monotonic counter incremented on every completed scan, including scans that
 * found zero networks. Cheap and synchronized, so the UI task polls it to
 * detect a NEW scan result: read it just before pw_net_scan_start(), then
 * refresh when it changes. The value itself is opaque (wrap is benign). */
uint32_t pw_net_scan_generation(void);

#ifdef __cplusplus
}
#endif