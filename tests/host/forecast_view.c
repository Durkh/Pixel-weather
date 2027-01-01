// SPDX-License-Identifier: Apache-2.0
#include <assert.h>
#include "pw_forecast_view.h"

int main(void)
{
    pw_weather_snapshot_t s = {.sunrise_min = 312, .sunset_min = 1128};
    assert(!pw_view_day(&s, 311, true));
    assert(pw_view_day(&s, 312, false));
    assert(pw_view_day(&s, 1127, false));
    assert(!pw_view_day(&s, 1128, true));
    s.sunrise_min = NAN;
    assert(pw_view_day(&s, 600, true));
    assert(!pw_view_day(&s, 600, false));

    int32_t points[PW_HOURLY_SLOTS];
    assert(pw_view_wind(&s, points) == 0);
    s.year = 2026;
    s.month = 12;
    s.day = 31;
    s.hour = 22;
    s.minute = 45;
    s.hourly_count = PW_HOURLY_SLOTS;
    for (size_t i = 0; i < PW_HOURLY_SLOTS; ++i) {
        const bool rollover = i >= 2;
        s.hourly[i].year = rollover ? 2027 : 2026;
        s.hourly[i].month = rollover ? 1 : 12;
        s.hourly[i].day = rollover ? 1 : 31;
        s.hourly[i].hour = (int16_t)((s.hour + i) % 24);
    }
    assert(pw_view_wind(&s, points) == 10);
    s.wind_speed_kmh = 12;
    s.hourly[0].wind_speed_kmh = 24;
    s.hourly[7].wind_speed_kmh = 56;
    assert(pw_view_wind(&s, points) == 60);
    assert(points[0] == 20 && points[7] == 93);
    s.hourly[0].hour = 23;
    assert(pw_view_wind(&s, points) == 0);
    s.hourly[0].hour = 22;
    s.hourly[2].minute = 30;
    assert(pw_view_wind(&s, points) == 0);
    s.hourly[2].minute = 0;
    s.hourly[7].day = 2;
    assert(pw_view_wind(&s, points) == 0);
    s.hourly[7].day = 1;
    /* The parser skips malformed entries and may still fill every slot. */
    for (size_t i = 3; i < PW_HOURLY_SLOTS; ++i) {
        ++s.hourly[i].hour;
    }
    assert(pw_view_wind(&s, points) == 0);
    for (size_t i = 3; i < PW_HOURLY_SLOTS; ++i) {
        --s.hourly[i].hour;
    }
    s.hourly[3].wind_speed_kmh = NAN;
    assert(pw_view_wind(&s, points) == 0);
}
