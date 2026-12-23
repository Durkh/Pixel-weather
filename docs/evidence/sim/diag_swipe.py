#!/usr/bin/env python3
"""Instrument the vertical-swipe pointer stream during System->Details->close.

Drives the exact probe sequence over RPC while subscribed to pointer/callback
notifications, so we can see which pointer samples the observer receives for
each drag and why a release does (or does not) trigger vertical_swipe_nav.

Usage: python3 diag_swipe.py <report-dir>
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

HOLD = HERE / "scenario-99-hold-tmp.json"


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    # run_scenario.py requires the report dir to NOT exist yet (it creates it).
    HOLD.write_text(json.dumps({
        "schema_version": 1, "timeout_seconds": 120,
        "checks": ["hold window for the swipe diagnostic"],
        "steps": [{"action": "wait", "frames": 4}, {"action": "wait", "frames": 900}],
    }))
    session_ready = threading.Event()
    api_holder = {}
    log_lines = []

    def pump(pipe):
        for line in pipe:
            log_lines.append(line)
            if line.startswith("Session:") and not session_ready.is_set():
                try:
                    session = json.loads(line[len("Session:"):])
                    api_holder["port"] = int(session["listeners"]["api"].rsplit(":", 1)[1])
                    session_ready.set()
                except Exception:
                    pass

    proc = subprocess.Popen(
        [sys.executable, str(HERE / "run_scenario.py"), str(HOLD), str(report_dir)],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
    )
    threading.Thread(target=pump, args=(proc.stdout,), daemon=True).start()
    try:
        if not session_ready.wait(timeout=90):
            print("no Session line; backend/bridge did not start")
            print("--- collected output ---")
            for line in log_lines[-40:]:
                print(line, end="")
            return 1
        api_port = api_holder["port"]
        print(f"api endpoint: tcp://127.0.0.1:{api_port}")
        time.sleep(2.0)
        with connect("127.0.0.1", api_port) as peer:
            peer.call("subscribe", {"events": ["callback", "pointer", "log"]}, timeout=10)

            def drain(label):
                notes = peer.take_notifications()
                for note in notes:
                    m = note.get("method")
                    p = note.get("params", {})
                    if m == "pointer":
                        print(f"  [{label}] POINTER {json.dumps(p)[:160]}")
                    elif m == "callback":
                        print(f"  [{label}] CALLBACK {json.dumps(p)[:160]}")
                    elif m == "log":
                        txt = str(p.get("text", p))[:120]
                        if any(k in txt for k in ("swipe", "overlay", "page", "weather_backend")):
                            print(f"  [{label}] LOG {txt}")

            def drag(x1, y1, x2, y2, label):
                print(f"\n### {label}: drag ({x1},{y1})->({x2},{y2})")
                peer.take_notifications()
                r = peer.call("drag", {"x1": x1, "y1": y1, "x2": x2, "y2": y2}, timeout=10)
                print(f"    drag result: {json.dumps(r.get('result', r.get('error')))[:120]}")
                peer.call("wait", {"frames": 6}, timeout=10)
                drain(label)

            def state(label):
                out = {}
                for nm in ("details", "system", "home_page"):
                    try:
                        out[nm] = peer.call("inspect_object", {"name": nm}, timeout=5).get("effective_visible")
                    except Exception as e:
                        out[nm] = f"err {e}"
                print(f"  [{label}] state: {json.dumps(out)}")

            time.sleep(1.0)
            drain("boot")
            state("boot")
            # Home -> System (swipe down)
            drag(240, 140, 240, 340, "home->system")
            state("after-down-1")
            # System -> Details (swipe up)
            drag(240, 340, 240, 140, "system->details")
            state("after-up")
            # Details -> close (swipe down)  <-- the failing gesture
            drag(240, 140, 240, 340, "details->close")
            state("after-down-2")
            # repeat once more to see if it is a one-shot state issue
            drag(240, 140, 240, 340, "details->close-repeat")
            state("after-down-3")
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