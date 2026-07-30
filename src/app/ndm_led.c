/**************************************************************************
** ON-BOARD LED MODE MACHINE - see ndm_led.h.                             **
**                                                                        **
** One low-priority core-0 task ticks every LED_TICK_MS, samples the      **
** storage bridge's op-counter, and drives GPIO25 per the current mode.   **
** It replaces the old fixed 500 ms blinkTask in main.c.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "pico/stdlib.h"        /* gpio_*, PICO_DEFAULT_LED_PIN (board header) */
#include "pico/time.h"          /* time_us_64 */
#include "FreeRTOS.h"
#include "task.h"

#include "ndm_led.h"
#include "nd_core1_bridge.h"    /* nd_core1_bridge_io_count - the I/O activity signal */

#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 25   /* BB48R "User_Led"; matches the board header */
#endif

#define LED_TASK_PRIORITY   (tskIDLE_PRIORITY + 1)
#define LED_TASK_STACK      512

/* --- timing knobs ------------------------------------------------------- */
#define LED_TICK_MS         10                  /* state-machine granularity          */
#define LED_KA_HALF_MS      500                 /* keepalive: 500 on / 500 off        */
#define LED_IO_PULSE_US     120000ULL           /* hold LED lit this long per op      */
#define LED_IO_IDLE_US      30000000ULL         /* 30 s with no I/O -> keepalive      */

/* Mode is written by the console task (ndm_led_set_mode) and read by the LED
 * task. A single aligned 32-bit store/load is atomic on the M33, so no lock. */
static volatile ndm_led_mode g_mode = NDM_LED_AUTO;

/* Time of the most recent disk op, mirrored out of the task so the status query
 * can decide "showing I/O" without a lagged flag. 0 = none since boot. */
static volatile uint64_t g_last_io_us = 0;

void ndm_led_set_mode(ndm_led_mode mode) { g_mode = mode; }
ndm_led_mode ndm_led_get_mode(void)      { return g_mode; }

/* Computed fresh (no task-write race): IO mode always indicates I/O; AUTO does
 * so only within the idle window of the last op; keepalive/on/off never do. */
bool ndm_led_showing_io(void)
{
    ndm_led_mode mode = g_mode;
    if (mode == NDM_LED_IO)
        return true;
    if (mode == NDM_LED_AUTO)
    {
        uint64_t t = g_last_io_us;
        return t != 0 && (time_us_64() - t) <= LED_IO_IDLE_US;
    }
    return false;
}

const char *ndm_led_mode_name(ndm_led_mode mode)
{
    switch (mode)
    {
    case NDM_LED_AUTO:      return "auto";
    case NDM_LED_KEEPALIVE: return "keepalive";
    case NDM_LED_IO:        return "io";
    case NDM_LED_ON:        return "on";
    case NDM_LED_OFF:       return "off";
    default:                return "?";
    }
}

static void led_task(void *pv)
{
    (void)pv;

    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);

    uint32_t last_cnt      = nd_core1_bridge_io_count();
    uint64_t last_io_us    = 0;      /* time of the most recent op; 0 = none yet */
    uint64_t pulse_off_at  = 0;      /* keep the LED lit until this time (I/O pulse) */
    uint32_t ka_ms         = 0;      /* keepalive phase accumulator */

    for (;;)
    {
        uint64_t now = time_us_64();

        /* Any new storage op since last tick? Bump the pulse window if so. Every
         * op EXTENDS the lit window, so heavy I/O reads as (near-)solid and a
         * lone op gives a clearly visible LED_IO_PULSE_US flash. */
        uint32_t cnt = nd_core1_bridge_io_count();
        if (cnt != last_cnt)
        {
            last_cnt     = cnt;
            last_io_us   = now;
            g_last_io_us = now;      /* mirror for the status query */
            pulse_off_at = now + LED_IO_PULSE_US;
        }

        ndm_led_mode mode = g_mode;
        int on = 0;

        switch (mode)
        {
        case NDM_LED_OFF:
            on = 0;
            break;
        case NDM_LED_ON:
            on = 1;
            break;
        case NDM_LED_KEEPALIVE:
            ka_ms += LED_TICK_MS;
            on = ((ka_ms % (2u * LED_KA_HALF_MS)) < LED_KA_HALF_MS) ? 1 : 0;
            break;
        case NDM_LED_IO:
            /* Pure I/O indication - lit only while a pulse is active, no blink. */
            on = (now < pulse_off_at) ? 1 : 0;
            break;
        case NDM_LED_AUTO:
        default:
            /* Keepalive until the first op, and again after 30 s of silence;
             * I/O-activity indication in between. */
            if (last_io_us != 0 && (now - last_io_us) <= LED_IO_IDLE_US)
                on = (now < pulse_off_at) ? 1 : 0;
            else
            {
                ka_ms += LED_TICK_MS;
                on = ((ka_ms % (2u * LED_KA_HALF_MS)) < LED_KA_HALF_MS) ? 1 : 0;
            }
            break;
        }

        gpio_put(PICO_DEFAULT_LED_PIN, on);
        vTaskDelay(pdMS_TO_TICKS(LED_TICK_MS));
    }
}

void ndm_led_start(void)
{
    xTaskCreate(led_task, "led",
                LED_TASK_STACK / sizeof(StackType_t),
                NULL, LED_TASK_PRIORITY, NULL);
}
