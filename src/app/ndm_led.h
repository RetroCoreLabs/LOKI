/**************************************************************************
** ON-BOARD LED MODE MACHINE - keepalive heartbeat vs disk-I/O activity   **
**                                                                        **
** Drives the single user LED (GPIO25, PICO_DEFAULT_LED_PIN - see the     **
** BB48R board header). One low-priority core-0 task owns the pin and      **
** runs a small state machine:                                            **
**                                                                        **
**   AUTO (default): a steady keepalive blink that PROVES the firmware is  **
**     alive, until the FIRST disk block op happens - then it switches to  **
**     I/O-activity indication (the LED lights on every read/write, held   **
**     long enough to see). After 30 s with no I/O it falls back to the    **
**     keepalive blink. A reset always starts in keepalive (fresh boot).   **
**   KEEPALIVE / IO / ON / OFF: force one behaviour (the `led` command).   **
**                                                                        **
** The I/O signal is a cheap monotonic op-counter exported by the core-0   **
** storage bridge (nd_core1_bridge_io_count) - so this module watches      **
** activity WITHOUT the bridge needing to know the LED exists.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_LED_H
#define NDM_LED_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    NDM_LED_AUTO = 0,   /**< keepalive -> I/O on first op -> keepalive after 30 s idle */
    NDM_LED_KEEPALIVE,  /**< force the steady heartbeat blink                          */
    NDM_LED_IO,         /**< force I/O-activity indication (no keepalive fallback)      */
    NDM_LED_ON,         /**< force solid on                                            */
    NDM_LED_OFF         /**< force off                                                 */
} ndm_led_mode;

/** Create the LED task (call once from main, before the scheduler runs). */
void ndm_led_start(void);

/** Change the runtime mode. Not persisted - a reset returns to AUTO. */
void ndm_led_set_mode(ndm_led_mode mode);

/** Current mode. */
ndm_led_mode ndm_led_get_mode(void);

/** Human-readable mode name ("auto"/"keepalive"/"io"/"on"/"off"). Never NULL. */
const char *ndm_led_mode_name(ndm_led_mode mode);

/** True when the LED is presently showing I/O activity (AUTO in its I/O
 *  sub-state, or forced IO). For the `led` status line. */
bool ndm_led_showing_io(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_LED_H */
