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
    "clear",
    "mainly_clear",
    "partly_cloudy",
    "overcast",
    "fog",
    "haze",
    "drizzle",
    "freezing_drizzle",
    "light_rain",
    "rain",
    "heavy_rain",
    "freezing_rain",
    "light_snow",
    "snow",
    "heavy_snow",
    "snow_showers",
    "showers",
    "heavy_showers",
    "thunderstorm",
    "thunderstorm_hail",
};

/* WMO interpretation code -> skyline state, derived from each manifest
 * state's `wmo_codes`. States with an empty list (only `haze`) contribute
 * no rows. */
typedef struct {
    int16_t wmo_code;
    pw_state_id_t state;
} pw_wmo_mapping_t;

static const pw_wmo_mapping_t PW_WMO_MAPPINGS[] = {
    {0, PW_STATE_CLEAR},
    {1, PW_STATE_MAINLY_CLEAR},
    {2, PW_STATE_PARTLY_CLOUDY},
    {3, PW_STATE_OVERCAST},
    {45, PW_STATE_FOG},
    {48, PW_STATE_FOG},
    {51, PW_STATE_DRIZZLE},
    {53, PW_STATE_DRIZZLE},
    {55, PW_STATE_DRIZZLE},
    {56, PW_STATE_FREEZING_DRIZZLE},
    {57, PW_STATE_FREEZING_DRIZZLE},
    {61, PW_STATE_LIGHT_RAIN},
    {63, PW_STATE_RAIN},
    {65, PW_STATE_HEAVY_RAIN},
    {66, PW_STATE_FREEZING_RAIN},
    {67, PW_STATE_FREEZING_RAIN},
    {71, PW_STATE_LIGHT_SNOW},
    {77, PW_STATE_LIGHT_SNOW},
    {73, PW_STATE_SNOW},
    {75, PW_STATE_HEAVY_SNOW},
    {85, PW_STATE_SNOW_SHOWERS},
    {86, PW_STATE_SNOW_SHOWERS},
    {80, PW_STATE_SHOWERS},
    {81, PW_STATE_SHOWERS},
    {82, PW_STATE_HEAVY_SHOWERS},
    {95, PW_STATE_THUNDERSTORM},
    {96, PW_STATE_THUNDERSTORM_HAIL},
    {99, PW_STATE_THUNDERSTORM_HAIL},
};

#define PW_WMO_MAPPING_COUNT ((int)(sizeof(PW_WMO_MAPPINGS) / sizeof(PW_WMO_MAPPINGS[0])))

/* The manifest and the public enum must stay in lockstep. */
_Static_assert(PW_WMO_MAPPING_COUNT > 0, "empty wmo mapping table");
