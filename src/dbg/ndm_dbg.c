/**************************************************************************
** BUS DEBUG LOGGER - implementation. See ndm_dbg.h and                    **
** docs/design/BUS-DEBUG-LOGGER.md.                                        **
**                                                                        **
** This whole TU is compiled only when NDM_ENABLE_DEBUG (CMake gates the   **
** source). The header still defines NDM_DBG_EMIT as a no-op when the      **
** feature is off, so call sites need no #ifdef.                           **
**                                                                        **
** SHAPE. `debug` enters a console sub-shell (`debug>`, like `dos`) - you   **
** set a FILTER, inspect the live STATE, then start a trace DUMP that       **
** streams matching events until any key returns you to `debug>`. `exit`    **
** leaves the mode. The filter, the shared live state, and the             **
** run-until-key VIEW loop are deliberately factored so the future         **
** `debugw` colour dashboard is just a second render SINK over the same     **
** machinery (dbg_run_view(SINK_DASH)).                                    **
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

#include "commands.h"           /* Command table + console_enter/exit_mode */
#include "ndm_dbg.h"

#ifndef NDM_DBG_RING_LEN
#define NDM_DBG_RING_LEN 512    /* queue depth (events); overridden by CMake */
#endif

#define NDM_DBG_TASK_STACK  4096                 /* bytes; printf is stack-hungry */
#define NDM_DBG_TASK_PRIO   (tskIDLE_PRIORITY + 1)
#define NDM_DBG_DRAIN_BATCH  64                  /* max drained before yielding   */

/* Render sinks - which view (if any) is currently consuming events. Designed
 * for reuse: STREAM is the line dump; DASH is the (Phase 4) colour dashboard;
 * both share the filter, the live state and dbg_run_view(). */
typedef enum { SINK_NONE = 0, SINK_STREAM, SINK_DASH } dbg_sink;

/* --- state ------------------------------------------------------------- */

volatile uint32_t g_dbg_active = 0;              /* the producer gate            */

static queue_t        g_queue;
static ndm_dbg_state  g_state;
static volatile uint32_t g_dropped = 0;          /* producer bumps on full queue */
static uint32_t       g_reported_drops = 0;      /* consumer's high-water report */
static uint32_t       g_seq = 0;                 /* per-emit sequence            */
static volatile dbg_sink g_sink = SINK_NONE;     /* active render sink           */
static bool           g_inited = false;

/* The filter: -1 in a field = "any". Shared by every sink. */
typedef struct
{
    bool    on;
    int16_t dev_type;   /* ndm_dev_class or -1 */
    int16_t dev_unit;   /* unit or -1          */
    int16_t msg_type;   /* ndm_msg_type or -1  */
} dbg_filter;
static dbg_filter g_filter = { false, -1, -1, -1 };

/* Device-class → short name. Keep in lockstep with ndm_dev_class (ndm_dbg.h). */
static const char *DEV_NAMES[NDM_DEV_COUNT] = {
    "BUS", "FLPY", "SMD", "SCSI", "TERM", "LP", "TAPE", "HDLC", "ETH", "RTC"
};

/* Message-type → short name, indexed by ndm_msg_type (1-based; 0 unused). */
static const char *MSG_NAMES[] = {
    "?", "LATCH", "READ", "WRITE", "PIN", "IRQ", "IDENT", "DEV", "MARK"
};

static const char *dev_name(uint8_t t)
{
    return (t < NDM_DEV_COUNT) ? DEV_NAMES[t] : "?";
}

/* Parse a device-class token (case-insensitive). Returns -1 if not a device. */
static int dev_from_name(const char *s)
{
    int i;
    for (i = 0; i < NDM_DEV_COUNT; i++)
        if (strcasecmp(s, DEV_NAMES[i]) == 0)
            return i;
    return -1;
}

/* Parse a message-type token (case-insensitive). Returns -1 if not a type. */
static int msg_from_name(const char *s)
{
    size_t i;
    for (i = 1; i < sizeof(MSG_NAMES) / sizeof(MSG_NAMES[0]); i++)
        if (strcasecmp(s, MSG_NAMES[i]) == 0)
            return (int)i;
    return -1;
}

static bool filter_match(const ndm_msg *m)
{
    if (!g_filter.on)
        return true;
    if (g_filter.dev_type >= 0 && m->dev_type != g_filter.dev_type)
        return false;
    if (g_filter.dev_unit >= 0 && m->dev_unit != g_filter.dev_unit)
        return false;
    if (g_filter.msg_type >= 0 && m->msg_type != g_filter.msg_type)
        return false;
    return true;
}

/* --- producer ---------------------------------------------------------- */

void ndm_dbg_emit(uint8_t msg_type, uint8_t dev_type, uint8_t dev_unit,
                  uint8_t flags, uint32_t payload)
{
    ndm_msg m;

    if (!g_inited)
        return;

    /* Timestamp + sequence stamped by the producer. seq is a plain increment:
     * for real use there is ONE producer (core 1); the self-test is the only
     * other caller and never runs concurrently. A torn debug seq is harmless. */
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
    g_state.last_ts_us    = m->ts_us;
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

        /* Drain even with no sink so the shared state stays current for
         * `state` and the queue never backs up. (With no sink the emit gate
         * means nothing is queued anyway, except the self-test.) */
        while (queue_try_remove(&g_queue, &m))
        {
            dbg_fold(&m);
            if (g_sink == SINK_STREAM && filter_match(&m))
                dbg_print(&m);
            /* SINK_DASH rendering lands in Phase 4 (reuses filter + state). */
            if (++n >= NDM_DBG_DRAIN_BATCH)
                break;   /* yield periodically so we never hog core 0 */
        }

        /* Surface any producer drops (loss must be visible, not silent). */
        {
            uint32_t d = g_dropped;
            g_state.dropped = d;
            if (g_sink != SINK_NONE && d != g_reported_drops)
            {
                printf("  <%u events dropped>\r\n", (unsigned)(d - g_reported_drops));
                g_reported_drops = d;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(g_sink != SINK_NONE ? 5 : 50));
    }
}

/* --- the reusable "run a view until a key" loop ------------------------ *
 * Sets the sink (which turns the producer gate on so real events flow),
 * blocks the console task until ANY key is pressed, then restores. STREAM and
 * the future DASH share this exactly; only the per-event rendering differs
 * (in the consumer, keyed off g_sink). */
static void dbg_run_view(dbg_sink sink)
{
    g_reported_drops = g_dropped;   /* only report drops during this view */
    g_sink       = sink;
    g_dbg_active = 1;               /* let the (future) real producer flow */

    printf("\r\n--- trace %s: press any key to stop ---\r\n",
           (sink == SINK_DASH) ? "dashboard" : "dump");

    for (;;)
    {
        int c = getchar_timeout_us(0);
        if (c != PICO_ERROR_TIMEOUT)
            break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    g_dbg_active = 0;
    g_sink       = SINK_NONE;
    printf("\r\n--- stopped ---\r\n");
}

/* --- self-test producer ------------------------------------------------ */

static void dbg_selftest(uint32_t n)
{
    uint32_t i;

    /* Emit directly (bypassing the g_dbg_active gate) so the pipe is exercised
     * before a real producer exists. Vary device + message type by index so the
     * output shows the tagging and the filter surface. */
    for (i = 0; i < n; i++)
    {
        uint8_t dev  = (uint8_t)(NDM_DEV_FLOPPY + (i % 4)); /* FLPY,SMD,SCSI,TERM */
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

/* ====================================================================== *
 *  DEBUG MODE (console sub-shell)                                         *
 * ====================================================================== */

static void dbgFilters(const char *args)
{
    (void)args;
    if (!g_filter.on)
    {
        printf("filter: none (all events)\r\n");
        return;
    }
    printf("filter:");
    if (g_filter.dev_type >= 0) printf(" dev=%s", dev_name((uint8_t)g_filter.dev_type));
    if (g_filter.dev_unit >= 0) printf(" unit=%d", g_filter.dev_unit);
    if (g_filter.msg_type >= 0) printf(" msg=%s", MSG_NAMES[g_filter.msg_type]);
    printf("\r\n");
}

/* `filter` - REPLACES the current filter with the given spec. Tokens (any
 * order): a device name (SMD/FLPY/SCSI/TERM/LP/TAPE/HDLC/ETH/RTC/BUS), a
 * message name (LATCH/READ/WRITE/PIN/IRQ/IDENT/DEV/MARK), or a number = unit.
 *   filter            show current
 *   filter clear      remove filter (show all)
 *   filter smd 0 irq  dev SMD, unit 0, msg IRQ */
static void dbgFilter(const char *args)
{
    char buf[80];
    char *tok;
    dbg_filter f = { false, -1, -1, -1 };

    if (args == NULL || args[0] == '\0' || strcasecmp(args, "show") == 0)
    {
        dbgFilters(NULL);
        return;
    }
    if (strcasecmp(args, "clear") == 0 || strcasecmp(args, "none") == 0 ||
        strcasecmp(args, "off") == 0)
    {
        g_filter.on = false;
        g_filter.dev_type = g_filter.dev_unit = g_filter.msg_type = -1;
        printf("filter cleared (all events)\r\n");
        return;
    }

    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    for (tok = strtok(buf, " \t"); tok != NULL; tok = strtok(NULL, " \t"))
    {
        int d, mt;
        if (tok[0] >= '0' && tok[0] <= '9')
        {
            f.dev_unit = (int16_t)atoi(tok);
        }
        else if ((d = dev_from_name(tok)) >= 0)
        {
            f.dev_type = (int16_t)d;
        }
        else if ((mt = msg_from_name(tok)) >= 0)
        {
            f.msg_type = (int16_t)mt;
        }
        else
        {
            printf("filter: unknown token '%s'  (device | msg | unit-number)\r\n", tok);
            return;
        }
    }

    f.on = (f.dev_type >= 0 || f.dev_unit >= 0 || f.msg_type >= 0);
    g_filter = f;
    dbgFilters(NULL);
}

static void dbgState(const char *args)
{
    ndm_dbg_state s;
    (void)args;
    s = g_state;   /* best-effort snapshot (torn field is fine for a readout) */

    printf("\r\nbus state:\r\n");
    printf("  phase %s   irq(sum) %02x   pins %04x\r\n",
           (s.phase == 2) ? "WRITE" : (s.phase == 1) ? "READ" : "idle",
           (unsigned)s.irq_sum, (unsigned)s.pins);
    printf("  last: %s/%u  addr %06o %c  data %06o  ident %o\r\n",
           dev_name(s.last_dev_type), s.last_dev_unit,
           (unsigned)s.last_addr, s.last_rw ? 'W' : 'R',
           (unsigned)s.last_data, (unsigned)s.last_ident);
    printf("  events %u   dropped %u   (ring %u)\r\n\r\n",
           (unsigned)s.events, (unsigned)s.dropped, (unsigned)NDM_DBG_RING_LEN);
}

static void dbgDump(const char *args)
{
    (void)args;
    dbg_run_view(SINK_STREAM);
}

static void dbgTest(const char *args)
{
    uint32_t nn = 12;
    if (args != NULL && args[0] != '\0')
        nn = (uint32_t)atoi(args);

    /* Turn the stream on, inject synthetic events, and watch them go by until a
     * key is pressed - proves the whole pipe with no bus pins. */
    g_reported_drops = g_dropped;
    g_sink = SINK_STREAM;
    printf("\r\n--- self-test: %u events, press any key to stop ---\r\n", (unsigned)nn);
    dbg_selftest(nn);
    for (;;)
    {
        int c = getchar_timeout_us(0);
        if (c != PICO_ERROR_TIMEOUT)
            break;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    g_sink = SINK_NONE;
    printf("\r\n--- stopped ---\r\n");
}

static void dbgDash(const char *args)
{
    (void)args;
    /* The colour dashboard is Phase 4. The plumbing is ready (dbg_run_view
     * SINK_DASH + the shared filter/state); only the per-event render is TODO,
     * so decline cleanly rather than show a broken screen. */
    printf("dashboard (debugw) view is not implemented yet - Phase 4.\r\n");
}

static void dbgExit(const char *args)
{
    (void)args;
    g_dbg_active = 0;
    g_sink = SINK_NONE;
    console_exit_mode();
}

/* Debug-mode command table (its own prompt). `help` walks this table. */
static const Command DEBUG_COMMANDS[] = {
    { "help",    "this list",                                  handleHelp },
    { "filter",  "set filter: filter [dev] [unit] [msg] | clear", dbgFilter },
    { "filters", "show the current filter",                    dbgFilters },
    { "state",   "show current bus state (last addr/data/irq)", dbgState  },
    { "dump",    "stream matching events (any key stops)",     dbgDump    },
    { "test",    "inject synthetic events then dump [n]",       dbgTest   },
    { "dash",    "colour dashboard view (Phase 4)",            dbgDash    },
    { "exit",    "leave debug mode",                           dbgExit    },
};
#define DEBUG_COUNT (sizeof(DEBUG_COMMANDS) / sizeof(DEBUG_COMMANDS[0]))

void handleDebug(const char *args)
{
    (void)args;
    console_enter_mode(DEBUG_COMMANDS, DEBUG_COUNT, "debug> ");
    printf("\r\ndebug mode - set a 'filter', check 'state', then 'dump'.\r\n");
    printf("'help' lists commands, 'exit' leaves.\r\n");
}

/* --- init -------------------------------------------------------------- */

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
