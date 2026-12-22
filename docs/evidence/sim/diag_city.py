#!/usr/bin/env python3
"""Live probe: hold the sim with the City overlay open, drive the shared
onscreen keyboard, and record the key->character mapping plus the DONE key.

Launches run_scenario.py with scenario-5-city-hold.json, waits for the
Session line, then over the API channel:
  * confirms city_overlay + onscreen_keyboard are visible,
  * taps a set of named keyboard keys and reads keyboard_text after each,
  * subscribes to callbacks to identify which key fires onscreen_keyboard_key.

All subprocess output is captured to <report-dir>-city.log.

Usage: python3 diag_city.py <report-dir>
"""
from __future__ import annotations

import json
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
SIM_BRIDGE = Path(
    "/home/ekank/Documents/mosaico/weather/projects/pixel_weather"
    "/managed_components/espressif__esp-gsp/tools/sim_bridge"
)
sys.path.insert(0, str(SIM_BRIDGE))
from rpc_client import connect  # noqa: E402

# Named keys to probe: first rows of the lower (letters) panel plus the
# bottom-row function candidates. Row0 = QWERTYUIOP, row1 = ASDFGHJKL.
CHAR_KEYS = [
    "onscreen_keyboard_lower_key_0_0", "onscreen_keyboard_lower_key_0_1",
    "onscreen_keyboard_lower_key_0_2", "onscreen_keyboard_lower_key_0_3",
    "onscreen_keyboard_lower_key_0_4",
    "onscreen_keyboard_lower_key_1_0", "onscreen_keyboard_lower_key_1_1",
    "onscreen_keyboard_lower_key_1_2",
    "onscreen_keyboard_lower_key_2_1", "onscreen_keyboard_lower_key_2_2",
]
FUNC_KEYS = [
    "onscreen_keyboard_lower_key_2_0", "onscreen_keyboard_lower_key_2_8",
    "onscreen_keyboard_lower_key_3_0", "onscreen_keyboard_lower_key_3_2",
]


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    log_path = report_dir.parent / (report_dir.name + "-city.log")
    log = open(log_path, "w")
    session_ready = threading.Event()
    api_holder = {}

    def pump(pipe):
        for line in pipe:
            log.write(line)
            log.flush()
            if line.startswith("Session:") and not session_ready.is_set():
                try:
                    session = json.loads(line[len("Session:"):])
                    api_holder["port"] = int(session["listeners"]["api"].rsplit(":", 1)[1])
                    session_ready.set()
                except Exception:
                    pass
        log.close()

    proc = subprocess.Popen(
        [sys.executable, str(HERE / "run_scenario.py"),
         str(HERE / "scenario-5-city-hold.json"), str(report_dir)],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
    )
    threading.Thread(target=pump, args=(proc.stdout,), daemon=True).start()
    try:
        if not session_ready.wait(timeout=90):
            print("no Session line; backend/bridge did not start")
            return 1
        api_port = api_holder["port"]
        print(f"api endpoint: tcp://127.0.0.1:{api_port}")
        time.sleep(2.5)  # let the scenario reach the city-overlay hold

        with connect("127.0.0.1", api_port) as peer:
            peer.call("subscribe", {"events": ["callback"]}, timeout=10)
            caps = peer.call("capabilities", {}, timeout=10)
            print("\n### capabilities")
            print(json.dumps(caps.get("result", caps.get("error")), indent=1)[:900])

            # Wait until the city overlay is actually visible.
            for _ in range(40):
                ov = peer.call("inspect_object", {"name": "city_overlay"}, timeout=10)
                if ov.get("result", {}).get("effective_visible") is True:
                    break
                peer.call("wait", {"frames": 5}, timeout=10)
            print("\n### city_overlay inspect:", json.dumps(ov.get("result", ov.get("error")))[:300])

            kb = peer.call("inspect_object", {"name": "onscreen_keyboard"}, timeout=10)
            print("### onscreen_keyboard inspect:", json.dumps(kb.get("result", kb.get("error")))[:400])

            base = peer.call("keyboard_text", {}, timeout=10)
            print("### keyboard_text baseline:", json.dumps(base.get("result", base.get("error"))))

            def read_text(label):
                peer.call("wait", {"frames": 3}, timeout=10)
                r = peer.call("keyboard_text", {}, timeout=10)
                txt = r.get("result", {}).get("text") if "result" in r else r.get("error")
                print(f"  text after {label}: {txt!r}")
                return txt

            print("\n### character-key discovery (tap by name, read text)")
            for name in CHAR_KEYS:
                tap = peer.call("tap_object", {"name": name, "scene": 0}, timeout=10)
                res = tap.get("result", tap.get("error"))
                verified = res.get("target_verified") if isinstance(res, dict) else None
                print(f"tap {name}: verified={verified} result={json.dumps(res)[:160]}")
                read_text(name)

            print("\n### callback drain (chars should NOT fire callbacks)")
            notes = peer.take_notifications()
            print("  notifications:", json.dumps(notes)[:400])

            print("\n### function-key discovery (find DONE / onscreen_keyboard_key)")
            for name in FUNC_KEYS:
                before = peer.take_notifications()
                tap = peer.call("tap_object", {"name": name, "scene": 0}, timeout=10)
                res = tap.get("result", tap.get("error"))
                print(f"\ntap {name}: result={json.dumps(res)[:160]}")
                peer.call("wait", {"frames": 3}, timeout=10)
                txt = peer.call("keyboard_text", {}, timeout=10)
                print("  text:", json.dumps(txt.get("result", txt.get("error")))[:160])
                after = peer.take_notifications()
                cbs = [n for n in (before + after) if n.get("method") == "callback"]
                print("  callbacks:", json.dumps(cbs)[:300])
                ov = peer.call("inspect_object", {"name": "city_overlay"}, timeout=10)
                print("  city_overlay visible:", ov.get("result", {}).get("effective_visible"))

            shot = str(report_dir / "diag-city-probe.png")
            peer.call("screenshot", {"path": shot, "format": "png"}, timeout=10)
            print("\nscreenshot:", shot)
        return 0
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=15)
        except subprocess.TimeoutExpired:
            proc.kill()
        time.sleep(0.5)


if __name__ == "__main__":
    raise SystemExit(main())