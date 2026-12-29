/**************************************************************************
** ND HDLC BACKEND - see nd_hdlc_backend.h.                               **
**                                                                        **
** The rings are nd_spsc's (free-running head and tail, __dmb between the  **
** frame and the index that publishes it), but a frame is built and read   **
** in its place: 1 KB is not copied through the stack of either side.      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>
#include <stddef.h>

#include "hardware/sync.h"      /* __dmb */
#include "nd_hdlc_backend.h"

typedef struct
{
    uint16_t len;
    uint8_t  data[ND_HDLC_OUTBOUND_BYTES];
} tx_frame;

typedef struct
{
    uint16_t len;
    bool     fcs_bad;
    uint8_t  data[ND_HDLC_MAX_RX_FRAME];
} rx_frame;

typedef struct
{
    tx_frame tx[NDM_HDLC_FRAMES];
    rx_frame rx[NDM_HDLC_FRAMES];
    volatile uint32_t tx_head;      /* core 1 */
    volatile uint32_t tx_tail;      /* core 0 */
    volatile uint32_t rx_head;      /* core 0 */
    volatile uint32_t rx_tail;      /* core 1 */
    volatile bool     used;
    volatile bool     carrier;      /* core 0 */
    bool              carrier_told; /* core 1: what the controller has been told */
    uint32_t          seen_tx_head; /* core 0: at the last service call */
    uint32_t          seen_rx_tail;
} channel;

static channel g_ch[NDM_HDLC_CHANNELS];
static void  (*g_hook)(void);

#define SLOT(n) ((n) & (NDM_HDLC_FRAMES - 1u))

void nd_hdlc_backend_init(void)
{
    memset(g_ch, 0, sizeof(g_ch));      /* the hook stays: the link may come first */
}

void nd_hdlc_backend_use(uint8_t ch)
{
    if (ch < NDM_HDLC_CHANNELS)
        g_ch[ch].used = true;
}

bool nd_hdlc_backend_used(uint8_t ch)
{
    return ch < NDM_HDLC_CHANNELS && g_ch[ch].used;
}

/* ---- core 1 ---------------------------------------------------------------- */

void *nd_hdlc_backend_ctx(uint8_t ch)
{
    return (ch < NDM_HDLC_CHANNELS) ? &g_ch[ch] : NULL;
}

bool nd_hdlc_backend_send(void *send_ctx, const uint8_t *frame, uint16_t len)
{
    channel *c = (channel *)send_ctx;
    uint32_t head = c->tx_head;
    tx_frame *f;

    if (head - c->tx_tail >= NDM_HDLC_FRAMES)
        return false;                   /* offered again on a later tick */
    f = &c->tx[SLOT(head)];
    /* The controller's own buffer is no longer than ours. */
    f->len = (len > sizeof(f->data)) ? (uint16_t)sizeof(f->data) : len;
    memcpy(f->data, frame, f->len);
    __dmb();                            /* the frame before the index */
    c->tx_head = head + 1u;
    return true;
}

void nd_hdlc_backend_tick(uint8_t ch, nd_hdlc *h)
{
    channel *c = &g_ch[ch];
    bool     up = c->carrier;
    uint32_t tail = c->rx_tail;

    if (up != c->carrier_told)
    {
        c->carrier_told = up;
        nd_hdlc_set_carrier(h, up);     /* can raise level 13: only on a change */
    }
    /* Ask for room first: a stopped receiver refuses, and counts each refusal. */
    if (c->rx_head != tail && nd_hdlc_rx_credit(h) != 0u)
    {
        const rx_frame *f = &c->rx[SLOT(tail)];

        __dmb();                        /* the index before the frame */
        if (nd_hdlc_receive_frame(h, f->data, f->len, f->fcs_bad))
        {
            __dmb();                    /* read before the place is free */
            c->rx_tail = tail + 1u;
        }
    }
}

/* ---- core 0 ---------------------------------------------------------------- */

const uint8_t *nd_hdlc_backend_tx_peek(uint8_t ch, uint16_t *len)
{
    channel *c = &g_ch[ch];
    uint32_t tail = c->tx_tail;

    if (c->tx_head == tail)
        return NULL;
    __dmb();
    *len = c->tx[SLOT(tail)].len;
    return c->tx[SLOT(tail)].data;
}

void nd_hdlc_backend_tx_done(uint8_t ch)
{
    channel *c = &g_ch[ch];

    if (c->tx_head == c->tx_tail)
        return;
    __dmb();
    c->tx_tail = c->tx_tail + 1u;
}

unsigned nd_hdlc_backend_rx_room(uint8_t ch)
{
    return NDM_HDLC_FRAMES - (unsigned)(g_ch[ch].rx_head - g_ch[ch].rx_tail);
}

uint8_t *nd_hdlc_backend_rx_slot(uint8_t ch)
{
    return (nd_hdlc_backend_rx_room(ch) != 0u) ? g_ch[ch].rx[SLOT(g_ch[ch].rx_head)].data : NULL;
}

void nd_hdlc_backend_rx_put(uint8_t ch, uint16_t len, bool fcs_bad)
{
    channel  *c = &g_ch[ch];
    rx_frame *f = &c->rx[SLOT(c->rx_head)];

    if (nd_hdlc_backend_rx_room(ch) == 0u)
        return;
    f->len     = len;
    f->fcs_bad = fcs_bad;
    __dmb();
    c->rx_head = c->rx_head + 1u;
}

void nd_hdlc_backend_set_carrier(uint8_t ch, bool up)
{
    if (ch < NDM_HDLC_CHANNELS)
        g_ch[ch].carrier = up;
}

void nd_hdlc_backend_set_hook(void (*hook)(void))
{
    g_hook = hook;
}

void nd_hdlc_backend_service(void)
{
    bool    changed = false;
    uint8_t ch;

    for (ch = 0u; ch < NDM_HDLC_CHANNELS; ch++)
    {
        channel *c = &g_ch[ch];
        uint32_t head = c->tx_head, tail = c->rx_tail;

        if (head != c->seen_tx_head || tail != c->seen_rx_tail)
        {
            c->seen_tx_head = head;
            c->seen_rx_tail = tail;
            changed = true;
        }
    }
    if (changed && g_hook != NULL)
        g_hook();
}

void nd_hdlc_backend_get_stats(uint8_t ch, nd_hdlc_backend_stats *out)
{
    out->frames_out = (ch < NDM_HDLC_CHANNELS) ? g_ch[ch].tx_head : 0u;
    out->frames_in  = (ch < NDM_HDLC_CHANNELS) ? g_ch[ch].rx_tail : 0u;
}
