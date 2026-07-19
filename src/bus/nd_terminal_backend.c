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

/* Ring depths (powers of two - nd_spsc requires it). TX is shared by all lines
 * and can burst (a program spewing a screen), so it is deep; each per-line RX
 * ring only needs to cover a human's key bursts. */
#define ND_TERM_TX_DEPTH  128
#define ND_TERM_RX_DEPTH  32

/* One transmitted byte, tagged with its source line (core 1 -> core 0). */
typedef struct
{
    uint8_t channel;
    uint8_t byte;
} term_tx_msg;

static term_tx_msg g_tx_buf[ND_TERM_TX_DEPTH];
static nd_spsc     g_tx;                              /* PRODUCER core1 / CONSUMER core0 */

static uint8_t g_rx_buf[NDM_TERM_LINES][ND_TERM_RX_DEPTH];
static nd_spsc g_rx[NDM_TERM_LINES];                 /* PRODUCER core0 / CONSUMER core1 */

/* One-at-a-time gate for the shared seam (owned by core 1: start/poll/busy all
 * run inside nd_char_queue_tick on core 1). Not volatile - single-core access. */
static bool g_busy   = false;
static bool g_inited = false;

/* Which line the console is attached to, or -1. Owned by CORE 0 (the console
 * task sets it, the service task reads it). volatile: two core-0 tasks. */
static volatile int g_connected = -1;

/* ====================================================================== *
 *  CORE 1: the nd_char_dev the terminals drive                           *
 * ====================================================================== */

static bool term_be_start(void *ctx, nd_char_request *req)
{
    (void)ctx;
    if (g_busy)
        return false;                 /* seam busy - caller retries */

    g_busy = true;

    if (req->op == ND_CHAR_PUT)
    {
        /* Transmit: hand (channel, byte) to core 0. Best-effort - if the TX
         * ring is full (host not draining) we drop, exactly as a real UART
         * overruns when the far end is not reading. */
        term_tx_msg m;
        m.channel = req->channel;
        m.byte    = req->value;
        (void)nd_spsc_try_add(&g_tx, &m);   /* core 1 PRODUCER */
    }
    /* GET has nothing to "start"; the byte (if any) is taken in poll(). */
    return true;
}

static bool term_be_poll(void *ctx, nd_char_request *req)
{
    (void)ctx;

    if (req->op == ND_CHAR_PUT)
    {
        req->error = false;           /* transmit accepted (WriteEnd) */
    }
    else /* ND_CHAR_GET: pull one byte from this line's rx ring */
    {
        uint8_t b;
        if (req->channel < NDM_TERM_LINES &&
            nd_spsc_try_remove(&g_rx[req->channel], &b))   /* core 1 CONSUMER */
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

    req->done = true;
    g_busy    = false;
    return true;                       /* completes on the same tick */
}

static bool term_be_busy(void *ctx)
{
    (void)ctx;
    return g_busy;
}

/* A live receive byte is waiting iff this line's rx ring is non-empty. tick()
 * in nd_terminal.c gates its GET on this, so an idle line never spins GETs. */
static bool term_be_rx_ready(void *ctx, uint8_t channel)
{
    (void)ctx;
    if (channel >= NDM_TERM_LINES)
        return false;
    return nd_spsc_level(&g_rx[channel]) > 0u;
}

static const nd_char_dev g_term_dev = {
    term_be_start,
    term_be_poll,
    term_be_busy,
    term_be_rx_ready,
    NULL,          /* reset: live line, no stream rewind */
    NULL           /* ctx: state is file-static */
};

const nd_char_dev *nd_terminal_backend_dev(void)
{
    return &g_term_dev;
}

/* ====================================================================== *
 *  CORE 0: console / transport edge                                      *
 * ====================================================================== */

void nd_terminal_backend_init(void)
{
    int i;
    if (g_inited)
        return;

    nd_spsc_init(&g_tx, g_tx_buf, sizeof(term_tx_msg), ND_TERM_TX_DEPTH);
    for (i = 0; i < NDM_TERM_LINES; i++)
        nd_spsc_init(&g_rx[i], g_rx_buf[i], sizeof(uint8_t), ND_TERM_RX_DEPTH);

    g_busy      = false;
    g_connected = -1;
    g_inited    = true;
}

void nd_terminal_backend_service(void)
{
    term_tx_msg m;
    bool        printed = false;

    /* Drain everything the lines transmitted since the last call. Only the
     * connected line's bytes reach the screen; other lines' TX is discarded
     * (no host is attached to them - a real UART with nothing plugged in). */
    while (nd_spsc_try_remove(&g_tx, &m))   /* core 0 CONSUMER */
    {
        if ((int)m.channel == g_connected)
        {
            putchar((int)m.byte);
            printed = true;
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
    if (channel < 0 || channel >= NDM_TERM_LINES)
        g_connected = -1;
    else
        g_connected = channel;
}

int nd_terminal_backend_connected(void)
{
    return g_connected;
}
