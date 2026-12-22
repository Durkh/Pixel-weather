#!/usr/bin/env python3
"""Live probe: why are the keyboard's bottom-row function keys not actionable?

Opens the City overlay (keyboard visible via kb_layer), then for each failing
function key: taps by NAME (full error JSON), taps by COORDINATE at the key
center (records which callbacks fire), and inspects keyboard_text.

Usage: python3 diag_fnkeys.py <report-dir>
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

# (name, center_x, center_y) from the sidecar bounds
KEYS = [
    ("onscreen_keyboard_lower_key_2_0", 49, 390),
    ("onscreen_keyboard_lower_key_2_8", 430, 390),
    ("onscreen_keyboard_lower_key_3_0", 61, 450),
    ("onscreen_keyboard_lower_key_3_1", 240, 450),
    ("onscreen_keyboard_lower_key_3_2", 419, 450),
]


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    log_path = report_dir.parent / (report_dir.name + "-fnkeys.log")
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
            kb = peer.call("inspect_object", {"name": "onscreen_keyboard"}, timeout=10)
            print("keyboard effective_visible:", kb.get("result", {}).get("effective_visible"))

            for name, cx, cy in KEYS:
                before = peer.take_notifications()
                tap = peer.call("tap_object", {"name": name, "scene": 0}, timeout=10)
                res = tap.get("result", tap.get("error"))
                peer.call("wait", {"frames": 3}, timeout=10)
                mid = peer.take_notifications()
                cbs1 = [n for n in (before + mid) if n.get("method") == "callback"]
                txt = peer.call("keyboard_text", {}, timeout=10).get("result", {}).get("text")

                before2 = peer.take_notifications()
                tap2 = peer.call("tap", {"x": cx, "y": cy}, timeout=10)
                res2 = tap2.get("result", tap2.get("error"))
                peer.call("wait", {"frames": 3}, timeout=10)
                after = peer.take_notifications()
                cbs2 = [n for n in (before2 + after) if n.get("method") == "callback"]
                txt2 = peer.call("keyboard_text", {}, timeout=10).get("result", {}).get("text")

                ov = peer.call("inspect_object", {"name": "city_overlay"}, timeout=10)
                print(f"\n== {name} @({cx},{cy})")
                print(f"  by-name : {json.dumps(res)[:400]}")
                print(f"            text={txt!r} cbs={json.dumps(cbs1)[:200]}")
                print(f"  by-coord: {json.dumps(res2)[:400]}")
                print(f"            text={txt2!r} cbs={json.dumps(cbs2)[:200]}")
                print(f"  city_visible={ov.get('result', {}).get('effective_visible')}")

            shot = str(report_dir / "diag-fnkeys.png")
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