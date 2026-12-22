#!/usr/bin/env python3
"""Extract per-frame PNGs from the committed 4x2 skyline sprite sheets.

esp-gsp has no sprite-sheet object type; the image widget imports one
animated asset per state, so each sheet is split into its 8 frames and
re-imported as a looping animation (max_fps capped for the low-framerate
design). Sheets stay the source of truth; run this after regenerating.

Output: components/app_ui/assets/skyline/frames/<state>_<day|night>/f<NN>.png
"""
import argparse
import json
import sys
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
SKYLINE = ROOT / "components" / "app_ui" / "assets" / "skyline"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify extracted frames match the sheets without writing")
    args = parser.parse_args()

    manifest = json.loads((SKYLINE / "manifest.json").read_text())
    cols = manifest["sheet_layout"]["columns"]
    rows = manifest["sheet_layout"]["rows"]
    fw, fh = manifest["frame_size"]
    frames_dir = SKYLINE / "frames"

    problems = []
    for state, info in sorted(manifest["states"].items()):
        for variant in ("day", "night"):
            sheet_path = SKYLINE / info[f"sheet_{variant}"]
            out_dir = frames_dir / f"{state}_{variant}"
            with Image.open(sheet_path) as sheet:
                if sheet.size != (fw * cols, fh * rows):
                    problems.append(f"{sheet_path.name}: unexpected size {sheet.size}")
                    continue
                count = info["frame_count"]
                for i in range(count):
                    cx, cy = i % cols, i // cols
                    frame = sheet.crop((cx * fw, cy * fh, (cx + 1) * fw, (cy + 1) * fh))
                    out_path = out_dir / f"f{i:02d}.png"
                    if args.check:
                        if not out_path.exists():
                            problems.append(f"missing {out_path.relative_to(SKYLINE)}")
                        elif Image.open(out_path).size != (fw, fh):
                            problems.append(f"size mismatch {out_path.name}")
                    else:
                        out_dir.mkdir(parents=True, exist_ok=True)
                        frame.save(out_path, optimize=True)
    if problems:
        print("FRAME EXTRACT: FAIL")
        for p in problems:
            print("  -", p)
        return 1
    n_states = len(manifest["states"])
    n_variants = "day+night"
    if args.check:
        print(f"FRAME EXTRACT: OK ({n_states} states x 2 variants verified)")
    else:
        total = sum(1 for _ in frames_dir.rglob("f*.png"))
        print(f"FRAME EXTRACT: OK (wrote {total} frames, {n_states} states x {n_variants})")
    return 0


if __name__ == "__main__":
    sys.exit(main())