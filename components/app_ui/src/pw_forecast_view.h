// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <math.h>
#include "app_weather.h"

/* Use city-local minutes for both the clock and the skyline. */
static inline bool pw_view_day(const pw_weather_snapshot_t *s, int minute, bool fallback)
{
    return s->sunrise_min >= 0 && s->sunrise_min < s->sunset_min && s->sunset_min <= 1440
               ? minute >= s->sunrise_min && minute < s->sunset_min
               : fallback;
}

/* The fixed hourly axis requires a complete series anchored to the observation
 * hour. Start with the observed speed and normalize to the next multiple of ten. */
static inline float pw_view_wind(const pw_weather_snapshot_t *s, int32_t *points)
{
    if (s->hourly_count < PW_HOURLY_SLOTS) {
        return 0;
    }
    const int64_t observation_day = pw_days_from_civil(s->year, s->month, s->day);
    float peak = 0;
    for (size_t i = 0; i < PW_HOURLY_SLOTS; ++i) {
        const pw_hourly_point_t *hour = &s->hourly[i];
        const int expected_hour = s->hour + (int)i;
        if (hour->minute != 0 || hour->hour != expected_hour % 24 ||
            pw_days_from_civil(hour->year, hour->month, hour->day) !=
                observation_day + expected_hour / 24) {
            return 0;
        }
        const float speed = i ? hour->wind_speed_kmh : s->wind_speed_kmh;
        if (!isfinite(speed) || speed < 0) {
            return 0;
        }
        peak = fmaxf(peak, speed);
    }
    const float top = fmaxf(10, ceilf(peak / 10) * 10);
    for (size_t i = 0; i < PW_HOURLY_SLOTS; ++i) {
        const float speed = i ? s->hourly[i].wind_speed_kmh : s->wind_speed_kmh;
        points[i] = (int32_t)roundf(speed / top * 100);
    }
    return top;
}
