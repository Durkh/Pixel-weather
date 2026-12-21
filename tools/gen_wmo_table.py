#!/usr/bin/env python3
"""Generate components/app_weather/src/pw_wmo_table.h from the committed
skyline manifest (Task 4's source of truth for wmo->state mapping).

The manifest is the authority: each state's `wmo_codes` list becomes one row
of the generated table, and `haze` (empty wmo_codes) is reached through the
low-visibility rule in pw_weather_state_from_code(), never the table.

The generator also verifies that the pw_state_id_t enumerators in
components/app_weather/include/app_weather.h match the manifest's state keys
in order (key "partly_cloudy" -> PW_STATE_PARTLY_CLOUDY), so renaming or
reordering manifest states fails loudly instead of drifting silently.

Usage:
    python3 tools/gen_wmo_table.py           # write the generated header
    python3 tools/gen_wmo_table.py --check   # verify the committed header
                                             # matches (exit 1 on drift)
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

PROJECT_ROOT = Path(__file__).resolve().parents[1]
MANIFEST = PROJECT_ROOT / "components" / "app_ui" / "assets" / "skyline" / "manifest.json"
PUBLIC_HEADER = PROJECT_ROOT / "components" / "app_weather" / "include" / "app_weather.h"
OUTPUT = PROJECT_ROOT / "components" / "app_weather" / "src" / "pw_wmo_table.h"

HEADER_TEMPLATE = """\
/* GENERATED FILE - DO NOT EDIT.
 * Produced by tools/gen_wmo_table.py from
 * components/app_ui/assets/skyline/manifest.json (the source of truth for
 * the wmo->state mapping). Regenerate with `python3 tools/gen_wmo_table.py`;
 * tests/test_app_weather.py re-runs the generator and diffs this file. */
#pragma once

#include "app_weather.h"

/* Manifest state keys in pw_state_id_t order (Task 7 composes asset paths
 * from these names plus the day/night variant). */
static const char *const PW_STATE_NAMES[PW_STATE_COUNT] = {
__NAMES__
};

/* WMO interpretation code -> skyline state, derived from each manifest
 * state's `wmo_codes`. States with an empty list (only `haze`) contribute
 * no rows. */
typedef struct {
    int16_t wmo_code;
    pw_state_id_t state;
} pw_wmo_mapping_t;

static const pw_wmo_mapping_t PW_WMO_MAPPINGS[] = {
__MAPPINGS__
};

#define PW_WMO_MAPPING_COUNT ((int)(sizeof(PW_WMO_MAPPINGS) / sizeof(PW_WMO_MAPPINGS[0])))

/* The manifest and the public enum must stay in lockstep. */
_Static_assert(PW_WMO_MAPPING_COUNT > 0, "empty wmo mapping table");
"""

ENUM_RE = re.compile(r"typedef enum\s*\{(.*?)\}\s*pw_state_id_t\s*;", re.DOTALL)
ENUMERATOR_RE = re.compile(r"\b(PW_STATE_[A-Z0-9_]+)\b")


def enumerator_for(state_key: str) -> str:
    return "PW_STATE_" + state_key.upper()


def read_enum_names() -> list[str]:
    text = PUBLIC_HEADER.read_text(encoding="utf-8")
    match = ENUM_RE.search(text)
    if match is None:
        sys.exit(f"error: cannot find pw_state_id_t enum in {PUBLIC_HEADER}")
    names = [m.group(1) for m in ENUMERATOR_RE.finditer(match.group(1))]
    return [n for n in names if n != "PW_STATE_COUNT"]


def render(manifest: dict) -> str:
    states = manifest.get("states")
    if not isinstance(states, dict) or not states:
        sys.exit("error: manifest has no states")
    keys = list(states.keys())

    enum_names = read_enum_names()
    expected = [enumerator_for(k) for k in keys]
    if enum_names != expected:
        sys.exit(
            "error: pw_state_id_t enum drifted from the manifest.\n"
            f"  manifest order: {expected}\n"
            f"  header order:   {enum_names}\n"
            "Update the enum in components/app_weather/include/app_weather.h "
            "to match the manifest keys in order."
        )

    names_lines = [f'    "{key}",' for key in keys]
    mapping_lines: list[str] = []
    seen_codes: dict[int, str] = {}
    for key in keys:
        state = states[key]
        codes = state.get("wmo_codes", [])
        if not isinstance(codes, list):
            sys.exit(f"error: state {key!r} has a non-list wmo_codes")
        enumerator = enumerator_for(key)
        for code in sorted(codes):
            if not isinstance(code, int) or isinstance(code, bool):
                sys.exit(f"error: state {key!r} has a non-integer wmo code {code!r}")
            if code in seen_codes:
                sys.exit(
                    f"error: wmo code {code} claimed by both {seen_codes[code]!r} and {key!r}"
                )
            seen_codes[code] = key
            mapping_lines.append(f"    {{{code}, {enumerator}}},")
    if not mapping_lines:
        sys.exit("error: manifest produced an empty mapping table")
    return (HEADER_TEMPLATE.replace("__NAMES__", "\n".join(names_lines))
            .replace("__MAPPINGS__", "\n".join(mapping_lines)))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed header instead of writing it")
    args = parser.parse_args()

    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    rendered = render(manifest)
    if args.check:
        committed = OUTPUT.read_text(encoding="utf-8") if OUTPUT.exists() else None
        if committed != rendered:
            sys.exit(
                f"error: {OUTPUT.relative_to(PROJECT_ROOT)} is stale; "
                "run `python3 tools/gen_wmo_table.py`"
            )
        print(f"OK: {OUTPUT.name} matches the manifest "
              f"({len(manifest['states'])} states, enum order verified)")
        return 0
    OUTPUT.write_text(rendered, encoding="utf-8")
    print(f"wrote {OUTPUT.relative_to(PROJECT_ROOT)} "
          f"({len(manifest['states'])} states, enum order verified)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())