#!/usr/bin/env python3
"""Launch the sim_bridge_media example and hit_test its dynamic feed list.

Usage: python3 diag_media.py
"""
from __future__ import annotations

import json
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[2]
REPO = PROJECT.parents[1]
GSP_ROOT = PROJECT / "managed_components/espressif__esp-gsp"
sys.path.insert(0, str(REPO / "submodule/esp-mosaico-utils/mosaico-tools/tools/gsp-sim"))
from fetch_gspc import resolve_gspc, resolve_sim  # noqa: E402

sys.path.insert(0, str(GSP_ROOT / "tools" / "sim_bridge"))
from rpc_client import connect  # noqa: E402

BUILD = HERE / "media-build"


def main() -> int:
    log_path = HERE / "media-diag.log"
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

    command = [sys.executable, str(GSP_ROOT / "tools" / "sim_bridge" / "run.py"),
               "--project", str(GSP_ROOT / "examples" / "usage" / "sim_bridge_media" / "pc"),
               "--component-dir", str(GSP_ROOT),
               "--gspc", str(resolve_gspc(gsp_root=GSP_ROOT, project_dir=PROJECT)),
               "--host", str(resolve_sim(gsp_root=GSP_ROOT)),
               "--build-dir", str(BUILD),
               "--headless", "--duration", "45", "--api-port", "8266"]
    proc = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, bufsize=1)
    threading.Thread(target=pump, args=(proc.stdout,), daemon=True).start()
    try:
        if not session_ready.wait(timeout=120):
            print("no Session line; media example did not start")
            return 1
        api_port = api_holder["port"]
        print(f"api endpoint: tcp://127.0.0.1:{api_port}")
        time.sleep(2.0)
        probes = [
            ("hit_test feed row0", {"x": 100, "y": 40}),
            ("hit_test feed row1", {"x": 100, "y": 84}),
            ("hit_test feed row6", {"x": 100, "y": 280}),
            ("inspect_object feed", {"name": "feed"}),
        ]
        with connect("127.0.0.1", api_port) as peer:
            for label, params in probes:
                reply = peer.call(*(("hit_test" if "hit_test" in label else "inspect_object"), params), timeout=10)
                print(f"\n### {label} {params}")
                print(json.dumps(reply.get("result", reply.get("error")), indent=1)[:1500])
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