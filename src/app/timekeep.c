/**************************************************************************
** TIMEKEEPING (core 0) - see timekeep.h for the contract and the RP2350   **
** "no legacy RTC, POWMAN AON timer instead" note.                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/aon_timer.h"

#include "timekeep.h"

/* --- wrapper over pico_aon_timer --------------------------------------- */

bool tk_is_set(void)
{
    return aon_timer_is_running();
}

bool tk_set_calendar(int year, int mon, int mday, int hour, int min, int sec)
{
    struct tm tm;

    /* Range-check before touching the timer. mktime would normalise silently
     * (e.g. month 13 -> next January), which would hide a typo, so reject. */
    if (year < 1970 || year > 2099 ||
        mon  < 1 || mon  > 12 ||
        mday < 1 || mday > 31 ||
        hour < 0 || hour > 23 ||
        min  < 0 || min  > 59 ||
        sec  < 0 || sec  > 59)
        return false;

    memset(&tm, 0, sizeof(tm));
    tm.tm_year  = year - 1900;   /* struct tm: years since 1900 */
    tm.tm_mon   = mon - 1;       /* struct tm: 0..11            */
    tm.tm_mday  = mday;
    tm.tm_hour  = hour;
    tm.tm_min   = min;
    tm.tm_sec   = sec;
    tm.tm_isdst = 0;             /* no DST handling; UTC-style linear time */
    /* tm_wday / tm_yday are recomputed by pico_mktime inside the SDK. */

    /* Start the AON timer on the first set; update it on later sets. */
    if (!aon_timer_is_running())
        return aon_timer_start_calendar(&tm);
    return aon_timer_set_time_calendar(&tm);
}

bool tk_get_tm(struct tm *out)
{
    if (out == NULL || !aon_timer_is_running())
        return false;
    return aon_timer_get_time_calendar(out);
}

bool tk_get_unix_us(int64_t *out)
{
    struct timespec ts;

    /* The AON timer was set from a calendar via pico_mktime (seconds since the
     * 1970 epoch), so aon_timer_get_time() yields a Unix timespec directly. */
    if (out == NULL || !aon_timer_is_running())
        return false;
    if (!aon_timer_get_time(&ts))
        return false;

    *out = (int64_t)ts.tv_sec * 1000000 + (int64_t)ts.tv_nsec / 1000;
    return true;
}

/* --- console commands -------------------------------------------------- */

void handle_date(const char *args)
{
    struct tm tm;

    /* Display only. Setting is done by `settime` so there is one setter and no
     * ambiguity about what happens to the time-of-day when only a date is
     * given. */
    if (args != NULL && args[0] != '\0')
    {
        printf("usage: settime YYYY-MM-DD HH:MM:SS  (date is display-only)\r\n");
        return;
    }

    if (!tk_get_tm(&tm))
    {
        printf("clock not set - use: settime YYYY-MM-DD HH:MM:SS\r\n");
        return;
    }

    printf("%04d-%02d-%02d\r\n",
           tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
}

void handle_time(const char *args)
{
    struct tm tm;

    if (args != NULL && args[0] != '\0')
    {
        printf("usage: settime YYYY-MM-DD HH:MM:SS  (time is display-only)\r\n");
        return;
    }

    if (!tk_get_tm(&tm))
    {
        printf("clock not set - use: settime YYYY-MM-DD HH:MM:SS\r\n");
        return;
    }

    printf("%02d:%02d:%02d\r\n", tm.tm_hour, tm.tm_min, tm.tm_sec);
}

void handle_set_time(const char *args)
{
    int year, mon, mday, hour, min, sec;
    struct tm tm;

    if (args == NULL ||
        sscanf(args, "%d-%d-%d %d:%d:%d",
               &year, &mon, &mday, &hour, &min, &sec) != 6)
    {
        printf("usage: settime YYYY-MM-DD HH:MM:SS\r\n");
        return;
    }

    if (!tk_set_calendar(year, mon, mday, hour, min, sec))
    {
        printf("bad date/time (year 1970-2099, month 1-12, etc.)\r\n");
        return;
    }

    /* Read back so the user sees exactly what the clock now holds. */
    if (tk_get_tm(&tm))
        printf("clock set: %04d-%02d-%02d %02d:%02d:%02d\r\n",
               tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
               tm.tm_hour, tm.tm_min, tm.tm_sec);
    else
        printf("clock set.\r\n");
}
