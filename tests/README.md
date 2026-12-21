# Host-side tests

## Approach decision (Task 3)

The settings module touches NVS directly (`nvs_open`/`nvs_get_str`/`nvs_get_u32`/
`nvs_set_str`/`nvs_commit`) and the Vibe `shared` API. The GSP sim's native
backend has no device NVS — the template's own guidance is to "supply explicit
test values at the platform boundary" — so sim-injected snapshots would only
re-create a storage stub inside the sim backend, without exercising the real
module source. Instead these tests follow the established workspace pattern in
`submodule/esp-mosaico-utils/mosaico-tools/tests/host_boot/`: a pytest driver
compiles the **real** `components/app_settings/src/app_settings.c` against stub
SDK headers (`tests/host/sdk.h`) with `-Wall -Wextra -Werror` and runs native
assertions.

The fake NVS layer additionally enforces the module's storage contract at
runtime:

- Vibe namespaces (`shared`, `vibe_prefs`) can only be opened read-only from
  the `sysmeta` partition — any write attempt trips an assert.
- Only the app-private `pixel_weather` namespace is writable, in the default
  `nvs` partition.
- Every opened handle must be closed before each test ends (no leaks).
- Error values match the pinned ESP-IDF so `ESP_ERR_NOT_FOUND` (0x105) and
  `ESP_ERR_NVS_NOT_FOUND` (0x1102) are distinguishable.

## Running

```sh
# With pytest (workspace CI pattern; venv optional):
python3 -m pytest tests/ -v

# Or standalone, no dependencies:
python3 tests/test_app_settings.py
```

A project-local virtualenv works too (`.venv*/` is gitignored):

```sh
python3 -m venv .venv-test && .venv-test/bin/pip install "pytest>=8,<9"
.venv-test/bin/python -m pytest tests/ -v
```

## Layout

- `test_app_settings.py` — driver: writes stub headers, compiles, runs, checks
  the five brief-mandated cases appear in the output; also asserts the module
  source contains no logging (passwords must never reach a log stream).
- `host/sdk.h` — stub ESP-IDF types, exact pinned error values, fake NVS store.
- `host/app_settings_host_test.c` — fake SDK implementations (NVS, Mbed TLS
  zeroize, `mosaico_shared_get` mirroring the pinned recovery component) plus
  the test cases; prints `PASS <case>` per test.

Later tasks (5: weather parsing fixtures, 6: scheduler) should extend this
directory following the same driver/fixture split.
