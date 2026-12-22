#!/usr/bin/env python3
"""Run one sim_bridge scenario for pixel_weather using the workspace tool pins.

Mirrors mosaico-tools' gsp-sim wrapper invocation (same --project backend
directory, --component-dir, --gspc, --host, --build-dir) and adds the
scenario/report flags the product wrapper does not expose yet.

Usage: python3 run_scenario.py <scenario.json> <report-dir>
"""
from __future__ import annotations

import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[5]
TOOLS = REPO / "submodule/esp-mosaico-utils/mosaico-tools/tools/gsp-sim"
sys.path.insert(0, str(TOOLS))
from fetch_gspc import resolve_gsp_root, resolve_gspc, resolve_sim  # noqa: E402

PROJECT = REPO / "projects/pixel_weather"


def main() -> int:
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    scenario = Path(sys.argv[1]).resolve()
    report_dir = Path(sys.argv[2]).resolve()
    gsp_root = resolve_gsp_root(project_dir=PROJECT)
    command = [
        sys.executable,
        str(gsp_root / "tools" / "sim_bridge" / "run.py"),
        "--project", str(PROJECT / "components" / "app_ui" / "host"),
        "--component-dir", str(gsp_root),
        "--gspc", str(resolve_gspc(gsp_root=gsp_root, project_dir=PROJECT)),
        "--host", str(resolve_sim(gsp_root=gsp_root)),
        "--build-dir", str(PROJECT / "build-sim"),
        "--headless",
        "--scenario", str(scenario),
        "--report-dir", str(report_dir),
    ]
    return subprocess.call(command)


if __name__ == "__main__":
    raise SystemExit(main())