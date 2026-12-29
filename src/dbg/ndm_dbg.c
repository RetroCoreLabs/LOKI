/**************************************************************************
** BUS DEBUG LOGGER - implementation. See ndm_dbg.h and                    **
** docs/OBSERVABILITY.md (was BUS-DEBUG-LOGGER.md).                      **
**                                                                        **
** This whole TU is compiled only when NDM_ENABLE_DEBUG (CMake gates the   **
** source). The header still defines NDM_DBG_EMIT as a no-op when the      **
** feature is off, so call sites need no #ifdef.                           **
**                                                                        **
** SHAPE. `debug` enters a console sub-shell (`debug>`, like `dos`) - set a **
** FILTER, inspect the live STATE, then start a trace DUMP (line stream) or **
** DASH (ANSI colour dashboard) that renders matching events until any key  **
** returns you to `debug>`. `exit` leaves the mode. The filter, the shared  **
** live state, and dbg_run_view(sink) are shared between the two views -    **
** the dashboard is just a second render SINK.                            **
**                                                                        **
** Timestamps: the producer stamps monotonic time_us_64(); the consumer     **
** renders WALL clock (from the AON timer, timekeep) when the clock is set,  **
** else a +sec.usec-since-boot fallback.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>               /* gmtime_r, struct tm */

#include "pico/stdlib.h"
#include "pico/util/queue.h"    /* queue_t - the transport */
#include "pico/time.h"          /* time_us_64 */
#include "FreeRTOS.h"
#include "task.h"

#include "commands.h"           /* command table + console_enter/exit_mode */
#include "timekeep.h"           /* tk_get_unix_us - wall clock */
#include "ndm_settings.h"       /* persist filter + colour across reboot */
#include "ndm_buscmd.h"         /* reverse channel: force pins / DMA */
#include "ndm_dbglog.h"         /* /log.txt file sink (PSRAM-cached) */
#include "ndm_dbg_fmt.h"        /* pure payload->text body decode (host-tested) */
#include "nd_core1_bridge.h"    /* iolog: enable the core-0 disk-op emitter */
#include "nd_spsc.h"            /* iolog console echo: bounded row ring (drop-on-full) */
#include "tusb.h"               /* tud_cdc_write_available/connected - CDC-ready gate */
#if NDM_ENABLE_FAT
#include "ff.h"                 /* /debug.cfg colour-theme loader */
#include "ndm_fs.h"
#endif
#if NDM_ENABLE_BUSSIM
#include "pico/multicore.h"     /* get_core_num() - which core is emitting        */
#include "nd_spsc.h"            /* lock-free cross-core ring for core-1 events     */
#include "nd_bus_transport.h"   /* virtual-bus harness: inject IOX/IDENT cycles */
#include "nd_bus_virtual.h"
#include "ndm_disccheck.h"      /* a whole disc through a controller */
#include "nd_ndmem.h"           /* virtual ND memory: mem dump/write + floppytest */
#endif
#include "ndm_dbg.h"

#ifndef NDM_DBG_RING_LEN
#define NDM_DBG_RING_LEN 512    /* queue depth (events); overridden by CMake */
#endif

#define NDM_DBG_TASK_STACK  4096                 /* bytes; printf is stack-hungry */
#define NDM_DBG_TASK_PRIO   (tskIDLE_PRIORITY + 1)
#define NDM_DBG_DRAIN_BATCH  64                  /* max drained before yielding   */

/* Dashboard geometry. The terminal is queried at `dash` start (ESC[18t →
 * ESC[8;rows;cols t); on timeout we keep the previous size, defaulting 80x24.
 * The log ring is sized for the tallest terminal we honour. */
#define DASH_HEADER_ROWS 6                       /* title, pins x2, irq, last, sep */
#define DASH_FOOTER_ROWS 2                       /* sep, status                   */
#define DASH_MAX_ROWS    64
#define DASH_MIN_ROWS    10
#define DASH_MAX_COLS    200
#define DASH_MIN_COLS    40
#define DASH_MAX_LOG     (DASH_MAX_ROWS - DASH_HEADER_ROWS - DASH_FOOTER_ROWS)

/* Render sinks - which view (if any) is currently consuming events. STREAM is
 * the line dump; DASH is the colour dashboard; both share the filter, the live
 * state and dbg_run_view(). */
typedef enum { SINK_NONE = 0, SINK_STREAM, SINK_DASH } dbg_sink;

/* Colour on/off (default on). SGR helpers collapse to "" when off. */
static bool g_colour = true;

/* Log pin/interrupt CHANGE events (default OFF - they fire constantly and would
 * drown the meaningful ops). When off they still update the header/state; when
 * on they also appear in the log/stream, for detailed analysis. */
static bool g_log_pins = false;

/* Two INDEPENDENT file-capture intents that happen to share /log.txt:
 *   g_log_full  - `log on`   : the FULL bus trace (LATCH/READ/WRITE/IDENT/...).
 *   g_iolog     - `iolog on` : ONLY resolved disk block ops (NDM_MSG_IO_OP rows).
 * The file is opened when EITHER goes on and closed only when BOTH are off, so a
 * user can watch clean per-op rows without drowning them in the full bus trace,
 * or turn both on to get everything. g_dbg_active (the producer gate for the
 * core-1 bus loop) follows g_log_full, NOT the file being open - iolog rows are
 * emitted straight from the core-0 bridge (see dbg_consume_one / nd_core1_bridge)
 * and do not need the bus loop's macro gate. */
static bool g_log_full = false;
static bool g_iolog    = false;
/* iolog console echo (`iolog con on`): print each disk-op row live to the USB
 * console, independent of the /log.txt file. Only echoes when NO interactive
 * view owns the screen (g_sink == SINK_NONE) - a `dump` already prints IO_OP
 * rows, and a `dash` repaints the whole screen so a stray printf would corrupt
 * it. Low risk (core 1 untouched, queue drops are wait-free), but printf to
 * USB-CDC can lag/stall the console under sustained heavy disk I/O. */
static bool g_iolog_console = false;

/* iolog console-echo ring: rows are queued here by the consumer task and printed
 * by a LOWEST-priority drain task (ioecho_task) that only runs when core 0 has
 * nothing better to do ("print when the CPU is idle"). The drain prints a row
 * ONLY when USB-CDC actually has room for it - otherwise the row WAITS in this
 * ring (no blocking, no loss). The single place a row is ever dropped is when
 * this fixed-size ring is FULL (the producer's try_add fails) - so memory is
 * bounded no matter how hard the disks are hammered. Single producer (the
 * consumer task) + single consumer (the drain task), both core-0 -> nd_spsc. */
#define IOECHO_RING_LEN   64     /* rows; power of two; 64 * sizeof(ndm_msg) ~ 1.5 KB */
#define IOECHO_BURST       8     /* max rows flushed per wake (fairness cap)          */
#define IOECHO_PERIOD_MS  20     /* drain wake period                                 */
#define IOECHO_STACK    3072     /* bytes; printf is stack-hungry                     */
static ndm_msg  g_ioecho_buf[IOECHO_RING_LEN];
static nd_spsc  g_ioecho;
static uint32_t g_ioecho_dropped = 0;   /* rows lost to a FULL ring (never to CDC)    */
#define CC(code) (g_colour ? "\x1b[" code "m" : "")
#define CRST     (g_colour ? "\x1b[0m" : "")

/* --- state ------------------------------------------------------------- */

volatile uint32_t g_dbg_active = 0;              /* the producer gate            */

static queue_t        g_queue;      /* CORE-0 emits only (single-core queue_t)     */

#if NDM_ENABLE_BUSSIM
/* CORE-1 emits go here instead of g_queue. The bus loop is a core-1-pinned SMP
 * task (see nd_busloop.c) and MUST NOT take the queue_t hardware spinlock (it
 * deadlocks against core 0's queue/FreeRTOS spinlocks - the exact hazard
 * FreeRTOSConfig.h calls out).
 * So core-1 events cross to core 0 over a lock-free SPSC ring (single producer =
 * core 1, single consumer = the debug consumer task on core 0). Depth matches
 * g_queue so a burst survives an equal stall. */
#if (NDM_DBG_RING_LEN & (NDM_DBG_RING_LEN - 1)) != 0
#error "NDM_DBG_RING_LEN must be a power of two (nd_spsc requirement)"
#endif
static ndm_msg g_c1evt_buf[NDM_DBG_RING_LEN];
static nd_spsc g_c1evt;
#endif

static ndm_dbg_state  g_state;
static ndm_msg        g_last;                     /* last folded message (header) */
static volatile uint32_t g_dropped = 0;          /* producer bumps on full queue */
static uint32_t       g_reported_drops = 0;      /* consumer's high-water report */
static uint32_t       g_seq = 0;                 /* per-emit sequence            */
static volatile dbg_sink g_sink = SINK_NONE;     /* active render sink           */
static bool           g_inited = false;

/* Wall-clock mapping, sampled when a view starts: wall_us = mono_us + offset. */
static int64_t g_wall_offset_us = 0;
static bool    g_clock_ok = false;

/* Simulated bus state for the reverse command channel (forced pins/irq). While
 * g_sim_bus is true (no real core-1 bus loop yet) the debug consumer executes
 * bus commands by re-emitting them as events; the real loop will flip this. */
static bool     g_sim_bus  = true;
static uint16_t g_sim_pins = 0;
static uint8_t  g_sim_irq  = 0;

/* Dashboard log ring (most recent matching events, up to the tallest screen). */
static ndm_msg g_log[DASH_MAX_LOG];
static int     g_log_head = 0;
static int     g_log_count = 0;

/* Live terminal geometry (queried per dash; persists as "previous size"). */
static int  g_dash_rows = 24;
static int  g_dash_cols = 80;
static char DASH_DASHES[DASH_MAX_COLS + 1];       /* filled with '-' at init */

/* Dashboard help overlay (key 'h') + a force-repaint request from the key loop
 * so a keypress reacts now instead of at the next throttle tick. g_dash_paused
 * freezes the repaint while the in-dash command line (':') is being typed, so
 * the consumer never overwrites what the user is entering (single writer). */
static bool g_dash_help    = false;
static bool g_dash_repaint = false;
static bool g_dash_paused  = false;

/* The filter: -1 in a field = "any". Shared by every sink. */
typedef struct
{
    bool    on;
    int16_t dev_type;   /* ndm_dev_class or -1 */
    int16_t dev_unit;   /* unit or -1          */
    int16_t msg_type;   /* ndm_msg_type or -1  */
} dbg_filter_cfg;
static dbg_filter_cfg g_filter = { false, -1, -1, -1 };

/* Device-class → short name. Keep in lockstep with ndm_dev_class (ndm_dbg.h). */
static const char *DEV_NAMES[NDM_DEV_COUNT] = {
    "BUS", "FLPY", "SMD", "SCSI", "TERM", "LP", "TAPE", "HDLC", "ETH", "RTC", "WD"
};

/* Per-device SGR colour (used for both stream lines and dashboard rows).
 * MUTABLE (not const): the defaults below are the built-in "termcap", and a
 * /debug.cfg file on the SD card can override any of them at boot or via the
 * `theme` command (see dbg_theme_load). Each entry is a full SGR escape
 * ("\x1b[<params>m"); 12 bytes holds up to "\x1b[<7chars>m". */
static char g_dev_color[NDM_DEV_COUNT][12] = {
    "\x1b[37m",  /* BUS  white   */
    "\x1b[33m",  /* FLPY yellow  */
    "\x1b[36m",  /* SMD  cyan    */
    "\x1b[35m",  /* SCSI magenta */
    "\x1b[32m",  /* TERM green   */
    "\x1b[93m",  /* LP   br-yel  */
    "\x1b[34m",  /* TAPE blue    */
    "\x1b[95m",  /* HDLC br-mag  */
    "\x1b[92m",  /* ETH  br-grn  */
    "\x1b[90m",  /* RTC  grey    */
    "\x1b[96m"   /* WD   br-cyan */
};

/* Message-type → short name, indexed by ndm_msg_type (1-based; 0 unused). */
static const char *MSG_NAMES[] = {
    "?", "LATCH", "READ", "WRITE", "PIN", "IRQ", "IDENT", "DEV", "MARK", "IO"
};

/* ND-bus control-signal bit positions in the `pins` bitmask. This is the
 * CONTRACT the future bus loop fills (NDM_MSG_PIN_CHANGE payload: state in the
 * low 16 bits, changed-mask in the high 16). A set bit = signal ASSERTED,
 * abstracting the real active-low electrical level. Names are the ND-100 bus
 * signal names (ND-06.026 bus spec / docs/HARDWARE.md). Keep PIN_NAMES in
 * lockstep with this enum. */
enum
{
    PIN_BAPR = 0, PIN_BIOXE, PIN_BMEM, PIN_BDRY, PIN_BINPUT, PIN_BINACK,
    PIN_BDAP, PIN_OUTIDENT, PIN_BREQ, PIN_INGRANT,
    PIN_BINT10, PIN_BINT11, PIN_BINT12, PIN_BINT13,
    PIN_COUNT
};
static const char *PIN_NAMES[PIN_COUNT] = {
    "BAPR", "BIOXE", "BMEM", "BDRY", "BINPUT", "BINACK",
    "BDAP", "OUTIDENT", "BREQ", "INGRANT",
    "BINT10", "BINT11", "BINT12", "BINT13"
};
#define PBIT(b) (1u << (b))

/* Parse a pin name (case-insensitive). Returns -1 if unknown. */
static int pin_from_name(const char *s)
{
    int i;
    for (i = 0; i < PIN_COUNT; i++)
        if (strcasecmp(s, PIN_NAMES[i]) == 0)
            return i;
    return -1;
}

static const char *dev_name(uint8_t t)
{
    return (t < NDM_DEV_COUNT) ? DEV_NAMES[t] : "?";
}

static const char *dev_color(uint8_t t)
{
    return (g_colour && t < NDM_DEV_COUNT) ? g_dev_color[t] : "";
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

/* --- timestamp formatting ---------------------------------------------- */

/* Sample the wall/monotonic offset once, when a view starts. */
static void dbg_sync_clock(void)
{
    int64_t w;
    if (tk_get_unix_us(&w))
    {
        g_wall_offset_us = w - (int64_t)time_us_64();
        g_clock_ok = true;
    }
    else
    {
        g_clock_ok = false;
    }
}

/* Format a producer monotonic timestamp as wall clock (HH:MM:SS.uuuuuu, UTC)
 * when the clock is set, else +sec.usec since boot. */
static void fmt_ts(uint64_t mono_us, char *out, size_t n)
{
    if (g_clock_ok)
    {
        int64_t   w    = (int64_t)mono_us + g_wall_offset_us;
        time_t    secs = (time_t)(w / 1000000);
        unsigned  us   = (unsigned)(w % 1000000);
        struct tm tmv;
        gmtime_r(&secs, &tmv);
        snprintf(out, n, "%02d:%02d:%02d.%06u",
                 tmv.tm_hour, tmv.tm_min, tmv.tm_sec, us);
    }
    else
    {
        unsigned long long s  = mono_us / 1000000ULL;
        unsigned           us = (unsigned)(mono_us % 1000000ULL);
        snprintf(out, n, "+%llu.%06u", s, us);
    }
}

/* --- event formatting -------------------------------------------------- */

/* fmt_body (the pure payload->text decode) now lives in ndm_dbg_fmt.c so it can
 * be host unit-tested with no pico-sdk/console/clock. Everything below stays
 * here because it touches the wall-clock globals. */

/* One event → "ts  DEV/unit  BODY [ERR]" (no colour; caller wraps). */
static void fmt_event(const ndm_msg *m, char *buf, size_t n)
{
    char ts[24], body[52];
    fmt_ts(m->ts_us, ts, sizeof ts);
    ndm_dbg_fmt_body(m, body, sizeof body);
    snprintf(buf, n, "%-15s %-4s/%u  %s%s", ts, dev_name(m->dev_type),
             m->dev_unit, body, (m->flags & NDM_F_ERROR) ? " ERR" : "");
}

/* One event as a FULLY-DATED line for the /log.txt file sink: prefix the
 * calendar date (the on-screen views only show the time-of-day) so a saved log
 * is self-describing across midnight. Falls back to the plain line when the
 * wall clock is unset (fmt_event then carries a "+boot" relative stamp). The
 * device class + unit are already in fmt_event ("SMD /2"), so the file lines
 * are tagged by device + thumbwheel id as requested. */
static void fmt_event_log(const ndm_msg *m, char *buf, size_t n)
{
    char ev[96];
    fmt_event(m, ev, sizeof ev);

    if (g_clock_ok)
    {
        int64_t   w    = (int64_t)m->ts_us + g_wall_offset_us;
        time_t    secs = (time_t)(w / 1000000);
        struct tm tmv;
        gmtime_r(&secs, &tmv);
        snprintf(buf, n, "%04d-%02d-%02d %s",
                 tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday, ev);
    }
    else
    {
        snprintf(buf, n, "%s", ev);
    }
}

/* --- producer ---------------------------------------------------------- */

/* In SRAM: core 1 calls it at every interrupt change, and code that has to come
 * from the flash first takes 18 us there (measured), more than the ND-100 waits. */
void __not_in_flash_func(ndm_dbg_emit)(uint8_t msg_type, uint8_t dev_type, uint8_t dev_unit,
                  uint8_t flags, uint32_t payload)
{
    ndm_msg m;

    if (!g_inited)
        return;

    m.ts_us    = time_us_64();
    m.seq      = ++g_seq;
    m.msg_type = msg_type;
    m.dev_type = dev_type;
    m.dev_unit = dev_unit;
    m.flags    = flags;
    m.payload  = payload;

#if NDM_ENABLE_BUSSIM
    /* CORE 1 (the core-1-pinned bus task) must never touch the queue_t spinlock -
     * route its events over the lock-free SPSC ring instead. get_core_num() is
     * a plain SIO read, safe on either core. */
    if (get_core_num() != 0u)
    {
        /* The bus interrupt and the bus task both come here: one at a time. */
        const uint32_t was = save_and_disable_interrupts();

        if (!nd_spsc_try_add(&g_c1evt, &m))   /* core 1 PRODUCER; wait-free */
            g_dropped++;
        restore_interrupts(was);
        return;
    }
#endif

    /* CORE 0: wait-free enqueue. A full queue drops and counts, never blocks. */
    if (!queue_try_add(&g_queue, &m))
        g_dropped++;
}

/* --- consumer: fold + render ------------------------------------------- */

static void dbg_fold(const ndm_msg *m)
{
    g_state.events++;
    g_state.last_ts_us    = m->ts_us;
    g_state.last_dev_type = m->dev_type;
    g_state.last_dev_unit = m->dev_unit;
    g_last = *m;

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

/* Stream sink: one coloured line per event. */
static void dbg_print(const ndm_msg *m)
{
    char line[96];
    fmt_event(m, line, sizeof line);
    printf("%s%s%s\r\n", dev_color(m->dev_type), line, CRST);
}

/* Dashboard sink: remember the event for the scrolling log. */
static void dbg_log_push(const ndm_msg *m)
{
    g_log[g_log_head] = *m;
    g_log_head = (g_log_head + 1) % DASH_MAX_LOG;
    if (g_log_count < DASH_MAX_LOG)
        g_log_count++;
}

/* Truncate a plain (colour-free) string to at most `max` visible chars. */
static void clip(char *s, int max)
{
    if (max >= 0 && (int)strlen(s) > max)
        s[max] = '\0';
}

/* Query the terminal size: send ESC[18t and parse ESC[8;rows;cols t within a
 * ~200 ms budget. @return true and fills rows/cols on a complete reply, else
 * false (caller keeps the previous size / 80x24 default). Runs in the console
 * task during dash setup, before the render sink is armed - so it owns input. */
static bool dash_query_size(int *rows, int *cols)
{
    absolute_time_t deadline;
    int state = 0, r = 0, c = 0;

    printf("\x1b[18t");
    fflush(stdout);

    deadline = make_timeout_time_ms(200);
    while (!time_reached(deadline))
    {
        int ch = getchar_timeout_us(2000);
        if (ch == PICO_ERROR_TIMEOUT)
            continue;

        /* Recognise ESC [ 8 ; <rows> ; <cols> t ; any mismatch resets. */
        switch (state)
        {
        case 0: state = (ch == 0x1B) ? 1 : 0; break;
        case 1: state = (ch == '[')  ? 2 : 0; break;
        case 2: state = (ch == '8')  ? 3 : 0; break;
        case 3: if (ch == ';') { state = 4; r = 0; } else state = 0; break;
        case 4:
            if (ch >= '0' && ch <= '9') r = r * 10 + (ch - '0');
            else if (ch == ';')        { state = 5; c = 0; }
            else                        state = 0;
            break;
        case 5:
            if (ch >= '0' && ch <= '9') c = c * 10 + (ch - '0');
            else if (ch == 't')
            {
                if (r > 0 && c > 0) { *rows = r; *cols = c; return true; }
                state = 0;
            }
            else state = 0;
            break;
        default: state = 0; break;
        }
    }
    return false;
}

/* One row of named ND-bus pins with their values (green=asserted, grey=0). */
static void dash_pins_row(uint16_t pins, int from, int to)
{
    int i;
    for (i = from; i < to && i < PIN_COUNT; i++)
    {
        bool on = ((pins >> i) & 1u) != 0;
        printf(" %s%-8s:%d%s", on ? CC("1;32") : CC("90"),
               PIN_NAMES[i], on ? 1 : 0, CRST);
    }
    printf("\x1b[K\r\n");
}

/* Full dashboard repaint (in-place, cursor-home + clear-to-EOL per line so it
 * does not flicker). Single writer = the consumer task. Uses the queried
 * terminal geometry (g_dash_rows/cols); long lines are clipped to width. */
static void render_dash(void)
{
    ndm_dbg_state s = g_state;
    char clk[24], buf[DASH_MAX_COLS + 1];
    int  i, r, start, visible, logrows;
    int  seplen  = (g_dash_cols > 1) ? (g_dash_cols - 1) : 1;
    int  textmax = (g_dash_cols > 3) ? (g_dash_cols - 2) : 1;  /* lead space + reset */

    logrows = g_dash_rows - DASH_HEADER_ROWS - DASH_FOOTER_ROWS;
    if (logrows < 1)            logrows = 1;
    if (logrows > DASH_MAX_LOG) logrows = DASH_MAX_LOG;

    fmt_ts(time_us_64(), clk, sizeof clk);

    printf("\x1b[H");   /* home */

    /* Row 1: title + clock + bus phase. Rows 2-3: named pins + values. */
    printf("%s NDModulE bus monitor %s  %s%s%s   phase %s%-5s%s\x1b[K\r\n",
           CC("1;37"), CRST, CC("36"), clk, CRST,
           CC("33"), (s.phase == 2) ? "WRITE" : (s.phase == 1) ? "READ" : "idle",
           CRST);
    dash_pins_row(s.pins, 0, 7);
    dash_pins_row(s.pins, 7, PIN_COUNT);

    printf(" IRQ ");
    for (i = 0; i < 4; i++)
    {
        int  lvl = 10 + i;
        bool on  = ((s.irq_sum >> i) & 1u) != 0;
        printf(" %s%d%s", on ? CC("1;31") : CC("90"), lvl, CRST);
    }
    printf("     sum=%02x\x1b[K\r\n", (unsigned)s.irq_sum);

    fmt_event(&g_last, buf, sizeof buf);
    clip(buf, textmax);
    printf(" last %s%s%s\x1b[K\r\n", dev_color(g_last.dev_type), buf, CRST);
    printf("%.*s\x1b[K\r\n", seplen, DASH_DASHES);

    /* Log rows, oldest → newest; blank-pad the rest so the frame is stable. */
    visible = (g_log_count < logrows) ? g_log_count : logrows;
    start   = (g_log_head - visible + DASH_MAX_LOG * 4) % DASH_MAX_LOG;
    for (r = 0; r < logrows; r++)
    {
        if (r < visible)
        {
            int idx = (start + r) % DASH_MAX_LOG;
            fmt_event(&g_log[idx], buf, sizeof buf);
            clip(buf, textmax);
            printf(" %s%s%s\x1b[K\r\n", dev_color(g_log[idx].dev_type), buf, CRST);
        }
        else
        {
            printf("\x1b[K\r\n");
        }
    }

    printf("%.*s\x1b[K\r\n", seplen, DASH_DASHES);
    printf(" ev %u drop %u  filter:%s pinlog:%s  %dx%d  [1-9 : h q]\x1b[K",
           (unsigned)s.events, (unsigned)s.dropped, g_filter.on ? "on" : "off",
           g_log_pins ? "on" : "off", g_dash_cols, g_dash_rows);
    fflush(stdout);
}

/* Help overlay for the dashboard (key 'h'): the demo-scenario legend. Aligned
 * with SPACES (never tabs) so it copies out cleanly. */
static void render_help(void)
{
    printf("\x1b[2J\x1b[H");
    printf("%s NDModulE dash - demo scenarios %s\x1b[K\r\n\r\n", CC("1;37"), CRST);
    printf("   1   IOX read (SMD)          BAPR > BIOXE+BINPUT > BINACK > BDRY\x1b[K\r\n");
    printf("   2   IOX write (floppy)      BAPR > BIOXE > BDRY\x1b[K\r\n");
    printf("   3   interrupt + IDENT       BINT11 > OUTIDENT           (level 11)\x1b[K\r\n");
    printf("   4   DMA read (SMD)          BREQ > INGRANT > BMEM+BAPR > BDRY\x1b[K\r\n");
    printf("   5   DMA write (SMD)         BREQ > INGRANT > BMEM+BAPR > BDRY\x1b[K\r\n");
    printf("   6   terminal rx + tx        BINT12 > OUTIDENT, then BINT10\x1b[K\r\n");
    printf("   7   SMD seek + irq          BINT11 > OUTIDENT           (level 11)\x1b[K\r\n");
    printf("   8   line printer output     BINT10 > OUTIDENT           (level 10)\x1b[K\r\n");
    printf("   9   SCSI error              BAPR > BIOXE+BINPUT  (ERR)\x1b[K\r\n");
    printf("\r\n%s keys %s\x1b[K\r\n", CC("1;37"), CRST);
    printf("   1-9  run a scenario     :   command mode - bottom pane (ESC returns)\x1b[K\r\n");
    printf("   h    this help          q   quit dash    (any key here: back)\x1b[K\r\n");
    fflush(stdout);
}

/* SIMULATED bus-command executor. Until the real core-1 bus loop exists, the
 * debug consumer runs this on each queued command: it maintains a simulated
 * pin/irq state and re-emits the effect as events, so `set`/`int`/`dma` show up
 * on the dashboard exactly as a real bus op would. The real loop will instead
 * drive GPIO/PIO and this function is dropped (g_sim_bus -> false). */
static void dbg_bus_sim_exec(const ndm_bus_cmd *c)
{
    switch (c->type)
    {
    case NDM_CMD_SET_PIN:
    {
        uint16_t bit = (c->arg8 < PIN_COUNT) ? (uint16_t)(1u << c->arg8) : 0u;
        if (c->arg16 & 1u) g_sim_pins |= bit;
        else               g_sim_pins &= (uint16_t)~bit;
        ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, g_sim_pins);
        break;
    }
    case NDM_CMD_PULSE_INT:
    {
        int lvl = c->arg8;
        if (lvl < 10 || lvl > 13)
            break;
        {
            uint16_t pbit = (uint16_t)(1u << (PIN_BINT10 + (lvl - 10)));
            uint8_t  ibit = (uint8_t)(1u << (lvl - 10));
            if (c->arg16 & 1u) { g_sim_pins |= pbit;  g_sim_irq |= ibit; }
            else               { g_sim_pins &= (uint16_t)~pbit; g_sim_irq &= (uint8_t)~ibit; }
            ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, g_sim_pins);
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0,
                         g_sim_irq | ((uint32_t)lvl << 8));
        }
        break;
    }
    case NDM_CMD_FORCE_DMA:
    {
        uint16_t dma = (uint16_t)(g_sim_pins | PBIT(PIN_BREQ) | PBIT(PIN_INGRANT) |
                                  PBIT(PIN_BMEM) | PBIT(PIN_BAPR));
        int  words = c->arg16;
        bool wr    = (c->arg8 & 1u) != 0;
        int  i;
        if (words < 1)  words = 1;
        if (words > 32) words = 32;
        ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, dma);
        for (i = 0; i < words; i++)
            ndm_dbg_emit(wr ? NDM_MSG_DATA_WRITE : NDM_MSG_DATA_READ,
                         NDM_DEV_SMD, 0, wr ? NDM_F_WRITE : 0,
                         (c->addr + (uint32_t)i) & 0xFFFFu);
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_SMD, 0, 0, wr ? 2u : 1u);
        ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, g_sim_pins); /* release */
        break;
    }
    case NDM_CMD_CLEAR:
        g_sim_pins = 0;
        g_sim_irq  = 0;
        ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        break;
    default:
        break;
    }
}

/* Fold + filter + render ONE event. Shared by both drains (core-0 g_queue and
 * core-1 g_c1evt), so the two ingress paths cannot drift apart. *dirty is set
 * when the dashboard header needs a repaint. */
static void dbg_consume_one(const ndm_msg *m, bool *dirty)
{
    dbg_fold(m);
    if (!filter_match(m))
        return;

    /* Pin/interrupt CHANGE events are high-frequency noise: unless logpins is
     * on, keep them OUT of the log/stream. They still updated the header/state
     * via dbg_fold() above. */
    {
        bool noisy = (m->msg_type == NDM_MSG_PIN_CHANGE ||
                      m->msg_type == NDM_MSG_IRQ_CHANGE);
        bool show  = g_log_pins || !noisy;

        /* File sink is INDEPENDENT of the interactive view: it captures whenever
         * the file is open, whether or not dump/dash is up. There are two
         * independent capture intents (see g_log_full / g_iolog):
         *   - IO_OP rows go to the file when `iolog` is on (a clean one-line-per
         *     disk-op trace, with NONE of the bus firehose).
         *   - every other event goes to the file only under a FULL `log on`, and
         *     with the same show-filter as the screen so /log.txt matches it.
         * Either intent is enough to have opened the file (ndm_dbglog_active). */
        {
            bool to_file = (m->msg_type == NDM_MSG_IO_OP) ? g_iolog
                                                          : (g_log_full && show);
            if (to_file && ndm_dbglog_active())
            {
                char line[128];
                fmt_event_log(m, line, sizeof line);
                ndm_dbglog_write(line);
            }

            /* iolog console echo: only when a disk-op row is wanted on the
             * console AND no interactive view owns the screen (a `dump` already
             * prints IO_OP; a `dash` would be corrupted by a stray line). We do
             * NOT print here - printing on this task is what could block on a
             * busy CDC. Instead queue the row into the bounded echo ring; the
             * lowest-priority drain task prints it when the CPU is idle and CDC
             * has room. Drop (counted) ONLY if the ring is full - never a stall. */
            if (m->msg_type == NDM_MSG_IO_OP && g_iolog_console &&
                g_sink == SINK_NONE)
            {
                if (!nd_spsc_try_add(&g_ioecho, m))   /* single producer */
                    g_ioecho_dropped++;
            }
        }

        if (g_sink == SINK_STREAM)
        {
            if (show)
                dbg_print(m);
        }
        else if (g_sink == SINK_DASH)
        {
            if (show)
                dbg_log_push(m);
            *dirty = true;   /* header always reflects pin/irq changes */
        }
    }
}

static void dbg_consumer_task(void *pv)
{
    ndm_msg  m;
    uint64_t last_paint = 0;
    bool     dirty = false;
    (void)pv;

    for (;;)
    {
        int n = 0;

        /* Execute any pending reverse-channel bus commands (sim stand-in for
         * the core-1 bus loop). Real loop: move this drain to core 1. */
        if (g_sim_bus)
        {
            ndm_bus_cmd cmd;
            while (ndm_buscmd_try_get(&cmd))
                dbg_bus_sim_exec(&cmd);
        }

        /* Drain even with no sink so the shared state stays current for
         * `state` and the queues never back up. Core-0 emits (g_queue) and
         * core-1 emits (g_c1evt SPSC ring) are folded through the SAME path. */
        while (queue_try_remove(&g_queue, &m))
        {
            dbg_consume_one(&m, &dirty);
            if (++n >= NDM_DBG_DRAIN_BATCH)
                break;
        }
#if NDM_ENABLE_BUSSIM
        while (nd_spsc_try_remove(&g_c1evt, &m))   /* core 0 CONSUMER */
        {
            dbg_consume_one(&m, &dirty);
            if (++n >= NDM_DBG_DRAIN_BATCH)
                break;
        }
#endif

        /* Surface producer drops (loss must be visible, not silent). */
        {
            uint32_t d = g_dropped;
            g_state.dropped = d;
            if (g_sink == SINK_STREAM && d != g_reported_drops)
            {
                printf("  <%u events dropped>\r\n", (unsigned)(d - g_reported_drops));
                g_reported_drops = d;
            }
        }

        /* Dashboard repaint: throttle to ~10 Hz on change, plus a ~4 Hz clock
         * tick so the header time advances even when the bus is quiet. */
        if (g_sink == SINK_DASH && !g_dash_paused)
        {
            uint64_t now = time_us_64();
            bool due = g_dash_repaint ||
                       (dirty && now - last_paint >= 100000) ||
                       now - last_paint >= 250000;
            if (due)
            {
                if (g_dash_help) render_help();   /* single writer: help XOR frame */
                else             render_dash();
                last_paint = now;
                dirty = false;
                g_dash_repaint = false;
            }
        }

        /* Poll fast while a view OR the file log is consuming (keep the queue
         * from backing up); idle slowly otherwise. */
        vTaskDelay(pdMS_TO_TICKS(
            (g_sink != SINK_NONE || ndm_dbglog_active()) ? 5 : 50));
    }
}

/* --- canned demo scenarios (TEMPORARY) --------------------------------- *
 * Keys 1-9 in the dashboard fire one of these: a short, delayed sequence of
 * pin changes + log events that mimics a real bus operation, so the header
 * pins animate and the log fills WITHOUT a real bus loop. This is scaffolding
 * to exercise the monitor; it is emitted from core 0 (bypassing the gate) and
 * goes away once the real core-1 bus loop drives NDM_DBG_EMIT for real. */

static void scp(uint16_t state)   /* set absolute pin state, then let it show */
{
    ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0, state);
    vTaskDelay(pdMS_TO_TICKS(120));
}

static void dbg_scenario(int n)
{
    switch (n)
    {
    case 1: {   /* IOX READ (SMD) */
        uint16_t p = 0;
        scp(p |= PBIT(PIN_BAPR));
        ndm_dbg_emit(NDM_MSG_ADDR_LATCH, NDM_DEV_SMD, 0, 0, 0154000u);
        scp(p |= PBIT(PIN_BIOXE) | PBIT(PIN_BINPUT));
        scp(p |= PBIT(PIN_BINACK));
        ndm_dbg_emit(NDM_MSG_DATA_READ, NDM_DEV_SMD, 0, 0, 0123u);
        scp(p |= PBIT(PIN_BDRY));
        scp(0);
        break; }
    case 2: {   /* IOX WRITE (floppy) */
        uint16_t p = 0;
        scp(p |= PBIT(PIN_BAPR));
        ndm_dbg_emit(NDM_MSG_ADDR_LATCH, NDM_DEV_FLOPPY, 0, NDM_F_WRITE, 01560u);
        scp(p |= PBIT(PIN_BIOXE));
        ndm_dbg_emit(NDM_MSG_DATA_WRITE, NDM_DEV_FLOPPY, 0, NDM_F_WRITE, 0200u);
        scp(p |= PBIT(PIN_BDRY));
        scp(0);
        break; }
    case 3: {   /* INTERRUPT + IDENT read (SMD, level 11) */
        scp(PBIT(PIN_BINT11));
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, (1u << 1) | (11u << 8));
        scp(PBIT(PIN_BINT11) | PBIT(PIN_OUTIDENT));
        ndm_dbg_emit(NDM_MSG_IDENT, NDM_DEV_SMD, 0, 0, 021u | (11u << 16));
        scp(0);
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        break; }
    case 4: {   /* DMA READ (SMD): BREQ/INGRANT, then words to memory */
        uint16_t p = 0; int i;
        scp(p |= PBIT(PIN_BREQ));
        scp(p |= PBIT(PIN_INGRANT));
        scp(p |= PBIT(PIN_BMEM) | PBIT(PIN_BAPR));
        for (i = 0; i < 3; i++)
            ndm_dbg_emit(NDM_MSG_DATA_READ, NDM_DEV_SMD, 0, 0, 01000u + (uint32_t)i);
        scp(p |= PBIT(PIN_BDRY));
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_SMD, 0, 0, 1u);   /* dma done */
        scp(0);
        break; }
    case 5: {   /* DMA WRITE (SMD) */
        uint16_t p = 0; int i;
        scp(p |= PBIT(PIN_BREQ));
        scp(p |= PBIT(PIN_INGRANT));
        scp(p |= PBIT(PIN_BMEM) | PBIT(PIN_BAPR));
        for (i = 0; i < 3; i++)
            ndm_dbg_emit(NDM_MSG_DATA_WRITE, NDM_DEV_SMD, 0, NDM_F_WRITE, 02000u + (uint32_t)i);
        scp(p |= PBIT(PIN_BDRY));
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_SMD, 0, 0, 2u);
        scp(0);
        break; }
    case 6: {   /* TERMINAL rx (level 12) then tx (level 10) */
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_TERMINAL, 0, 0, 'A');
        scp(PBIT(PIN_BINT12));
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, (1u << 2) | (12u << 8));
        scp(PBIT(PIN_BINT12) | PBIT(PIN_OUTIDENT));
        ndm_dbg_emit(NDM_MSG_IDENT, NDM_DEV_TERMINAL, 0, 0, 01u | (12u << 16));
        scp(0);
        ndm_dbg_emit(NDM_MSG_DATA_WRITE, NDM_DEV_TERMINAL, 0, NDM_F_WRITE, 'A');
        scp(PBIT(PIN_BINT10));
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, (1u << 0) | (10u << 8));
        scp(0);
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        break; }
    case 7: {   /* SMD seek then interrupt (level 11) */
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_SMD, 0, 0, 0300u);   /* seek cyl */
        scp(PBIT(PIN_BINT11));
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, (1u << 1) | (11u << 8));
        scp(PBIT(PIN_BINT11) | PBIT(PIN_OUTIDENT));
        ndm_dbg_emit(NDM_MSG_IDENT, NDM_DEV_SMD, 0, 0, 021u | (11u << 16));
        scp(0);
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        break; }
    case 8: {   /* LINE PRINTER output (level 10) */
        ndm_dbg_emit(NDM_MSG_DATA_WRITE, NDM_DEV_LINEPRINTER, 0, NDM_F_WRITE, 'H');
        ndm_dbg_emit(NDM_MSG_DATA_WRITE, NDM_DEV_LINEPRINTER, 0, NDM_F_WRITE, 'I');
        scp(PBIT(PIN_BINT10));
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, (1u << 0) | (10u << 8));
        scp(PBIT(PIN_BINT10) | PBIT(PIN_OUTIDENT));
        ndm_dbg_emit(NDM_MSG_IDENT, NDM_DEV_LINEPRINTER, 0, 0, 03u | (10u << 16));
        scp(0);
        ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0, 0);
        break; }
    case 9: {   /* ERROR: SCSI read that faults */
        uint16_t p = 0;
        scp(p |= PBIT(PIN_BAPR));
        ndm_dbg_emit(NDM_MSG_ADDR_LATCH, NDM_DEV_SCSI, 0, 0, 01540u);
        scp(p |= PBIT(PIN_BIOXE) | PBIT(PIN_BINPUT));
        ndm_dbg_emit(NDM_MSG_DATA_READ, NDM_DEV_SCSI, 0, NDM_F_ERROR, 0177777u);
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, NDM_DEV_SCSI, 0, NDM_F_ERROR, 077u);
        scp(0);
        break; }
    default:
        break;
    }
}

/* Runs one typed command from the in-dash command line (defined with the other
 * command handlers below). */
static void dash_exec(char *line);

/* In-dash command console (key ':'). Opens a bottom PANE - a separator plus a
 * DECSTBM scroll region sized to a fraction of the screen - so several commands
 * and their (possibly multi-line) responses have room and scroll there, while
 * the dashboard header stays visible, frozen, above. ESC returns to the full
 * dashboard. The repaint is paused throughout so the consumer never fights the
 * pane (single writer). */
static void dash_command_mode(void)
{
    char cmd[80];
    int  cmd_rows = g_dash_rows / 3;
    int  top, seplen;

    if (cmd_rows < 4)  cmd_rows = 4;
    if (cmd_rows > 10) cmd_rows = 10;
    if (cmd_rows > g_dash_rows - 1) cmd_rows = g_dash_rows - 1;
    top    = g_dash_rows - cmd_rows + 1;              /* first pane row        */
    seplen = (g_dash_cols > 1) ? (g_dash_cols - 1) : 1;
    if (seplen > DASH_MAX_COLS) seplen = DASH_MAX_COLS;

    g_dash_paused = true;

    printf("\x1b[%d;1H%.*s\x1b[K", top - 1, seplen, DASH_DASHES); /* separator  */
    printf("\x1b[%d;%dr", top, g_dash_rows);          /* scroll region = pane   */
    printf("\x1b[%d;1H\x1b[J", top);                  /* clear the pane         */
    printf("%s command mode %s- ESC returns to dash\r\n", CC("1;37"), CRST);

    for (;;)
    {
        int len = 0;
        printf("%scmd>%s ", CC("36"), CRST);
        fflush(stdout);
        for (;;)
        {
            int k = getchar_timeout_us(0);
            if (k == PICO_ERROR_TIMEOUT) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }
            if (k == '\r' || k == '\n') { cmd[len] = '\0'; break; }
            if (k == 0x1B)              { len = -1; break; }          /* ESC     */
            if (k == 0x08 || k == 0x7F)
            {
                if (len > 0) { len--; printf("\b \b"); fflush(stdout); }
                continue;
            }
            if (k >= 0x20 && k < 0x7F && len < (int)sizeof(cmd) - 1)
            {
                cmd[len++] = (char)k;
                putchar(k);
                fflush(stdout);
            }
        }
        if (len < 0)            /* ESC -> leave command mode */
            break;
        printf("\r\n");
        if (len > 0)
            dash_exec(cmd);     /* response scrolls within the pane */
    }

    printf("\x1b[r");           /* reset scroll region to the whole screen */
    g_dash_paused = false;
    g_dash_repaint = true;      /* full dashboard repaint on return */
}

/* The producer gate (g_dbg_active) must be ON whenever ANY consumer wants
 * events: an interactive view (dump/dash) OR the /log.txt file sink. Recompute
 * it from BOTH so starting/stopping one never starves the other - e.g. leaving
 * the dash must not stop an active file log. */
static void dbg_refresh_active(void)
{
    /* The bus loop's producer gate follows the FULL-trace intent (and any live
     * view). iolog alone leaves it OFF: those rows come from the core-0 bridge
     * via ndm_dbg_emit() directly, not through the g_dbg_active-gated macro, so
     * enabling iolog must NOT wake the whole bus-event firehose. */
    g_dbg_active = (g_sink != SINK_NONE || g_log_full) ? 1u : 0u;
}

/* --- the reusable "run a view until a key" loop ------------------------ *
 * initial_scenario > 0 fires that demo scenario once the view is armed (used by
 * the `scenario <n>` command so you drop straight into the dashboard). */
static void dbg_run_view(dbg_sink sink, int initial_scenario)
{
    dbg_sync_clock();
    g_reported_drops = g_dropped;

    if (sink == SINK_DASH)
    {
        int qr, qc;
        /* Ask the terminal its size; keep the previous (default 80x24) on
         * timeout. Do this BEFORE arming the render sink so we own the input. */
        if (dash_query_size(&qr, &qc))
        {
            if (qr < DASH_MIN_ROWS) qr = DASH_MIN_ROWS;
            if (qr > DASH_MAX_ROWS) qr = DASH_MAX_ROWS;
            if (qc < DASH_MIN_COLS) qc = DASH_MIN_COLS;
            if (qc > DASH_MAX_COLS) qc = DASH_MAX_COLS;
            g_dash_rows = qr;
            g_dash_cols = qc;
        }
        g_log_count = 0;
        g_log_head  = 0;
        g_dash_help = false;
        g_dash_repaint = false;
        g_dash_paused = false;
        printf("\x1b[2J\x1b[H\x1b[?25l");   /* clear, home, hide cursor */
    }
    else
    {
        printf("\r\n--- trace dump: press any key to stop ---\r\n");
    }

    g_sink       = sink;
    dbg_refresh_active();                    /* let a real producer flow too */

    if (sink == SINK_DASH && initial_scenario > 0)
        dbg_scenario(initial_scenario);

    for (;;)
    {
        int c = getchar_timeout_us(0);
        if (c == PICO_ERROR_TIMEOUT)
        {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        if (sink != SINK_DASH)
            break;               /* plain stream dump: any key exits */

        /* Dashboard keys:
         *   help up -> any key dismisses it
         *   1-9     -> fire a demo scenario (live)
         *   h       -> scenario/command help
         *   :       -> in-dash command line (type set/int/dma/scenario/filter)
         *   q / ESC -> exit dash; other keys are ignored (no accidental exit) */
        if (g_dash_help)
        {
            g_dash_help = false;
            g_dash_repaint = true;
            continue;
        }
        if (c >= '1' && c <= '9')
        {
            dbg_scenario(c - '0');
            continue;
        }
        if (c == 'h' || c == 'H')
        {
            g_dash_help = true;
            g_dash_repaint = true;
            continue;
        }
        if (c == ':')
        {
            dash_command_mode();   /* bottom console pane; ESC returns here */
            continue;
        }
        if (c == 'q' || c == 'Q')
            break;
        /* ESC and any other key: ignored (only 'q' quits dash) */
    }

    g_sink       = SINK_NONE;
    dbg_refresh_active();   /* keep events flowing if the file log is still on */

    if (sink == SINK_DASH)
        printf("\x1b[?25h\x1b[r\x1b[2J\x1b[H");  /* cursor, reset region, clear */
    else
        printf("\r\n--- stopped ---\r\n");
}

/* --- self-test producer ------------------------------------------------ */

static void dbg_selftest(uint32_t n)
{
    uint32_t i;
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
            /* level-11 active: sum bit (11-10)=1, level field 11 */
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0u, 0u,
                         (1u << 1) | (11u << 8));
            break;
        default:
            ndm_dbg_emit(NDM_MSG_IDENT, dev, unit, 0u, 021u | (11u << 16));
            break;
        }
    }
}

/* --- persistence (flash) ----------------------------------------------- *
 * Filter + colour survive reboot via the last flash sector (no SD needed). */

static void dbg_settings_save(void)
{
    ndm_settings s;
    s.dbg_colour      = g_colour ? 1u : 0u;
    s.dbg_filter_on   = g_filter.on ? 1u : 0u;
    s.dbg_filter_dev  = g_filter.dev_type;
    s.dbg_filter_unit = g_filter.dev_unit;
    s.dbg_filter_msg  = g_filter.msg_type;
    s.dbg_log_pins    = g_log_pins ? 1u : 0u;
    if (!ndm_settings_save(&s))
        printf("  (this debug setting is not kept over a restart: the flash is not written\r\n"
               "   while the ND-100 uses LOKI's memory, or the write failed)\r\n");
}

static void dbg_settings_load(void)
{
    ndm_settings s;
    if (!ndm_settings_load(&s))
        return;   /* blank/old/corrupt sector - keep defaults */
    g_colour          = (s.dbg_colour != 0);
    g_filter.on       = (s.dbg_filter_on != 0);
    g_filter.dev_type = s.dbg_filter_dev;
    g_filter.dev_unit = s.dbg_filter_unit;
    g_filter.msg_type = s.dbg_filter_msg;
    g_log_pins        = (s.dbg_log_pins != 0);
}

/* --- colour theme (/debug.cfg) ----------------------------------------- *
 * The built-in DEV colours (g_dev_color) are the default "termcap"; an
 * optional /debug.cfg on the SD card overrides them without a rebuild. This
 * is intentionally plain ANSI (no VT220 needed) and file-driven so a user can
 * retune the palette for their own terminal. */

#if NDM_ENABLE_FAT
/* Apply one "dev.<class> = <SGR>" override, e.g. dev.smd = 1;36. */
static void theme_set_dev(const char *name, const char *sgr)
{
    int d = dev_from_name(name);
    if (d < 0 || sgr[0] == '\0')
        return;
    snprintf(g_dev_color[d], sizeof g_dev_color[d], "\x1b[%sm", sgr);
}

/* Read /debug.cfg (optional) and apply colour overrides. Lines:
 *     colour = on|off              (also spelled "color")
 *     dev.<class> = <SGR params>   e.g.  dev.smd = 1;36
 * '#' comments and blanks are skipped; unknown keys/classes are ignored.
 * @return number of overrides applied, or -1 if the card is unavailable. */
static int dbg_theme_load(void)
{
    FIL  f;
    char line[96];
    int  applied = 0;

    if (ndm_fs_mount() != FR_OK)
        return -1;

    if (f_open(&f, "/debug.cfg", FA_READ) == FR_OK)
    {
        while (f_gets(line, sizeof line, &f) != NULL)
        {
            char *p = line, *eq, *key, *val, *k, *v;

            while (*p == ' ' || *p == '\t') p++;
            if (*p == '#' || *p == '\0' || *p == '\r' || *p == '\n')
                continue;
            eq = strchr(p, '=');
            if (eq == NULL)
                continue;
            *eq = '\0';
            key = p;
            val = eq + 1;

            /* trim: key trailing ws; value leading ws + trailing ws/EOL */
            k = key + strlen(key);
            while (k > key && (k[-1] == ' ' || k[-1] == '\t')) *--k = '\0';
            while (*val == ' ' || *val == '\t') val++;
            v = val + strlen(val);
            while (v > val && (v[-1] == ' ' || v[-1] == '\t' ||
                               v[-1] == '\r' || v[-1] == '\n')) *--v = '\0';

            if (strcasecmp(key, "colour") == 0 || strcasecmp(key, "color") == 0)
            {
                g_colour = (strcasecmp(val, "on") == 0 || strcmp(val, "1") == 0);
                applied++;
            }
            else if (strncasecmp(key, "dev.", 4) == 0)
            {
                theme_set_dev(key + 4, val);
                applied++;
            }
        }
        f_close(&f);
    }

    ndm_fs_unmount();
    return applied;
}
#endif /* NDM_ENABLE_FAT */

/* ====================================================================== *
 *  DEBUG MODE (console sub-shell)                                         *
 * ====================================================================== */

static void dbg_filters(const char *args)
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

/* `filter` - REPLACES the filter. Tokens (any order): device name, message
 * name, or a number = unit. `filter` shows; `filter clear` removes it. */
static void dbg_filter(const char *args)
{
    char buf[80];
    char *tok;
    dbg_filter_cfg f = { false, -1, -1, -1 };

    if (args == NULL || args[0] == '\0' || strcasecmp(args, "show") == 0)
    {
        dbg_filters(NULL);
        return;
    }
    if (strcasecmp(args, "clear") == 0 || strcasecmp(args, "none") == 0 ||
        strcasecmp(args, "off") == 0)
    {
        g_filter.on = false;
        g_filter.dev_type = g_filter.dev_unit = g_filter.msg_type = -1;
        dbg_settings_save();
        printf("filter cleared (all events)\r\n");
        return;
    }

    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    for (tok = strtok(buf, " \t"); tok != NULL; tok = strtok(NULL, " \t"))
    {
        int d, mt;
        if (tok[0] >= '0' && tok[0] <= '9')
            f.dev_unit = (int16_t)atoi(tok);
        else if ((d = dev_from_name(tok)) >= 0)
            f.dev_type = (int16_t)d;
        else if ((mt = msg_from_name(tok)) >= 0)
            f.msg_type = (int16_t)mt;
        else
        {
            printf("filter: unknown token '%s'  (device | msg | unit-number)\r\n", tok);
            return;
        }
    }

    f.on = (f.dev_type >= 0 || f.dev_unit >= 0 || f.msg_type >= 0);
    g_filter = f;
    dbg_settings_save();
    dbg_filters(NULL);
}

static void dbg_state(const char *args)
{
    ndm_dbg_state s;
    (void)args;
    s = g_state;

    printf("\r\nbus state:\r\n");
    printf("  phase %s   irq(sum) %02x\r\n",
           (s.phase == 2) ? "WRITE" : (s.phase == 1) ? "READ" : "idle",
           (unsigned)s.irq_sum);
    printf(" ");
    dash_pins_row(s.pins, 0, 7);
    printf(" ");
    dash_pins_row(s.pins, 7, PIN_COUNT);
    printf("  last: %s/%u  addr %06o %c  data %06o  ident %o\r\n",
           dev_name(s.last_dev_type), s.last_dev_unit,
           (unsigned)s.last_addr, s.last_rw ? 'W' : 'R',
           (unsigned)s.last_data, (unsigned)s.last_ident);
    printf("  events %u   dropped %u   (ring %u)   logpins:%s   file-log:%s\r\n\r\n",
           (unsigned)s.events, (unsigned)s.dropped, (unsigned)NDM_DBG_RING_LEN,
           g_log_pins ? "on" : "off",
           ndm_dbglog_active() ? "ON" : "off");
}

static void dbg_dump(const char *args)
{
    (void)args;
    dbg_run_view(SINK_STREAM, 0);
}

static void dbg_dash(const char *args)
{
    (void)args;
    dbg_run_view(SINK_DASH, 0);
}

/* `scenario` - no arg lists the demo scenarios; `scenario <n>` drops into the
 * dashboard and fires scenario n so you watch it live. */
static void dbg_scenario_cmd(const char *args)
{
    int n;
    if (args == NULL || args[0] == '\0')
    {
        printf("scenarios (run: scenario <1-9>, or press 1-9 in dash):\r\n");
        printf("  1 IOX read     2 IOX write    3 int + IDENT   4 DMA read\r\n");
        printf("  5 DMA write    6 term rx/tx   7 SMD seek      8 line printer\r\n");
        printf("  9 SCSI error\r\n");
        return;
    }
    n = atoi(args);
    if (n < 1 || n > 9)
    {
        printf("scenario: n must be 1-9 (blank to list)\r\n");
        return;
    }
    dbg_run_view(SINK_DASH, n);
}

static void dbg_test(const char *args)
{
    uint32_t nn = 12;
    if (args != NULL && args[0] != '\0')
        nn = (uint32_t)atoi(args);

    dbg_sync_clock();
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

static void dbg_colour(const char *args)
{
    if (args != NULL && strcasecmp(args, "off") == 0)
        g_colour = false;
    else if (args != NULL && strcasecmp(args, "on") == 0)
        g_colour = true;
    dbg_settings_save();
    printf("colour %s\r\n", g_colour ? "on" : "off");
}

static void dbg_log_pins(const char *args)
{
    if (args != NULL && strcasecmp(args, "on") == 0)
        g_log_pins = true;
    else if (args != NULL && strcasecmp(args, "off") == 0)
        g_log_pins = false;
    dbg_settings_save();
    printf("logpins %s  (pin/irq change events %s the log)\r\n",
           g_log_pins ? "on" : "off",
           g_log_pins ? "shown in" : "hidden from");
}

/* --- reverse channel: force pins / interrupts / DMA -------------------- *
 * These submit to the bus command queue (ndm_buscmd). While no real bus loop
 * exists they are executed by the SIM (dbg_bus_sim_exec) and show on the
 * dashboard; when the core-1 loop lands the SAME commands drive real GPIO. */

static void dbg_set(const char *args)
{
    char  buf[48];
    char *pin, *val;
    int   p, lvl;
    ndm_bus_cmd c;

    if (args == NULL || args[0] == '\0')
    {
        printf("usage: set <pin> <0|1>   (pins: run 'state' to see names)\r\n");
        return;
    }
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    pin = strtok(buf, " \t");
    val = strtok(NULL, " \t");

    p = (pin != NULL) ? pin_from_name(pin) : -1;
    if (p < 0)
    {
        printf("set: unknown pin '%s'\r\n", (pin != NULL) ? pin : "");
        return;
    }
    lvl = (val != NULL && (val[0] == '1' || strcasecmp(val, "on") == 0)) ? 1 : 0;

    c.type = NDM_CMD_SET_PIN;
    c.arg8 = (uint8_t)p;
    c.arg16 = (uint16_t)lvl;
    c.addr = 0;
    ndm_buscmd_submit(&c);
    printf("set %s=%d  [sim]\r\n", PIN_NAMES[p], lvl);
}

static void dbg_int_cmd(const char *args)
{
    char  buf[32];
    char *t1, *t2;
    int   lvl, on = 1;
    ndm_bus_cmd c;

    if (args == NULL || args[0] == '\0')
    {
        printf("usage: int <10-13> [on|off]\r\n");
        return;
    }
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    t1 = strtok(buf, " \t");
    t2 = strtok(NULL, " \t");

    lvl = (t1 != NULL) ? atoi(t1) : 0;
    if (lvl < 10 || lvl > 13)
    {
        printf("int: level must be 10-13\r\n");
        return;
    }
    if (t2 != NULL && (strcasecmp(t2, "off") == 0 || t2[0] == '0'))
        on = 0;

    c.type = NDM_CMD_PULSE_INT;
    c.arg8 = (uint8_t)lvl;
    c.arg16 = (uint16_t)on;
    c.addr = 0;
    ndm_buscmd_submit(&c);
    printf("int %d %s  [sim]\r\n", lvl, on ? "on" : "off");
}

static void dbg_dma(const char *args)
{
    char  buf[48];
    char *rw, *ad, *wd;
    bool  wr;
    uint32_t addr;
    int   words;
    ndm_bus_cmd c;

    if (args == NULL || args[0] == '\0')
    {
        printf("usage: dma read|write <addr-octal> [words]\r\n");
        return;
    }
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    rw = strtok(buf, " \t");
    ad = strtok(NULL, " \t");
    wd = strtok(NULL, " \t");

    if (rw == NULL || ad == NULL)
    {
        printf("usage: dma read|write <addr-octal> [words]\r\n");
        return;
    }
    wr    = (strcasecmp(rw, "write") == 0);
    addr  = (uint32_t)strtoul(ad, NULL, 8);
    words = (wd != NULL) ? atoi(wd) : 4;
    if (words < 1)  words = 1;
    if (words > 32) words = 32;

    c.type = NDM_CMD_FORCE_DMA;
    c.arg8 = wr ? 1u : 0u;
    c.arg16 = (uint16_t)words;
    c.addr = addr;
    ndm_buscmd_submit(&c);
    printf("dma %s addr %06o words %d  [sim]\r\n", wr ? "write" : "read",
           (unsigned)addr, words);
}

static void dbg_clear_cmd(const char *args)
{
    ndm_bus_cmd c;
    (void)args;
    c.type = NDM_CMD_CLEAR;
    c.arg8 = 0;
    c.arg16 = 0;
    c.addr = 0;
    ndm_buscmd_submit(&c);
    printf("bus: forced pins/irq cleared  [sim]\r\n");
}

/* `log on|off` toggles the /log.txt file sink; bare `log` shows its status.
 * The file sink is independent of dump/dash - `log on` alone starts capturing
 * (it turns the producer gate on via dbg_refresh_active). */
static void dbg_logfile(const char *args)
{
#if NDM_ENABLE_FAT
    if (args != NULL && strcasecmp(args, "on") == 0)
    {
        /* Already open (e.g. iolog started it)? Just raise the full-trace intent. */
        if (ndm_dbglog_active() || ndm_dbglog_start())
        {
            g_log_full = true;
            dbg_sync_clock();     /* wall-clock stamps even with no view open */
            dbg_refresh_active();
            printf("log: capturing FULL bus trace to /log.txt\r\n");
        }
        else
        {
            printf("log: could not open /log.txt (is a card inserted?)\r\n");
        }
    }
    else if (args != NULL && strcasecmp(args, "off") == 0)
    {
        g_log_full = false;
        if (!g_iolog)             /* keep the file open if iolog still wants it */
            ndm_dbglog_stop();
        dbg_refresh_active();
        printf("log: full-trace capture stopped%s\r\n",
               g_iolog ? " (iolog still capturing disk ops)" : "");
    }
    else
    {
        uint32_t b = 0, d = 0, u = 0, sz = 0;
        bool     ps = false;
        ndm_dbglog_stats(&b, &d, &u, &sz, &ps);
        printf("log: %s  ->  /log.txt\r\n", ndm_dbglog_active() ? "ON" : "off");
        printf("  ring %u/%u KB in %s   written %u KB   dropped %u line(s)\r\n",
               (unsigned)(u / 1024), (unsigned)(sz / 1024), ps ? "PSRAM" : "SRAM",
               (unsigned)(b / 1024), (unsigned)d);
    }
#else
    (void)args;
    printf("log: unavailable (build without NDM_ENABLE_FAT)\r\n");
#endif
}

/* `iolog on|off` (or bare for status): capture ONE line per resolved disk block
 * op - floppy/SMD, drive id, read/write, sector (LBA) and word count - to
 * /log.txt. The rows come from the core-0 bridge (nd_core1_bridge_service, the
 * single funnel EVERY controller's SD I/O passes through), so this costs the
 * 8 us core-1 bus deadline nothing. Independent of the full `log`: turning iolog
 * on does NOT dump the whole bus trace, and turning it off leaves a separate
 * `log on` capture running. Shares the /log.txt file + PSRAM ring. */
#if NDM_ENABLE_FAT && NDM_ENABLE_DEBUG
/* The core-0 bridge emits IO_OP events whenever EITHER the file OR the console
 * sink wants them. Recompute after any iolog toggle. No new buffer is created:
 * the events ride the existing fixed-size debug queue (NDM_DBG_RING_LEN, drop-
 * on-full and counted), so this can never grow memory. */
static void iolog_sync_emitter(void)
{
    nd_core1_bridge_iolog_enable(g_iolog || g_iolog_console);
}
#endif

static void dbg_iolog(const char *args)
{
#if NDM_ENABLE_FAT && NDM_ENABLE_DEBUG
    /* `iolog con [on|off]` - the live console echo, independent of the file. */
    if (args != NULL && (strcasecmp(args, "con") == 0 ||
                         strncasecmp(args, "con ", 4) == 0))
    {
        const char *rest = args + 3;
        while (*rest == ' ') rest++;
        if (strcasecmp(rest, "on") == 0)
        {
            g_iolog_console = true;
            iolog_sync_emitter();
            printf("iolog: console echo ON (rows print live; may lag under load)\r\n");
        }
        else if (strcasecmp(rest, "off") == 0)
        {
            g_iolog_console = false;
            iolog_sync_emitter();
            printf("iolog: console echo off\r\n");
        }
        else
        {
            printf("iolog: console echo is %s   (usage: iolog con on|off)\r\n",
                   g_iolog_console ? "ON" : "off");
        }
    }
    else if (args != NULL && strcasecmp(args, "on") == 0)
    {
        /* Open the file if nobody has yet; a full `log on` may already own it. */
        if (ndm_dbglog_active() || ndm_dbglog_start())
        {
            g_iolog = true;
            iolog_sync_emitter();          /* start the bridge emitter */
            dbg_sync_clock();
            dbg_refresh_active();
            printf("iolog: capturing disk read/write ops to /log.txt\r\n");
        }
        else
        {
            printf("iolog: could not open /log.txt (is a card inserted?)\r\n");
        }
    }
    else if (args != NULL && strcasecmp(args, "off") == 0)
    {
        g_iolog = false;
        iolog_sync_emitter();     /* emitter stays on if console echo still wants it */
        if (!g_log_full)          /* keep the file open if `log on` still wants it */
            ndm_dbglog_stop();
        dbg_refresh_active();
        printf("iolog: file capture stopped%s\r\n",
               g_log_full ? " (full `log` still capturing)" : "");
    }
    else
    {
        printf("iolog: file %s  ->  /log.txt   console %s\r\n",
               g_iolog ? "ON" : "off", g_iolog_console ? "ON" : "off");
        printf("  console echo: idle-drained, CDC-gated; %u row(s) dropped (ring full)\r\n",
               (unsigned)g_ioecho_dropped);
        printf("  usage: iolog on|off (file) | iolog con on|off (console)\r\n");
        printf("  row: 'SMD /0  IO  RD lba=1234 n=512w'\r\n");
    }
#else
    (void)args;
    printf("iolog: unavailable (needs NDM_ENABLE_FAT + NDM_ENABLE_DEBUG)\r\n");
#endif
}

/* `theme` / `theme reload` re-reads /debug.cfg; `theme show` prints the palette. */
static void dbg_theme(const char *args)
{
#if NDM_ENABLE_FAT
    if (args != NULL && strcasecmp(args, "show") == 0)
    {
        int i;
        printf("colour %s\r\n", g_colour ? "on" : "off");
        for (i = 0; i < NDM_DEV_COUNT; i++)
            printf("  dev.%-4s  %s%s\x1b[0m\r\n", DEV_NAMES[i],
                   g_colour ? g_dev_color[i] : "", DEV_NAMES[i]);
    }
    else if (args == NULL || args[0] == '\0' || strcasecmp(args, "reload") == 0)
    {
        int n = dbg_theme_load();
        if (n < 0)
            printf("theme: no card / /debug.cfg unreadable (defaults kept)\r\n");
        else
            printf("theme: %d override(s) from /debug.cfg applied\r\n", n);
        dbg_settings_save();   /* keep the colour on/off part across reboot */
    }
    else
    {
        printf("theme: 'theme' | 'theme reload' | 'theme show'\r\n");
    }
#else
    (void)args;
    printf("theme: unavailable (build without NDM_ENABLE_FAT)\r\n");
#endif
}

#if NDM_ENABLE_BUSSIM
/* `iox read <addr>` / `iox write <addr> <val>` - inject a decoded IOX cycle
 * into the virtual bus. ADDRESSES AND VALUES ARE OCTAL (ND convention). The
 * device's response is asynchronous: watch the dash / `log` for it. */
static void dbg_iox(const char *args)
{
    char          verb[8];
    unsigned long addr = 0, val = 0;
    int           n;
    bus_cycle     c;

    if (args == NULL || args[0] == '\0')
    {
        printf("iox read <addr> | iox write <addr> <val>   (octal)\r\n");
        return;
    }

    memset(&c, 0, sizeof c);
    n = sscanf(args, "%7s %lo %lo", verb, &addr, &val);

    if (n >= 2 && strcasecmp(verb, "read") == 0)
    {
        c.op      = BUS_IOX_READ;
        c.address = (uint32_t)addr;
    }
    else if (n >= 3 && strcasecmp(verb, "write") == 0)
    {
        c.op       = BUS_IOX_WRITE;
        c.address  = (uint32_t)addr;
        c.wdata    = (uint16_t)val;
        c.is_write = true;
    }
    else
    {
        printf("iox read <addr> | iox write <addr> <val>   (octal)\r\n");
        return;
    }

    if (nd_bus_virtual_inject(&c))
        printf("iox %s %06lo%s injected - watch dash/log\r\n",
               (c.op == BUS_IOX_WRITE) ? "write" : "read", addr,
               (c.op == BUS_IOX_WRITE) ? "" : "");
    else
        printf("iox: inject queue full\r\n");
}

/* `ident <10-13>` - inject an IDENT cycle so a device with a pending interrupt
 * answers with its ident code (visible in the log). */
static void dbg_ident_cmd(const char *args)
{
    int       lvl;
    bus_cycle c;

    if (args == NULL || args[0] == '\0')
    {
        printf("ident <10-13>\r\n");
        return;
    }
    lvl = atoi(args);
    if (lvl < 10 || lvl > 13)
    {
        printf("ident: level must be 10-13\r\n");
        return;
    }
    memset(&c, 0, sizeof c);
    c.op    = BUS_IDENT;
    c.level = (uint16_t)lvl;
    if (nd_bus_virtual_inject(&c))
        printf("ident level %d injected - watch dash/log\r\n", lvl);
    else
        printf("ident: inject queue full\r\n");
}

/* `mem dump <waddr> [count]` / `mem write <waddr> <val>` - peek/poke the virtual
 * ND memory (WORD addresses, OCTAL). Used to place a floppy command block and to
 * verify DMA-transferred data. */
static void dbg_mem(const char *args)
{
    char          verb[8];
    unsigned long a = 0, v = 0;
    int           n;

    if (args == NULL || args[0] == '\0')
    {
        printf("mem dump <waddr> [count] | mem write <waddr> <val>   (octal)\r\n");
        return;
    }
    n = sscanf(args, "%7s %lo %lo", verb, &a, &v);

    if (n >= 2 && strcasecmp(verb, "dump") == 0)
    {
        unsigned long count = (n >= 3) ? v : 8;
        unsigned long i;
        for (i = 0; i < count; i++)
        {
            if ((i & 7u) == 0)
                printf("\r\n %06lo:", a + i);
            printf(" %06o", (unsigned)nd_ndmem_read((uint32_t)(a + i)));
        }
        printf("\r\n");
    }
    else if (n >= 3 && strcasecmp(verb, "write") == 0)
    {
        nd_ndmem_write((uint32_t)a, (uint16_t)v);
        printf("mem[%06lo] = %06lo\r\n", a, v);
    }
    else
    {
        printf("mem dump <waddr> [count] | mem write <waddr> <val>   (octal)\r\n");
    }
}

#if NDM_ENABLE_FAT
/* `floppytest [words]` - program a real floppy DMA READ end to end: build a
 * 12-word command block in ND memory, then inject the IOX writes (pointer +
 * GO) that launch it. The floppy core fetches the CB by DMA, reads sector 0
 * from the attached /floppy image via ndm_media, DMAs the data back into ND
 * memory, writes status, and raises level 11. Verify with `mem dump` + `state`. */
static void dbg_floppytest(const char *args)
{
    const uint32_t CB = 000100;   /* command-block word address (octal 100)  */
    const uint32_t MT = 001000;   /* data target word address   (octal 1000) */
    uint32_t       words = 16;
    bus_cycle      c;
    uint32_t       i;

    if (args != NULL && args[0] != '\0')
    {
        int w = atoi(args);              /* DECIMAL word count (natural units) */
        if (w >= 1 && w <= 256)
            words = (uint32_t)w;
    }

    /* Build the command block (words 0..5 are the request; rest unused). */
    nd_ndmem_write(CB + 0, 0x0F00);          /* READ_DATA, drive 0, format 17 */
    nd_ndmem_write(CB + 1, 0x0000);          /* LBA sector 0 -> byte pos 0     */
    nd_ndmem_write(CB + 2, 0x0000);          /* mem addr hi                    */
    nd_ndmem_write(CB + 3, (uint16_t)MT);    /* mem addr lo (DMA target)       */
    nd_ndmem_write(CB + 4, 0x8000);          /* bit15 = word-count mode        */
    nd_ndmem_write(CB + 5, (uint16_t)words); /* word count                     */

    for (i = 0; i < words; i++)              /* clear target so the fill shows */
        nd_ndmem_write(MT + i, 0);

    /* Program the controller: pointer hi (+5), pointer lo (+7), then GO (+3
     * = execute bit8 | int-enable bit1). Injected as real IOX write cycles. */
    memset(&c, 0, sizeof c);
    c.op = BUS_IOX_WRITE;
    c.is_write = true;
    c.address = 001565; c.wdata = (uint16_t)(CB >> 16);     nd_bus_virtual_inject(&c);
    c.address = 001567; c.wdata = (uint16_t)(CB & 0xFFFF);  nd_bus_virtual_inject(&c);
    c.address = 001563; c.wdata = 0x0102;                   nd_bus_virtual_inject(&c);

    printf("floppytest: READ %u words, sector 0 -> ND mem %06lo (CB @ %06lo)\r\n",
           (unsigned)words, (unsigned long)MT, (unsigned long)CB);
    printf("  verify: 'mem dump %lo %u', 'state' (BINT11), 'ident 11' (-> 021)\r\n",
           (unsigned long)MT, (unsigned)words);
}

/* `stress [iterations]` - hammer the floppy DMA path to hunt the historical
 * core-1 DMA-FIFO corruption (GAP B). This is dbg_floppytest's core in a TIGHT
 * core-0 loop with NO printf/console latency between iterations: core 0 keeps
 * REWRITING the command block in ND memory (CB @ 000100) while core 1's DMA
 * engine is still walking the PREVIOUS one - the exact core0-writes / core1-reads
 * overlap the race needs, which console-spaced commands (ms apart) cannot hit
 * because an SRAM DMA drains in us. Run `guard off` first so the DWT watchpoint
 * on g_dma_engine._head/_tail can latch the writer's PC; check `info` after for a
 * GUARD trip, a WATCHPT hit, or a frozen CORE1 heartbeat (a hang). Default 1e5
 * iterations (seconds); repeat for a longer soak. */
static void dbg_stress(const char *args)
{
    const uint32_t CB = 000100;
    const uint32_t MT = 001000;
    uint32_t       iters = 100000u;
    uint32_t       n;
    bus_cycle      go1, go2, go3;

    if (args != NULL && args[0] != '\0')
    {
        long v = atol(args);
        if (v >= 1 && v <= 100000000L)
            iters = (uint32_t)v;
    }

    /* Pre-build the three GO IOX cycles once; only the CB rewrite varies. */
    memset(&go1, 0, sizeof go1);
    go1.op = BUS_IOX_WRITE; go1.is_write = true;
    go2 = go1; go3 = go1;
    go1.address = 001565; go1.wdata = (uint16_t)(CB >> 16);
    go2.address = 001567; go2.wdata = (uint16_t)(CB & 0xFFFF);
    go3.address = 001563; go3.wdata = 0x0102;

    printf("stress: %lu iterations, floppy DMA re-launch (CB @ %06lo) ...\r\n",
           (unsigned long)iters, (unsigned long)CB);

    for (n = 0; n < iters; n++)
    {
        /* Core 0 rewrites the command block (races core 1 reading it). */
        nd_ndmem_write(CB + 0, 0x0000);
        nd_ndmem_write(CB + 1, 0x0000);
        nd_ndmem_write(CB + 2, 0x0000);
        nd_ndmem_write(CB + 3, (uint16_t)MT);
        nd_ndmem_write(CB + 4, 0x8000);
        nd_ndmem_write(CB + 5, 64u);          /* max sane chunk - long core-1 walk */

        /* Fire GO (injects drop harmlessly if core 1 is behind - that is fine). */
        nd_bus_virtual_inject(&go1);
        nd_bus_virtual_inject(&go2);
        nd_bus_virtual_inject(&go3);
    }

    printf("stress: done (%lu iterations). Now run 'exit' then 'info' - check\r\n"
           "  GUARD / WATCHPT / CORE1 heartbeat for a trip or hang.\r\n",
           (unsigned long)iters);
}

/* SMD DMA target ND-memory word address (distinct from floppytest's 001000 so
 * both controllers can be driven without overlap). */
#define SMD_DMA_TARGET 002000u

/* Parse up to 4 unsigned decimals from a space-separated arg string into out[];
 * returns how many were found. Missing tokens leave out[] untouched. */
static int dbg_parse_uints(const char *args, uint32_t *out, int max)
{
    int n = 0;
    if (args == NULL)
        return 0;
    while (*args && n < max)
    {
        while (*args == ' ' || *args == '\t') args++;
        if (*args < '0' || *args > '9') break;
        out[n++] = (uint32_t)atoi(args);
        while (*args >= '0' && *args <= '9') args++;
    }
    return n;
}

/* Program + GO one SMD transfer (register-loaded, not command-block like the
 * floppy): select unit 0, load core address / word count / block address
 * (C/H/S), then fire the control word. `go_ctrl` is the GO word: 0x0005 =
 * ACTIVE|int-enable, op M0 READ; 0x0805 = same with op M1 WRITE. Injected as
 * real IOX write cycles into the virtual bus, so the SMD core runs its real
 * DMA path through the shared bus master. */
static void smd_program_go(uint32_t mem, uint32_t words,
                           uint32_t cyl, uint32_t head, uint32_t sector,
                           uint16_t go_ctrl)
{
    const uint32_t SB = 001540;       /* SMD thumbwheel-0 base (octal)         */
    bus_cycle      c;
    memset(&c, 0, sizeof c);
    c.op = BUS_IOX_WRITE; c.is_write = true;
    #define SMD_W(off, val) do { c.address = SB + (off); c.wdata = (uint16_t)(val); \
                                 nd_bus_virtual_inject(&c); } while (0)
    SMD_W(5, 0x0000);                              /* select unit 0, CWR=0     */
    SMD_W(1, (mem >> 16) & 0xFFu);                 /* core address HI          */
    SMD_W(1, mem & 0xFFFFu);                       /* core address LO          */
    SMD_W(7, 0x0000);                              /* word count HI            */
    SMD_W(7, words);                               /* word count LO            */
    SMD_W(3, ((head & 0xFFu) << 8) | (sector & 0xFFu)); /* block addr I: H/S   */
    SMD_W(5, 0x8000);                              /* CWR=1                    */
    SMD_W(3, cyl & 0xFFFFu);                        /* block addr II: cylinder  */
    SMD_W(5, 0x0000);                              /* CWR=0                    */
    SMD_W(5, go_ctrl);                             /* GO                       */
    #undef SMD_W
}

/* `smdtest [words] [cyl] [head] [sector]` - real SMD DMA READ (sibling of
 * floppytest). Reads the given C/H/S (default 0/0/0 -> LBA 0) from the attached
 * /smd image and DMAs it into ND mem 002000 through the shared bus master.
 * Non-zero C/H/S exercises the CHS->LBA math on real hardware. Verify with
 * `mem dump 2000 <words>` and `state` (SMD/0, BINT11). */
static void dbg_smdtest(const char *args)
{
    uint32_t p[4] = { 16, 0, 0, 0 };  /* words, cyl, head, sector */
    uint32_t i;
    dbg_parse_uints(args, p, 4);
    if (p[0] < 1 || p[0] > 256) p[0] = 16;

    for (i = 0; i < p[0]; i++)                      /* clear target           */
        nd_ndmem_write(SMD_DMA_TARGET + i, 0);

    smd_program_go(SMD_DMA_TARGET, p[0], p[1], p[2], p[3], 0x0005 /* M0 READ */);

    printf("smdtest: READ %u words, C/H/S %lu/%lu/%lu -> ND mem %06lo\r\n",
           (unsigned)p[0], (unsigned long)p[1], (unsigned long)p[2],
           (unsigned long)p[3], (unsigned long)SMD_DMA_TARGET);
    printf("  verify: 'mem dump %lo %u', 'state' (SMD/0, BINT11)\r\n",
           (unsigned long)SMD_DMA_TARGET, (unsigned)p[0]);
}

/* `smdwrite [words] [cyl] [head] [sector]` - real SMD DMA WRITE (memory->disk).
 * Fills ND mem 002000 with a recognisable pattern (0x5xxx by word index), then
 * DMAs it TO the given C/H/S of the attached /smd image via the SMD's write
 * path (opcode M1). MODIFIES THE IMAGE at that sector. Round-trip check: run
 * `smdwrite N c h s` then `smdtest N c h s` + `mem dump 2000 N` - the read-back
 * should show the 0x5xxx pattern, proving the full memory->disk->memory path. */
static void dbg_smdwrite(const char *args)
{
    uint32_t p[4] = { 16, 0, 0, 0 };  /* words, cyl, head, sector */
    uint32_t i;
    dbg_parse_uints(args, p, 4);
    if (p[0] < 1 || p[0] > 256) p[0] = 16;

    for (i = 0; i < p[0]; i++)                      /* known pattern in mem   */
        nd_ndmem_write(SMD_DMA_TARGET + i, (uint16_t)(0x5000u | (i & 0x0FFFu)));

    smd_program_go(SMD_DMA_TARGET, p[0], p[1], p[2], p[3], 0x0805 /* M1 WRITE */);

    printf("smdwrite: WRITE %u words (0x5xxx pattern) from ND mem %06lo -> "
           "C/H/S %lu/%lu/%lu\r\n",
           (unsigned)p[0], (unsigned long)SMD_DMA_TARGET,
           (unsigned long)p[1], (unsigned long)p[2], (unsigned long)p[3]);
    printf("  round-trip: 'smdtest %u %lu %lu %lu' then 'mem dump 2000 %u'\r\n",
           (unsigned)p[0], (unsigned long)p[1], (unsigned long)p[2],
           (unsigned long)p[3], (unsigned)p[0]);
}
#endif /* NDM_ENABLE_FAT */
#endif /* NDM_ENABLE_BUSSIM */

static void dbg_exit(const char *args)
{
    (void)args;
    g_sink = SINK_NONE;
    dbg_refresh_active();   /* an active `log` keeps capturing after exit */
    console_exit_mode();
}

/* Dispatch one line typed on the in-dash command line. Only the safe ACTION
 * commands are allowed here (no dump/dash/exit re-entrancy). Splits name+args
 * like the console does. */
static void dash_exec(char *line)
{
    char *name, *args;

    while (*line == ' ' || *line == '\t')
        line++;
    if (*line == '\0')
        return;
    name = line;
    args = strpbrk(line, " \t");
    if (args != NULL)
    {
        *args++ = '\0';
        while (*args == ' ' || *args == '\t')
            args++;
    }
    else
    {
        args = line + strlen(line);
    }

    if      (strcasecmp(name, "set") == 0)      dbg_set(args);
    else if (strcasecmp(name, "int") == 0)      dbg_int_cmd(args);
    else if (strcasecmp(name, "dma") == 0)      dbg_dma(args);
    else if (strcasecmp(name, "clear") == 0)    dbg_clear_cmd(args);
    else if (strcasecmp(name, "scenario") == 0) { int n = (args[0] ? atoi(args) : 0);
                                                  if (n >= 1 && n <= 9) dbg_scenario(n); }
    else if (strcasecmp(name, "filter") == 0)   dbg_filter(args);
    else if (strcasecmp(name, "colour") == 0)   dbg_colour(args);
    else if (strcasecmp(name, "logpins") == 0)  dbg_log_pins(args);
    else if (strcasecmp(name, "log") == 0)      dbg_logfile(args);
    else if (strcasecmp(name, "iolog") == 0)    dbg_iolog(args);
    else if (strcasecmp(name, "theme") == 0)    dbg_theme(args);
#if NDM_ENABLE_BUSSIM
    else if (strcasecmp(name, "iox") == 0)      dbg_iox(args);
    else if (strcasecmp(name, "ident") == 0)    dbg_ident_cmd(args);
    else if (strcasecmp(name, "mem") == 0)      dbg_mem(args);
#if NDM_ENABLE_FAT
    else if (strcasecmp(name, "floppytest") == 0) dbg_floppytest(args);
    else if (strcasecmp(name, "disccheck") == 0)  dbg_disccheck(args);
    else if (strcasecmp(name, "smdtest") == 0)    dbg_smdtest(args);
    else if (strcasecmp(name, "smdwrite") == 0)   dbg_smdwrite(args);
    else if (strcasecmp(name, "stress") == 0)     dbg_stress(args);
#endif
#endif
    else
        printf("? '%s'  (set/int/dma/clear/scenario/filter/colour/logpins/log/theme)\r\n",
               name);
}

static const command DEBUG_COMMANDS[] = {
    { "help",    "this list",                                     handle_help },
    { "filter",  "set filter: filter [dev] [unit] [msg] | clear", dbg_filter  },
    { "filters", "show the current filter",                       dbg_filters },
    { "state",   "show current bus state (last addr/data/irq)",   dbg_state   },
    { "dump",    "stream matching events (any key stops)",        dbg_dump    },
    { "dash",    "colour dashboard (1-9 demo, : cmd, q quit)",    dbg_dash    },
    { "scenario","list demo scenarios | scenario <1-9> to run",   dbg_scenario_cmd},
    { "test",    "inject synthetic events then dump [n]",         dbg_test    },
    { "colour",  "colour on|off",                                 dbg_colour  },
    { "logpins", "on|off - log pin/irq changes (default off)",    dbg_log_pins },
    { "log",     "file log: log on|off | status (-> /log.txt)",   dbg_logfile },
    { "iolog",   "disk R/W ops: iolog on|off (file) | con on|off", dbg_iolog  },
    { "theme",   "colours from /debug.cfg: theme [reload|show]",  dbg_theme   },
#if NDM_ENABLE_BUSSIM
    { "iox",     "inject IOX: iox read|write <addr> [val] (octal)", dbg_iox   },
    { "ident",   "inject IDENT: ident <10-13>",                   dbg_ident_cmd },
    { "mem",     "ND memory: mem dump <waddr> [n] | mem write ...", dbg_mem    },
#if NDM_ENABLE_FAT
    { "floppytest", "DMA-read the attached floppy: floppytest [words]", dbg_floppytest },
    { "disccheck", "whole disc through its controller, with CRC: disccheck alone shows how", dbg_disccheck },
    { "smdtest", "DMA-read the SMD disk: smdtest [words] [cyl] [head] [sector]", dbg_smdtest },
    { "smdwrite","DMA-write the SMD disk: smdwrite [words] [cyl] [head] [sector]", dbg_smdwrite },
    { "stress",  "hammer the floppy DMA path (GAP-B hunt): stress [iters]", dbg_stress },
#endif
#endif
    { "set",     "force a bus pin: set <name> <0|1>",             dbg_set     },
    { "int",     "force interrupt: int <10-13> [on|off]",         dbg_int_cmd  },
    { "dma",     "force DMA: dma read|write <addr8> [words]",     dbg_dma     },
    { "clear",   "clear all forced pins/irq",                     dbg_clear_cmd},
    { "exit",    "leave debug mode",                              dbg_exit    },
};
#define DEBUG_COUNT (sizeof(DEBUG_COMMANDS) / sizeof(DEBUG_COMMANDS[0]))

void handle_debug(const char *args)
{
    (void)args;
    console_enter_mode(DEBUG_COMMANDS, DEBUG_COUNT, "debug> ");
    printf("\r\ndebug mode - 'filter', 'state', then 'dump' or 'dash'.\r\n");
    printf("'help' lists commands, 'exit' leaves.\r\n");
}

/* --- init -------------------------------------------------------------- */

/* Lowest-priority console-echo drain. Runs only when core 0 is otherwise idle
 * (priority tskIDLE_PRIORITY, round-robin with the idle task), so it never
 * competes with real work. A row is printed ONLY when the CDC is connected and
 * has room for the WHOLE line - otherwise the formatted line stays pending and
 * we retry next wake. No blocking (we never printf into a full CDC) and no loss
 * here (the only drop is the ring-full test in the producer). The per-wake burst
 * cap keeps the drain fair even when the ring is backed up. */
static void ioecho_task(void *pv)
{
    static char  pending[96];         /* one formatted line awaiting CDC room     */
    static size_t pending_len = 0;    /* 0 = nothing pending                       */
    ndm_msg m;
    (void)pv;

    for (;;)
    {
        int budget = IOECHO_BURST;
        while (budget-- > 0)
        {
            /* Format the next row into `pending` if the slot is free. */
            if (pending_len == 0)
            {
                char body[64];
                if (!nd_spsc_try_remove(&g_ioecho, &m))   /* single consumer */
                    break;                                 /* ring empty */
                fmt_event(&m, body, sizeof body);
                int k = snprintf(pending, sizeof pending, "%s%s%s\r\n",
                                 dev_color(m.dev_type), body, CRST);
                pending_len = (k > 0 && (size_t)k < sizeof pending) ? (size_t)k : 0;
            }

            /* Emit only when CDC is up AND can take the whole line right now. If
             * not, stop this cycle and keep the line pending (no drop, no block). */
            if (pending_len > 0)
            {
                if (tud_cdc_connected() &&
                    tud_cdc_write_available() >= pending_len)
                {
                    fwrite(pending, 1, pending_len, stdout);
                    fflush(stdout);
                    pending_len = 0;
                }
                else
                {
                    break;   /* CDC busy/absent - wait for room, row stays pending */
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(IOECHO_PERIOD_MS));
    }
}

void ndm_dbg_init(void)
{
    if (g_inited)
        return;

    memset(&g_state, 0, sizeof(g_state));
    memset(&g_last, 0, sizeof(g_last));
    memset(DASH_DASHES, '-', DASH_MAX_COLS);   /* dashboard separator source */
    DASH_DASHES[DASH_MAX_COLS] = '\0';
    dbg_settings_load();   /* restore persisted filter + colour, if any */
#if NDM_ENABLE_FAT
    dbg_theme_load();      /* apply /debug.cfg colour overrides, if present */
#endif
    ndm_dbglog_init();     /* /log.txt file sink: alloc ring + start flush task */
    ndm_buscmd_init();     /* reverse command channel (set/int/dma) */
    queue_init(&g_queue, sizeof(ndm_msg), NDM_DBG_RING_LEN);
#if NDM_ENABLE_BUSSIM
    nd_spsc_init(&g_c1evt, g_c1evt_buf, sizeof(ndm_msg), NDM_DBG_RING_LEN);
#endif
    nd_spsc_init(&g_ioecho, g_ioecho_buf, sizeof(ndm_msg), IOECHO_RING_LEN);
    g_inited = true;

    xTaskCreate(dbg_consumer_task, "dbg",
                NDM_DBG_TASK_STACK / sizeof(StackType_t),
                NULL, NDM_DBG_TASK_PRIO, NULL);

    /* Lowest-priority console-echo drain, pinned to core 0 (USB-CDC lives there,
     * so the tud_cdc_* readiness checks and the printf both stay on-core). At
     * tskIDLE_PRIORITY it runs only in core-0 idle time - "print when idle". */
    xTaskCreateAffinitySet(ioecho_task, "ioecho",
                           IOECHO_STACK / sizeof(StackType_t),
                           NULL, tskIDLE_PRIORITY, (1u << 0), NULL);
}
