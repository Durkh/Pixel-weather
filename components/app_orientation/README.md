# app_orientation

Keeps the square 480×480 CO5300 panel upright. A ~2 Hz task reads the BMI270
accelerometer and rotates the display (and touch, via the BSP) so the UI's up-edge
always faces the sky.

## Layout

- `include/app_orientation.h` — device-facing surface: `app_orientation_start()` /
  `app_orientation_stop()`. Thin; the composition root (`main.c`) only calls these.
- `src/pw_orientation_logic.[ch]` — **pure** decision core (no BSP/FreeRTOS/SDK):
  gravity vector → suggested rotation, with 90° hysteresis + dwell before a
  rotation is committed. Compiled directly by `tests/test_app_orientation.py`.
- `src/app_orientation.c` — device driver: IMU lifecycle, polling task, and the
  only caller of `bsp_display_set_rotation()`.

## Behaviour

- The accelerometer reads +g along the axis pointing up. The dominant in-plane axis
  (+sign) selects one of four upright edges → rotation 0/90/180/270.
- **Flat hold:** when z dominates (device nearly flat) gravity carries no in-plane
  up-edge (the 180° ambiguity), so the rotation is held rather than guessed.
- **Hysteresis:** a switch to a *new* quadrant is only accepted when the dominant
  in-plane axis is clearly tilted (`min_tilt_g`), rejecting chatter near 45°
  boundaries. Staying in the current quadrant is always allowed.
- **Dwell:** a candidate rotation must hold for `dwell_polls` consecutive polls
  (3 × 500 ms = 1.5 s) before the panel actually rotates, so a momentary tilt never
  moves the display.
- **Silent fallback:** if the IMU is unavailable, `app_orientation_start()` returns
  an error and the panel stays at its boot rotation (ROTATE_0). Never fatal.

## Hardware calibration note

The BMI270-axis → panel-edge mapping in `pw_orientation_suggest_deg()` is a
documented assumption (the simulator has no IMU, so it cannot be verified headless).
On the first board session, confirm the four upright edges rotate the right way; if
the panel counter-rotates, swap the `PW_ROTATE_90`/`PW_ROTATE_270` constants in that
one function — the hysteresis/dwell logic is unaffected.

## Tests

```sh
python3 -m pytest tests/test_app_orientation.py -v   # or: python3 tests/test_app_orientation.py
```