#!/usr/bin/env python3
"""run_scenario.py with a sim_host --instance-slots override.

Usage: python3 run_scenario_slots.py <scenario.json> <report-dir>
"""
from __future__ import annotations

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent          # .../pixel_weather/docs/evidence/sim
PROJECT = HERE.parents[2]                        # .../pixel_weather
REPO = PROJECT.parents[1]                        # workspace root
TOOLS = REPO / "submodule/esp-mosaico-utils/mosaico-tools/tools/gsp-sim"
sys.path.insert(0, str(TOOLS))
from fetch_gspc import resolve_gsp_root, resolve_gspc, resolve_sim  # noqa: E402

gsp_root = resolve_gsp_root(project_dir=PROJECT)
sys.path.insert(0, str(gsp_root / "tools" / "sim_bridge"))
import run as runmod  # noqa: E402

_orig_host_command = runmod.host_command


def _patched(host, manifest, args, ready, *, loader_supported=True):
    command = _orig_host_command(host, manifest, args, ready, loader_supported=loader_supported)
    command += ["--instance-slots", "32"]
    return command


runmod.host_command = _patched

if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    sys.argv = ["run.py",
                "--project", str(PROJECT / "components" / "app_ui" / "host"),
                "--component-dir", str(gsp_root),
                "--gspc", str(resolve_gspc(gsp_root=gsp_root, project_dir=PROJECT)),
                "--host", str(resolve_sim(gsp_root=gsp_root)),
                "--build-dir", str(PROJECT / "build-sim"),
                "--headless",
                "--scenario", str(Path(sys.argv[1]).resolve()),
                "--report-dir", str(Path(sys.argv[2]).resolve())]
    raise SystemExit(runmod.main())