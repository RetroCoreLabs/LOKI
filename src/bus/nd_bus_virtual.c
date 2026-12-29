/**************************************************************************
** ND BUS VIRTUAL BACKEND - see nd_bus_virtual.h.                         **
**                                                                        **
** A lock-free nd_spsc ring of bus_cycle carries injected cycles from the   **
** console (core 0 producer) to the bus loop (core 1 consumer) - NOT a      **
** pico queue_t (that would take a spinlock and enter the kernel on core 1).**
** drive() emits the matching debug events (address latch + data / ident)   **
** tagged with the answering device, so the existing logger/dashboard is    **
** the harness's scope.                                                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>

#include "pico/time.h"
#include "FreeRTOS.h"
#include "task.h"
#include "nd_spsc.h"          /* lock-free cross-core ring (NOT pico queue_t) */

#include "nd_bus_virtual.h"

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"   /* ndm_dbg_emit + NDM_MSG_* / NDM_F_* / dev classes */
#endif

#define ND_BUS_VIRTUAL_QDEPTH 32   /* injected cycles buffered (power of two) */

/* The inject ring: console (core 0, PRODUCER) -> bus loop (core 1, CONSUMER).
 * Storage is plain SRAM .bss so both cores reach it without a spinlock. */
static bus_cycle g_inject_buf[ND_BUS_VIRTUAL_QDEPTH];
static nd_spsc   g_inject;
static bool      g_inited = false;

/* Answers for nd_bus_virtual_cycle(): cycles put in by the console, cycles the
 * bus loop has answered, and the last answer. The bus loop writes g_answer
 * before it counts, the console reads it after both counts are the same. */
static volatile uint32_t g_put;
static volatile uint32_t g_answered;
static bus_response      g_answer;

/* The ring takes one producer. That is the console, or the task that claimed it. */
static TaskHandle_t volatile g_owner;

/* --- transport: sample -------------------------------------------------- */

static bool virt_sample(void *ctx, bus_cycle *out)
{
    (void)ctx;
    if (!g_inited || out == NULL)
        return false;
    return nd_spsc_try_remove(&g_inject, out);   /* false = bus idle (CONSUMER) */
}

/* --- transport: drive (log the response) -------------------------------- */

static void virt_drive(void *ctx, const bus_cycle *c, const bus_response *r)
{
    (void)ctx;
    if (c == NULL || r == NULL)
        return;

    g_answer = *r;
    __dmb();
    g_answered = g_answered + 1u;

#if NDM_ENABLE_DEBUG
    {
        uint8_t err = r->error ? NDM_F_ERROR : 0u;

        switch (c->op)
        {
        case BUS_IOX_READ:
            /* latch (read) then the data the device returned */
            ndm_dbg_emit(NDM_MSG_ADDR_LATCH, r->dev_type, r->dev_unit, err,
                         c->address & 0xFFFFFFu);
            if (r->drove_data)
                ndm_dbg_emit(NDM_MSG_DATA_READ, r->dev_type, r->dev_unit, err,
                             r->rdata);
            break;

        case BUS_IOX_WRITE:
            ndm_dbg_emit(NDM_MSG_ADDR_LATCH, r->dev_type, r->dev_unit,
                         (uint8_t)(NDM_F_WRITE | err), c->address & 0xFFFFFFu);
            ndm_dbg_emit(NDM_MSG_DATA_WRITE, r->dev_type, r->dev_unit,
                         (uint8_t)(NDM_F_WRITE | err), c->wdata);
            break;

        case BUS_IDENT:
            /* IDENT payload: code (low 16) | level (bits 16-23) */
            ndm_dbg_emit(NDM_MSG_IDENT, r->dev_type, r->dev_unit, err,
                         (uint32_t)r->ident_code | ((uint32_t)(c->level & 0xFFu) << 16));
            break;

        case BUS_DMA:
            /* Phase A has no DMA device; log the request so it is visible. */
            ndm_dbg_emit(NDM_MSG_DEV_EVENT, r->dev_type, r->dev_unit, err,
                         (uint32_t)(c->is_write ? 2u : 1u));
            break;

        default:
            break;
        }
    }
#else
    (void)c;
    (void)r;
#endif
}

static const nd_bus_transport g_virt = {
    virt_sample,
    virt_drive,
    NULL
};

/* --- public ------------------------------------------------------------- */

void nd_bus_virtual_init(void)
{
    if (g_inited)
        return;
    nd_spsc_init(&g_inject, g_inject_buf, sizeof(bus_cycle), ND_BUS_VIRTUAL_QDEPTH);
    g_inited = true;
}

bool nd_bus_virtual_inject(const bus_cycle *c)
{
    if (!g_inited || c == NULL || (g_owner != NULL && g_owner != xTaskGetCurrentTaskHandle()))
        return false;
    if (!nd_spsc_try_add(&g_inject, c))     /* false = ring full (PRODUCER) */
        return false;
    g_put = g_put + 1u;
    return true;
}

bool nd_bus_virtual_claim(bool take)
{
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    bool               ok;

    taskENTER_CRITICAL();
    ok = g_owner == NULL || g_owner == me;
    if (ok)
        g_owner = take ? me : NULL;
    taskEXIT_CRITICAL();
    return ok;
}

bool nd_bus_virtual_cycle(const bus_cycle *c, bus_response *r)
{
    uint32_t start = time_us_32();
    bool     put   = false;

    memset(r, 0, sizeof *r);
    for (;;)
    {
        /* The clock first, then the look for the answer: the task that asks may
         * have been held off for longer than the limit (an SD card can be busy
         * for 400 ms), and the answer has been there all the time. */
        const bool late = time_us_32() - start >= 100000u;

        if (!put)
        {
            put = nd_bus_virtual_inject(c);
            if (put)
            {
                start = time_us_32();
                continue;
            }
        }
        else if (g_answered == g_put)
        {
            __dmb();
            *r = g_answer;
            return true;
        }
        if (late)
            return false;
    }
}

const nd_bus_transport *nd_bus_virtual_get(void)
{
    return &g_virt;
}

/* Diagnostic: pending injected cycles (core-0 view). */
unsigned nd_bus_virtual_level(void)
{
    return g_inited ? (unsigned)nd_spsc_level(&g_inject) : 0u;
}
