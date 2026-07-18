/**************************************************************************
** BUS DEBUG LOGGER - implementation. See ndm_dbg.h and                    **
** docs/design/BUS-DEBUG-LOGGER.md.                                        **
**                                                                        **
** This whole TU is compiled only when NDM_ENABLE_DEBUG (CMake gates the   **
** source). The header still defines NDM_DBG_EMIT as a no-op when the      **
** feature is off, so call sites need no #ifdef.                           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pico/stdlib.h"
#include "pico/util/queue.h"    /* queue_t - the transport */
#include "pico/time.h"          /* time_us_64 */
#include "FreeRTOS.h"
#include "task.h"

#include "ndm_dbg.h"

#ifndef NDM_DBG_RING_LEN
#define NDM_DBG_RING_LEN 512    /* queue depth (events); overridden by CMake */
#endif

#define NDM_DBG_TASK_STACK  4096                 /* bytes; printf is stack-hungry */
#define NDM_DBG_TASK_PRIO   (tskIDLE_PRIORITY + 1)
#define NDM_DBG_DRAIN_BATCH  64                  /* max drained before yielding   */

/* --- state ------------------------------------------------------------- */

volatile uint32_t g_dbg_active = 0;              /* the producer gate            */

static queue_t        g_queue;
static ndm_dbg_state  g_state;
static volatile uint32_t g_dropped = 0;          /* producer bumps on full queue */
static uint32_t       g_reported_drops = 0;      /* consumer's high-water report */
static uint32_t       g_seq = 0;                 /* per-emit sequence            */
static bool           g_stream_on = false;       /* USB stream sink active       */
static bool           g_inited = false;

/* Device-class → short name. Keep in lockstep with ndm_dev_class (ndm_dbg.h). */
static const char *DEV_NAMES[NDM_DEV_COUNT] = {
    "BUS", "FLPY", "SMD", "SCSI", "TERM", "LP", "TAPE", "HDLC", "ETH", "RTC"
};

static const char *dev_name(uint8_t t)
{
    return (t < NDM_DEV_COUNT) ? DEV_NAMES[t] : "?";
}

/* --- producer ---------------------------------------------------------- */

void ndm_dbg_emit(uint8_t msg_type, uint8_t dev_type, uint8_t dev_unit,
                  uint8_t flags, uint32_t payload)
{
    ndm_msg m;

    if (!g_inited)
        return;

    /* Timestamp + sequence are stamped by the producer. seq is a plain
     * increment: for real use there is ONE producer (core 1); the self-test is
     * the only other caller and never runs concurrently with it. A torn seq on
     * a debug counter is harmless. */
    m.ts_us    = time_us_64();
    m.seq      = ++g_seq;
    m.msg_type = msg_type;
    m.dev_type = dev_type;
    m.dev_unit = dev_unit;
    m.flags    = flags;
    m.payload  = payload;

    /* Wait-free: a full queue drops and counts, NEVER blocks the producer. */
    if (!queue_try_add(&g_queue, &m))
        g_dropped++;
}

/* --- consumer: fold + render ------------------------------------------- */

/* Fold one message into the shared latest-values state. */
static void dbg_fold(const ndm_msg *m)
{
    g_state.events++;
    g_state.last_ts_us   = m->ts_us;
    g_state.last_dev_type = m->dev_type;
    g_state.last_dev_unit = m->dev_unit;

    switch (m->msg_type)
    {
    case NDM_MSG_ADDR_LATCH:
        g_state.last_addr = m->payload & 0xFFFFFFu;
        g_state.last_rw   = (m->flags & NDM_F_WRITE) ? 1 : 0;
        g_state.phase     = (m->flags & NDM_F_WRITE) ? 2 : 1;
        break;
    case NDM_MSG_DATA_READ:
    case NDM_MSG_DATA_WRITE:
        g_state.last_data = (uint16_t)(m->payload & 0xFFFFu);
        break;
    case NDM_MSG_PIN_CHANGE:
        g_state.pins = (uint16_t)(m->payload & 0xFFFFu);
        break;
    case NDM_MSG_IRQ_CHANGE:
        g_state.irq_sum = (uint8_t)(m->payload & 0xFFu);
        break;
    case NDM_MSG_IDENT:
        g_state.last_ident = (uint16_t)(m->payload & 0xFFFFu);
        break;
    default:
        break;
    }
}

/* Print one message as a stream line. Addresses/data in OCTAL (this is an ND
 * bus). Timestamp is monotonic +sec.usec since boot for now; wall-clock
 * rendering arrives with the dashboard/log phases. */
static void dbg_print(const ndm_msg *m)
{
    unsigned long long s  = m->ts_us / 1000000ULL;
    unsigned           us = (unsigned)(m->ts_us % 1000000ULL);

    printf("+%llu.%06u  %-4s/%u  ", s, us, dev_name(m->dev_type), m->dev_unit);

    switch (m->msg_type)
    {
    case NDM_MSG_ADDR_LATCH:
        printf("LATCH  %06o %c", (unsigned)(m->payload & 0xFFFFFFu),
               (m->flags & NDM_F_WRITE) ? 'W' : 'R');
        break;
    case NDM_MSG_DATA_READ:
        printf("READ   = %06o", (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_DATA_WRITE:
        printf("WRITE  = %06o", (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_PIN_CHANGE:
        printf("PIN    %04x (chg %04x)", (unsigned)(m->payload & 0xFFFFu),
               (unsigned)((m->payload >> 16) & 0xFFFFu));
        break;
    case NDM_MSG_IRQ_CHANGE:
        printf("IRQ    sum=%02x lvl=%u", (unsigned)(m->payload & 0xFFu),
               (unsigned)((m->payload >> 8) & 0xFFu));
        break;
    case NDM_MSG_IDENT:
        printf("IDENT  lvl=%u ident=%o", (unsigned)((m->payload >> 16) & 0xFFu),
               (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_DEV_EVENT:
        printf("DEV    code=%u (%u,%u,%u)", (unsigned)(m->payload & 0xFFu),
               (unsigned)((m->payload >> 8) & 0xFFu),
               (unsigned)((m->payload >> 16) & 0xFFu),
               (unsigned)((m->payload >> 24) & 0xFFu));
        break;
    case NDM_MSG_MARK:
        printf("MARK");
        break;
    default:
        printf("? type=%u", m->msg_type);
        break;
    }

    if (m->flags & NDM_F_ERROR)
        printf("  ERR");
    printf("\r\n");
}

static void dbg_consumer_task(void *pv)
{
    ndm_msg m;
    (void)pv;

    for (;;)
    {
        int n = 0;

        /* Drain even when the stream is off, so the shared state stays current
         * for `debug status` and the queue never backs up. (When off, the emit
         * gate means nothing is queued anyway, except the self-test.) */
        while (queue_try_remove(&g_queue, &m))
        {
            dbg_fold(&m);
            if (g_stream_on)
                dbg_print(&m);
            if (++n >= NDM_DBG_DRAIN_BATCH)
                break;   /* yield periodically so we never hog core 0 */
        }

        /* Surface any producer drops (loss must be visible, not silent). */
        {
            uint32_t d = g_dropped;
            g_state.dropped = d;
            if (g_stream_on && d != g_reported_drops)
            {
                printf("  <%u events dropped>\r\n", (unsigned)(d - g_reported_drops));
                g_reported_drops = d;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(g_stream_on ? 5 : 50));
    }
}

/* --- control / commands ------------------------------------------------ */

void ndm_dbg_init(void)
{
    if (g_inited)
        return;

    memset(&g_state, 0, sizeof(g_state));
    queue_init(&g_queue, sizeof(ndm_msg), NDM_DBG_RING_LEN);
    g_inited = true;

    xTaskCreate(dbg_consumer_task, "dbg",
                NDM_DBG_TASK_STACK / sizeof(StackType_t),
                NULL, NDM_DBG_TASK_PRIO, NULL);
}

void ndm_dbg_stream_enable(bool on)
{
    g_stream_on = on;
    /* The stream is the only sink so far, so it drives the producer gate. */
    g_dbg_active = on ? 1u : 0u;
}

void ndm_dbg_selftest(uint32_t n)
{
    uint32_t i;

    /* Emit directly (bypassing the g_dbg_active gate) so the pipe is exercised
     * even before a real producer exists. Vary device + message type by index
     * so the output shows the tagging and filtering surface. */
    for (i = 0; i < n; i++)
    {
        uint8_t dev = (uint8_t)(NDM_DEV_FLOPPY + (i % 4)); /* FLPY,SMD,SCSI,TERM */
        uint8_t unit = (uint8_t)(i & 1u);

        switch (i % 5u)
        {
        case 0:
            ndm_dbg_emit(NDM_MSG_ADDR_LATCH, dev, unit,
                         (i & 1u) ? NDM_F_WRITE : 0u, 0154000u + (i & 07u));
            break;
        case 1:
            ndm_dbg_emit(NDM_MSG_DATA_READ, dev, unit, 0u, 0100u + i);
            break;
        case 2:
            ndm_dbg_emit(NDM_MSG_DATA_WRITE, dev, unit, NDM_F_WRITE, 0200u + i);
            break;
        case 3:
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0u, 0u,
                         (1u << 0) | (11u << 8));
            break;
        default:
            ndm_dbg_emit(NDM_MSG_IDENT, dev, unit, 0u, 021u | (11u << 16));
            break;
        }
    }
}

void ndm_dbg_state_snapshot(ndm_dbg_state *out)
{
    if (out == NULL)
        return;
    /* Best-effort copy: the consumer may update mid-copy, but for a debug
     * readout a torn field is acceptable (documented in the design doc §7). */
    *out = g_state;
}

void handleDebug(const char *args)
{
    if (args == NULL)
        args = "";

    if (strncmp(args, "on", 2) == 0)
    {
        ndm_dbg_stream_enable(true);
        printf("debug stream ON  (type 'debug off' to stop)\r\n");
    }
    else if (strncmp(args, "off", 3) == 0)
    {
        ndm_dbg_stream_enable(false);
        printf("debug stream OFF\r\n");
    }
    else if (strncmp(args, "test", 4) == 0)
    {
        uint32_t nn = 8;
        const char *p = args + 4;
        while (*p == ' ')
            p++;
        if (*p != '\0')
            nn = (uint32_t)atoi(p);

        ndm_dbg_stream_enable(true);
        printf("injecting %u synthetic events...\r\n", (unsigned)nn);
        ndm_dbg_selftest(nn);
    }
    else /* status (also the bare `debug`) */
    {
        ndm_dbg_state s;
        ndm_dbg_state_snapshot(&s);
        printf("\r\ndebug: stream %s   events %u   dropped %u   (ring %u)\r\n",
               g_stream_on ? "ON" : "off",
               (unsigned)s.events, (unsigned)s.dropped, (unsigned)NDM_DBG_RING_LEN);
        printf("  last: %s/%u  addr %06o %c  data %06o  irq(sum) %02x\r\n",
               dev_name(s.last_dev_type), s.last_dev_unit,
               (unsigned)s.last_addr, s.last_rw ? 'W' : 'R',
               (unsigned)s.last_data, (unsigned)s.irq_sum);
        printf("  usage: debug on | off | test [n] | status\r\n\r\n");
    }
}
