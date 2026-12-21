// SPDX-License-Identifier: Apache-2.0
#include "app_weather.h"

#include <math.h>

#include "pw_wmo_table.h"

pw_state_id_t pw_weather_state_from_code(int wmo_code, bool is_day, float visibility_m)
{
    /* Day/night selects the sheet variant (Task 6), never the state id. */
    (void)is_day;

    /* Haze rule: the clear/partly-cloudy/overcast family (wmo 0..3) with
     * degraded visibility. The manifest gives `haze` an empty wmo_codes list,
     * so this is its only route in. A negative or NaN visibility means
     * "unknown" and never triggers haze; fog codes (45, 48) are outside 0..3
     * and always map through the table below, regardless of visibility. */
    if (wmo_code >= 0 && wmo_code <= 3 && isfinite(visibility_m) && visibility_m >= 0.0f &&
        visibility_m < PW_HAZE_VISIBILITY_MAX_M) {
        return PW_STATE_HAZE;
    }

    /* Manifest-derived mapping (src/pw_wmo_table.h, generated from
     * components/app_ui/assets/skyline/manifest.json). */
    for (int i = 0; i < PW_WMO_MAPPING_COUNT; ++i) {
        if (PW_WMO_MAPPINGS[i].wmo_code == wmo_code) {
            return PW_WMO_MAPPINGS[i].state;
        }
    }

    /* Unknown or invalid WMO code (gaps such as 49/52/62, out-of-range
     * values): the manifest's generic overcast sky keeps the UI renderable. */
    return PW_STATE_OVERCAST;
}

const char *pw_state_name(pw_state_id_t state)
{
    if (state < PW_STATE_CLEAR || state >= PW_STATE_COUNT) {
        return NULL;
    }
    return PW_STATE_NAMES[state];
}