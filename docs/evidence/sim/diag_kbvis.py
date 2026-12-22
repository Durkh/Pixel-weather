#!/usr/bin/env python3
"""Live probe: can the hidden root keyboard be made visible at runtime, and
do its keys type into the city field?

Holds the City overlay open, then tries several runtime visibility mechanisms
on the root keyboard (component_key 986069880), checks effective_visible after
each, and once visible taps a few named keys to record the key->character map.

Usage: python3 diag_kbvis.py <report-dir>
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

KB_KEY = 986069880          # GSP_OBJ_KEY_ONSCREEN_KEYBOARD
VISIBLE_PROPERTY_KEY = 1425709473  # "visible" property key seen on overlay/panel

CHAR_KEYS = [
    "onscreen_keyboard_lower_key_0_0", "onscreen_keyboard_lower_key_0_1",
    "onscreen_keyboard_lower_key_0_2", "onscreen_keyboard_lower_key_0_3",
    "onscreen_keyboard_lower_key_0_4", "onscreen_keyboard_lower_key_0_5",
    "onscreen_keyboard_lower_key_0_6", "onscreen_keyboard_lower_key_0_7",
    "onscreen_keyboard_lower_key_0_8", "onscreen_keyboard_lower_key_0_9",
    "onscreen_keyboard_lower_key_1_0", "onscreen_keyboard_lower_key_1_1",
    "onscreen_keyboard_lower_key_1_2", "onscreen_keyboard_lower_key_1_3",
    "onscreen_keyboard_lower_key_1_4", "onscreen_keyboard_lower_key_1_5",
    "onscreen_keyboard_lower_key_1_6", "onscreen_keyboard_lower_key_1_7",
    "onscreen_keyboard_lower_key_1_8",
    "onscreen_keyboard_lower_key_2_1", "onscreen_keyboard_lower_key_2_2",
    "onscreen_keyboard_lower_key_2_3", "onscreen_keyboard_lower_key_2_4",
    "onscreen_keyboard_lower_key_2_5", "onscreen_keyboard_lower_key_2_6",
    "onscreen_keyboard_lower_key_2_7",
]
FUNC_KEYS = [
    "onscreen_keyboard_lower_key_2_0", "onscreen_keyboard_lower_key_2_8",
    "onscreen_keyboard_lower_key_3_0", "onscreen_keyboard_lower_key_3_1",
    "onscreen_keyboard_lower_key_3_2",
]


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    log_path = report_dir.parent / (report_dir.name + "-kbvis.log")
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
        time.sleep(2.5)

        with connect("127.0.0.1", api_port) as peer:
            peer.call("subscribe", {"events": ["callback"]}, timeout=10)
            for _ in range(40):
                ov = peer.call("inspect_object", {"name": "city_overlay"}, timeout=10)
                if ov.get("result", {}).get("effective_visible") is True:
                    break
                peer.call("wait", {"frames": 5}, timeout=10)

            def kb_visible():
                r = peer.call("inspect_object", {"name": "onscreen_keyboard"}, timeout=10)
                return r.get("result", {}).get("effective_visible")

            print("keyboard visible before fix:", kb_visible())

            attempts = [
                ("set_component_i32 visible=1",
                 "set_component_i32",
                 {"component_key": KB_KEY, "property_key": VISIBLE_PROPERTY_KEY, "value": 1}),
                ("set_property hidden=false",
                 "set_property",
                 {"name": "onscreen_keyboard", "property": "hidden", "value": False}),
                ("set_property visible=true",
                 "set_property",
                 {"name": "onscreen_keyboard", "property": "visible", "value": True}),
            ]
            made_visible = False
            for label, method, params in attempts:
                r = peer.call(method, params, timeout=10)
                peer.call("wait", {"frames": 3}, timeout=10)
                vis = kb_visible()
                print(f"  {label}: reply={json.dumps(r.get('result', r.get('error')))[:160]} visible={vis}")
                if vis is True:
                    made_visible = True
                    print(f"  ==> keyboard became visible via {label}")
                    break

            if not made_visible:
                print("!! no mechanism made the keyboard visible; trying panel set_visible")
                # fall back: try the lower panel's visibility (it has a real property)
                r = peer.call("set_component_i32",
                              {"component_key": 0, "property_key": VISIBLE_PROPERTY_KEY, "value": 1},
                              timeout=10)
                print("  panel probe reply:", json.dumps(r.get("result", r.get("error")))[:160])

            print("\n### key mapping (visible keyboard)")
            for name in CHAR_KEYS:
                tap = peer.call("tap_object", {"name": name, "scene": 0}, timeout=10)
                res = tap.get("result", tap.get("error"))
                ok = isinstance(res, dict) and res.get("target_verified", res.get("code") == 0)
                peer.call("wait", {"frames": 2}, timeout=10)
                txt = peer.call("keyboard_text", {}, timeout=10)
                t = txt.get("result", {}).get("text") if "result" in txt else "?"
                print(f"  {name}: verified={ok} text={t!r}")

            print("\n### function keys (watch for onscreen_keyboard_key callback)")
            for name in FUNC_KEYS:
                before = peer.take_notifications()
                tap = peer.call("tap_object", {"name": name, "scene": 0}, timeout=10)
                res = tap.get("result", tap.get("error"))
                peer.call("wait", {"frames": 3}, timeout=10)
                txt = peer.call("keyboard_text", {}, timeout=10)
                after = peer.take_notifications()
                cbs = [n for n in (before + after) if n.get("method") == "callback"]
                ov = peer.call("inspect_object", {"name": "city_overlay"}, timeout=10)
                print(f"  {name}: result={json.dumps(res)[:120]} "
                      f"text={txt.get('result', {}).get('text')!r} "
                      f"callbacks={json.dumps(cbs)[:200]} "
                      f"city_visible={ov.get('result', {}).get('effective_visible')}")

            shot = str(report_dir / "diag-kbvis.png")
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