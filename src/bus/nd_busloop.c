/**************************************************************************
** ND BUS LOOP - see nd_busloop.h.                                        **
**                                                                        **
** for each pass:                                                          **
**   - drain every injected cycle: dispatch to the device, drive the reply **
**   - tick all devices + their backends once (non-blocking)              **
**   - if the aggregated interrupt state changed, log an IRQ event         **
**                                                                        **
** The interrupt convention is converted here: nd_device.interrupt_bits is **
** "bit N = level N" (so levels 10-13 sit in bits 10-13), while the logger  **
** carries a 4-bit sum (levels 10-13 -> bits 0-3), matching the dashboard.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"

#include "nd_bus_transport.h"
#include "nd_bus_virtual.h"
#include "nd_devices.h"

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif

#define ND_BUSLOOP_STACK 1024               /* bytes; printf in the paper sink */
#define ND_BUSLOOP_PRIO  (tskIDLE_PRIORITY + 1)

/* Map interrupt_bits (bits 10-13) to the logger's 4-bit sum (bits 0-3). */
static uint8_t int_sum(uint16_t bits)
{
    uint8_t sum = 0;
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            sum |= (uint8_t)(1u << (lvl - 10));
    return sum;
}

/* Lowest asserted level (10-13), or 0 if none - for the IRQ event's level. */
static uint8_t int_level(uint16_t bits)
{
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            return (uint8_t)lvl;
    return 0;
}

static void busloop_task(void *pv)
{
    const nd_bus_transport *t = nd_bus_virtual_get();
    uint16_t prev_bits = 0;
    (void)pv;

    for (;;)
    {
        bus_cycle    c;
        bus_response r;
        uint16_t     bits;

        /* Drain all injected cycles this pass. */
        while (t->sample(t->ctx, &c))
        {
            nd_devices_dispatch(&c, &r);
            t->drive(t->ctx, &c, &r);
        }

        /* Advance devices + backends, then surface any interrupt change. */
        nd_devices_tick();
        bits = nd_devices_int_bits();
        if (bits != prev_bits)
        {
#if NDM_ENABLE_DEBUG
            /* IRQ event drives the header's irq-sum; a PIN event lights the
             * BINT10-13 row. interrupt_bits already sit in bit positions
             * 10-13, which ARE the PIN_BINT10..13 indices, so they map 1:1
             * onto the pin bitmask (state low16 | changed high16). */
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)int_sum(bits) |
                         ((uint32_t)int_level(bits) << 8));
            ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)bits | ((uint32_t)(bits ^ prev_bits) << 16));
#endif
            prev_bits = bits;
        }

        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

void nd_busloop_start(void)
{
    nd_bus_virtual_init();
    nd_devices_init();
    xTaskCreate(busloop_task, "busloop",
                ND_BUSLOOP_STACK / sizeof(StackType_t),
                NULL, ND_BUSLOOP_PRIO, NULL);
}
