/**************************************************************************
** TIMEKEEPING (core 0)                                                   **
**                                                                        **
** Wall-clock date/time for log timestamps, backed by the RP2350's        **
** always-on (AON) timer via the pico-sdk `pico_aon_timer` API (POWMAN on  **
** RP2350 - the chip has NO legacy RTC peripheral). This is the ONE place  **
** the clock is set, so every future setter - the `settime` console       **
** command today, and the ESP32 NTP-over-SPI `MSG_CLOCK_SET` message       **
** later - funnels through tk_set_calendar(). See                         **
** docs/OBSERVABILITY.md (was BUS-DEBUG-LOGGER.md) section 9.                              **
**                                                                        **
** RETENTION: POWMAN keeps time while the board is powered; a full         **
** power-off loses it unless externally backed. There is no battery domain **
** on the BB48R, so after a cold boot the clock reads "not set" until a    **
** setter runs.                                                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_TIMEKEEP_H
#define NDM_TIMEKEEP_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * True once the AON timer is running (i.e. the clock has been set at least
 * once since power-on). Mirrors aon_timer_is_running().
 */
bool tk_is_set(void);

/**
 * Set (or start) the wall clock from a calendar date/time.
 *
 * The ONE setter - the `settime` command and the future ESP32 clock-sync
 * message both call this. Starts the AON timer on the first call, updates it
 * on later calls.
 *
 * @param year full year, e.g. 2026 (NOT years-since-1900).
 * @param mon  month 1..12.
 * @param mday day of month 1..31.
 * @param hour 0..23.
 * @param min  0..59.
 * @param sec  0..59.
 * @return true on success, false if the arguments are out of range or the
 *         AON timer rejected the value.
 */
bool tk_set_calendar(int year, int mon, int mday, int hour, int min, int sec);

/**
 * Read the current wall clock into a struct tm (fields as struct tm: tm_year
 * is years-since-1900, tm_mon is 0..11).
 * @return false if the clock has never been set (out is left untouched).
 */
bool tk_get_tm(struct tm *out);

/**
 * Current wall clock as microseconds since the Unix epoch (1970). Used to
 * stamp log lines with real date/time. @return false if the clock is unset.
 */
bool tk_get_unix_us(int64_t *out);

/* --- console command handlers (registered in commands.c) --------------- */
void handle_date(const char *args);     /**< print the date (display only)   */
void handle_time(const char *args);     /**< print the time (display only)   */
void handle_set_time(const char *args);  /**< settime YYYY-MM-DD HH:MM:SS      */

#ifdef __cplusplus
}
#endif

#endif /* NDM_TIMEKEEP_H */
