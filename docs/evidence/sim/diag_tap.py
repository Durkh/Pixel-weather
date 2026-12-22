#!/usr/bin/env python3
"""Observe runtime behavior of raw taps over the Wi-Fi scan list.

Usage: python3 diag_tap.py <new-report-dir>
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


def main() -> int:
    report_dir = Path(sys.argv[1]).resolve()
    log_path = report_dir.parent / (report_dir.name + "-tap.log")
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
        time.sleep(2.0)
        with connect("127.0.0.1", api_port) as peer:
            peer.call("subscribe", {"events": ["callback", "pointer", "log"]}, timeout=10)
            attempts = [
                ("tap raw compiled-center", {"x": 240, "y": 134}),
                ("tap raw row0 top", {"x": 240, "y": 100}),
                ("tap raw row1", {"x": 240, "y": 154}),
            ]
            for label, params in attempts:
                peer.take_notifications()
                reply = peer.call("tap", params, timeout=10)
                print(f"\n### {label} {params} -> {json.dumps(reply.get('result', reply.get('error')))}")
                peer.call("wait", {"frames": 5}, timeout=10)
                notes = peer.take_notifications()
                for note in notes:
                    if note.get("method") in ("callback", "pointer", "log"):
                        print("   note:", json.dumps(note["params"])[:300])
            # tap_object with instance/epoch/list/item guesses from hit_test shape
            peer.take_notifications()
            reply = peer.call("tap_object", {"name": "wifi_scan", "require_verified": True}, timeout=10)
            print(f"\n### tap_object require_verified -> {json.dumps(reply.get('result', reply.get('error')))[:400]}")
            peer.call("wait", {"frames": 3}, timeout=10)
            for note in peer.take_notifications():
                if note.get("method") in ("callback", "pointer", "log"):
                    print("   note:", json.dumps(note["params"])[:300])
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