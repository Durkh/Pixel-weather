#!/usr/bin/env python3
"""Live probe: hold the sim with the Wi-Fi overlay open, inspect list runtime state.

Launches run_scenario.py with a hold scenario, waits for the Session line,
then queries hit_test / inspect_object / query_geometry over the API channel.
All subprocess output is captured to <report-dir>-live.log.

Usage: python3 diag_live.py <report-dir>
"""
from __future__ import annotations

import json
import re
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


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    log_path = report_dir.parent / (report_dir.name + "-live.log")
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
         str(HERE / "scenario-4-live-hold.json"), str(report_dir)],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1,
    )
    threading.Thread(target=pump, args=(proc.stdout,), daemon=True).start()
    try:
        if not session_ready.wait(timeout=90):
            print("no Session line; backend/bridge did not start")
            return 1
        api_port = api_holder["port"]
        print(f"api endpoint: tcp://127.0.0.1:{api_port}")
        time.sleep(2.0)  # let the scenario reach the hold wait
        shot = str(report_dir / "diag-live-probe.png")
        probes = [
            ("hit_test", {"x": 240, "y": 110}),
            ("hit_test", {"x": 240, "y": 154}),
            ("hit_test", {"x": 404, "y": 43}),
            ("hit_test", {"x": 286, "y": 433}),
            ("get_property", {"name": "wifi_scan", "property": "selected"}),
            ("screenshot", {"path": shot, "format": "png"}),
        ]
        with connect("127.0.0.1", api_port) as peer:
            for method, params in probes:
                reply = peer.call(method, params, timeout=10)
                print(f"\n### {method} {params}")
                print(json.dumps(reply.get("result", reply.get("error")), indent=1)[:2200])
            # second round after a delay: do rows materialize later?
            call_wait = peer.call("wait", {"frames": 60}, timeout=10)
            print("\n### wait 60 frames:", json.dumps(call_wait.get("result", call_wait.get("error"))))
            reply = peer.call("hit_test", {"x": 240, "y": 110}, timeout=10)
            print("\n### hit_test (after wait) {'x': 240, 'y': 110}")
            print(json.dumps(reply.get("result", reply.get("error")), indent=1)[:2200])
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