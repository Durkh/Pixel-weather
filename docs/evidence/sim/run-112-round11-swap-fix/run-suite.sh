#!/usr/bin/env bash
# Round-11 skyline variant-swap fix validation run (frame_copy day->slot 0).. Each scenario gets a NEW report dir.
# Env facts (carried from round 9): scenario-9 needs PW_SIM_HOUR=23;
# scenario-7-stale seeds the stale state (PW_SIM_STALE=1); scenario-7b must
# run WITHOUT PW_SIM_STALE (it asserts the healthy scheduler).
set -u
cd /home/ekank/Documents/mosaico/weather
export PATH="$HOME/.espressif/tools/cmake/4.0.3/bin:$HOME/.espressif/tools/ninja/1.12.1:$PATH"
GSP=projects/pixel_weather/managed_components/espressif__esp-gsp
GSPC=/home/ekank/.espressif/esp-gsp-tools/gspc/v0.13.0/linux-x86_64/bin/gspc
HOST=/home/ekank/.espressif/esp-gsp-tools/sim/v1.12.1/linux-x86_64/bin/sim
SIM=projects/pixel_weather/docs/evidence/sim
PASS=0; FAIL=0; FAILED_NAMES=""

run_scenario() { # $1=scenario path, $2=env assignment prefix ("" for none)
    local scenario="$1"; local env="$2"
    local name; name=$(basename "$scenario" .json)
    local report="$SIM/run-112-round11-swap-fix/$name"
    if env $env python3 "$GSP/tools/sim_bridge/run.py" \
        --project projects/pixel_weather/components/app_ui/host \
        --component-dir "$GSP" --gspc "$GSPC" --host "$HOST" \
        --build-dir projects/pixel_weather/build-sim \
        --scenario "$scenario" --report-dir "$report" --headless \
        > "$report.log" 2>&1; then
        PASS=$((PASS+1)); echo "PASS $name"
    else
        FAIL=$((FAIL+1)); FAILED_NAMES="$FAILED_NAMES $name"; echo "FAIL $name"
    fi
}

for s in "$SIM"/scenario-*.json; do
    name=$(basename "$s" .json)
    case "$name" in
        scenario-9-autodim-window) run_scenario "$s" "PW_SIM_HOUR=23" ;;
        scenario-7-stale)          run_scenario "$s" "PW_SIM_STALE=1" ;;
        *)                         run_scenario "$s" "" ;;
    esac
done

echo "SUITE RESULT: pass=$PASS fail=$FAIL failed:$FAILED_NAMES"