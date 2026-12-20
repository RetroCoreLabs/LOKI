/**************************************************************************
** ND TERMINAL BACKEND - see nd_terminal_backend.h.                       **
**                                                                        **
** Mirrors the "paper" line-printer backend in nd_devices.c (start sets    **
** busy, poll does the work and clears busy) but is BIDIRECTIONAL and       **
** PER-CHANNEL, and crosses cores through nd_spsc rings instead of a local   **
** printf. The seam already serialises byte ops, so exactly one op is ever   **
** in flight; g_busy is the same one-at-a-time gate paper_* uses.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "nd_spsc.h"              /* lock-free cross-core rings */
#include "nd_terminal_backend.h"

/* Per line: transmit ring core1 -> core0, receive ring core0 -> core1. */
static uint8_t g_tx_buf[NDM_TERM_LINES][ND_TERM_TX_DEPTH];
static nd_spsc g_tx[NDM_TERM_LINES];                 /* PRODUCER core1 / CONSUMER core0 */
static uint8_t g_rx_buf[NDM_TERM_LINES][ND_TERM_RX_DEPTH];
static nd_spsc g_rx[NDM_TERM_LINES];                 /* PRODUCER core0 / CONSUMER core1 */

/* One request in flight PER LINE (core 1 only: start/poll/busy all run in
 * nd_char_queue_tick on core 1). A PUT whose byte did not fit is kept here
 * and retried by poll() until the ring has room. */
static bool    g_busy[NDM_TERM_LINES];
static bool    g_put_waiting[NDM_TERM_LINES];
static uint8_t g_put_byte[NDM_TERM_LINES];
static bool    g_inited = false;

/* CORE 0 state (console task, service task, link task: all core 0). */
static volatile int  g_connected = -1;               /* console line, or -1 */
static volatile bool g_link_owned[NDM_TERM_LINES];   /* a network session has it */
static volatile int  g_kicked = -1;                  /* console lost this line: tell it */
static nd_terminal_console_hook g_console_hook = NULL;

/* ====================================================================== *
 *  CORE 1: the nd_char_dev the terminals drive                           *
 * ====================================================================== */

/* Each line has its own nd_char_dev; its ctx points at the line number.
 * The request's channel field is not used: a terminal core fills it from
 * its own table position (thumbwheels 0 and 1 share position 0), which is
 * not a line number here. */
static uint8_t line_of(const void *ctx)
{
    return *(const uint8_t *)ctx;
}

static bool term_be_start(void *ctx, nd_char_request *req)
{
    uint8_t ch = line_of(ctx);

    if (ch >= NDM_TERM_LINES || g_busy[ch])
        return false;                 /* this line is busy - its queue retries */
    g_busy[ch] = true;

    if (req->op == ND_CHAR_PUT)
    {
        /* Hand the byte to core 0. If the line's ring is full (a network
         * client that has not caught up), keep it: poll() retries, and the
         * ND sees its transmitter busy until then. */
        g_put_byte[ch]    = req->value;
        g_put_waiting[ch] = !nd_spsc_try_add(&g_tx[ch], &g_put_byte[ch]);
    }
    /* GET has nothing to "start"; the byte (if any) is taken in poll(). */
    return true;
}

static bool term_be_poll(void *ctx, nd_char_request *req)
{
    uint8_t ch = line_of(ctx);

    if (ch >= NDM_TERM_LINES)
    {
        req->error = true;
        req->done  = true;
        return true;
    }

    if (req->op == ND_CHAR_PUT)
    {
        if (g_put_waiting[ch])
        {
            if (!nd_spsc_try_add(&g_tx[ch], &g_put_byte[ch]))
                return false;         /* still full: stay in flight */
            g_put_waiting[ch] = false;
        }
        req->error = false;           /* transmit accepted (WriteEnd) */
    }
    else /* ND_CHAR_GET: pull one byte from this line's rx ring */
    {
        uint8_t b;
        if (nd_spsc_try_remove(&g_rx[ch], &b))   /* core 1 CONSUMER */
        {
            req->have_byte = true;
            req->value_in  = (int32_t)b;
        }
        else
        {
            req->have_byte = false;
            req->value_in  = -1;      /* live line polled idle - no byte */
        }
        req->error = false;
    }

    req->done  = true;
    g_busy[ch] = false;
    return true;
}

static bool term_be_busy(void *ctx)
{
    uint8_t ch = line_of(ctx);
    return ch < NDM_TERM_LINES && g_busy[ch];
}

/* A live receive byte is waiting iff this line's rx ring is non-empty. tick()
 * in nd_terminal.c gates its GET on this, so an idle line never spins GETs. */
static bool term_be_rx_ready(void *ctx, uint8_t req_channel)
{
    uint8_t channel = line_of(ctx);
    (void)req_channel;
    if (channel >= NDM_TERM_LINES)
        return false;
    return nd_spsc_level(&g_rx[channel]) > 0u;
}

/* Master clear (nd_mcl_abort_char) drops queued requests; a PUT still
 * waiting for room is dropped with it. */
static void term_be_reset(void *ctx, uint8_t req_channel)
{
    uint8_t channel = line_of(ctx);
    (void)req_channel;
    if (channel < NDM_TERM_LINES)
    {
        g_busy[channel]        = false;
        g_put_waiting[channel] = false;
    }
}

static uint8_t     g_line_no[NDM_TERM_LINES];
static nd_char_dev g_term_dev[NDM_TERM_LINES];

const nd_char_dev *nd_terminal_backend_dev(uint8_t line)
{
    if (line >= NDM_TERM_LINES)
        return NULL;
    g_line_no[line]          = line;
    g_term_dev[line].start   = term_be_start;
    g_term_dev[line].poll    = term_be_poll;
    g_term_dev[line].busy    = term_be_busy;
    g_term_dev[line].rx_ready = term_be_rx_ready;
    g_term_dev[line].reset   = term_be_reset;
    g_term_dev[line].ctx     = &g_line_no[line];
    return &g_term_dev[line];
}

/* ====================================================================== *
 *  CORE 0: console / transport edge                                      *
 * ====================================================================== */

void nd_terminal_backend_init(void)
{
    int i;
    if (g_inited)
        return;

    for (i = 0; i < NDM_TERM_LINES; i++)
    {
        nd_spsc_init(&g_tx[i], g_tx_buf[i], sizeof(uint8_t), ND_TERM_TX_DEPTH);
        nd_spsc_init(&g_rx[i], g_rx_buf[i], sizeof(uint8_t), ND_TERM_RX_DEPTH);
        g_busy[i]        = false;
        g_put_waiting[i] = false;
        g_link_owned[i]  = false;
    }
    g_connected = -1;
    g_kicked    = -1;
    g_inited    = true;
}

void nd_terminal_backend_service(void)
{
    bool printed = false;
    int  i;
    int  kicked = g_kicked;

    if (kicked >= 0)
    {
        g_kicked = -1;
        printf("\r\n-- terminal %d was taken by a network session; console detached --\r\n",
               kicked + 1);
        printed = true;
    }

    /* Drain every line the link does not own. Only the connected line's
     * bytes reach the screen; other lines' output is discarded (nothing is
     * attached to them - a real UART with nothing plugged in). */
    for (i = 0; i < NDM_TERM_LINES; i++)
    {
        uint8_t b;
        if (g_link_owned[i])
            continue;                 /* the link pulls these (tx_get) */
        while (nd_spsc_try_remove(&g_tx[i], &b))   /* core 0 CONSUMER */
        {
            if (i == g_connected)
            {
                putchar((int)b);
                printed = true;
            }
        }
    }
    if (printed)
        fflush(stdout);
}

bool nd_terminal_backend_rx_push(uint8_t channel, uint8_t byte)
{
    if (channel >= NDM_TERM_LINES)
        return false;
    return nd_spsc_try_add(&g_rx[channel], &byte);   /* core 0 PRODUCER */
}

void nd_terminal_backend_connect(int channel)
{
    int prev = g_connected;
    int next = (channel < 0 || channel >= NDM_TERM_LINES) ? -1 : channel;

    if (g_console_hook != NULL && prev != next)
        g_console_hook(prev, next);   /* the link gives the line up (or not) */
    g_connected = next;
}

int nd_terminal_backend_connected(void)
{
    return g_connected;
}

void nd_terminal_backend_set_link(uint8_t channel, bool owned)
{
    if (channel >= NDM_TERM_LINES)
        return;
    g_link_owned[channel] = owned;
    if (owned && g_connected == (int)channel)
    {
        g_connected = -1;             /* the console lost it: say so */
        g_kicked    = (int)channel;
    }
}

uint16_t nd_terminal_backend_tx_get(uint8_t channel, uint8_t *buf, uint16_t max)
{
    uint16_t n = 0u;
    if (channel >= NDM_TERM_LINES)
        return 0u;
    while (n < max && nd_spsc_try_remove(&g_tx[channel], &buf[n]))   /* core 0 CONSUMER */
        n++;
    return n;
}

uint16_t nd_terminal_backend_rx_level(uint8_t channel)
{
    if (channel >= NDM_TERM_LINES)
        return 0u;
    return (uint16_t)nd_spsc_level(&g_rx[channel]);
}

void nd_terminal_backend_set_console_hook(nd_terminal_console_hook fn)
{
    g_console_hook = fn;
}
