// SPDX-License-Identifier: Apache-2.0
/* Shared calendar/epoch helpers (round-5 fix): the UI clock, the home date
 * line and the Multi-Day weekday labels must all agree on one weekday and
 * epoch mapping. Howard Hinnant's civil-from-days algorithm, integer-only
 * (no timegm/timezone dependency) so it links identically on ESP-IDF and the
 * host fixtures. No logging: app_weather sources never log (see
 * tests/test_app_weather.py). */
#include "app_weather.h"

#include <time.h>

int64_t pw_days_from_civil(int year, int month, int day)
{
    /* Shift March to the first month so the leap day stays at the year end. */
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const int yoe = year - era * 400; /* [0, 399] */
    const int mp = (month + 9) % 12;  /* March = 0 */
    const int doy = (153 * mp + 2) / 5 + day - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468; /* days since 1970-01-01 */
}

int pw_weekday_mon0(int year, int month, int day)
{
    /* 1970-01-01 was a Thursday = index 3 in the MON-indexed table. */
    int wday = (int)((pw_days_from_civil(year, month, day) + 3) % 7);
    if (wday < 0) {
        wday += 7;
    }
    return wday;
}

int64_t pw_snapshot_local_epoch(const pw_weather_snapshot_t *snap)
{
    if (snap == NULL || snap->year < 1970 || snap->month < 1 ||
        snap->month > 12 || snap->day < 1 || snap->day > 31) {
        return 0;
    }
    const int64_t days = pw_days_from_civil(snap->year, snap->month, snap->day);
    return days * 86400 + (int64_t)snap->hour * 3600 +
           (int64_t)snap->minute * 60 - snap->utc_offset_seconds;
}