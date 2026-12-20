/**************************************************************************
** ND MASTER CLEAR - see nd_master_clear.h.                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <stddef.h>

#include "nd_master_clear.h"

/* ---- dropping queued work ------------------------------------------------ */

void nd_mcl_abort_dma(nd_dma_engine *e)
{
    nd_dma_request *req;

    if (e == NULL)
        return;

    req = e->_head;
    while (req != NULL)
    {
        nd_dma_request *next = req->_next;

        req->words_moved = req->_index;
        req->done    = true;
        req->error   = true;
        req->_queued = false;
        req->_next   = NULL;
        req = next;
    }
    (void)nd_dma_engine_init(e, e->hal, e->ctx);
}

bool nd_mcl_abort_storage(nd_storage_queue *q)
{
    nd_storage_request *req;
    bool started;

    if (q == NULL)
        return false;

    started = q->_inflight && (q->_head != NULL);
    req = q->_head;
    while (req != NULL)
    {
        nd_storage_request *next = req->_next;

        req->done    = true;
        req->error   = true;
        req->result  = 0;
        req->_queued = false;
        req->_next   = NULL;
        req = next;
    }
    (void)nd_storage_queue_init(q, q->dev);
    return started;
}

/* LOKI's character backends usually finish a request on its first poll.
 * The exception is a terminal byte held back for a network session (its
 * ring is full); after the bound such a request is dropped through the
 * backend's reset op. */
#define CHAR_DRAIN_POLLS 16u

void nd_mcl_abort_char(nd_char_queue *q)
{
    nd_char_request *req;

    if (q == NULL)
        return;

    if (q->_inflight && q->_head != NULL)
    {
        unsigned i;

        for (i = 0u; i < CHAR_DRAIN_POLLS; i++)
            if (q->dev->poll(q->dev->ctx, q->_head))
                break;
        /* Still in flight: a terminal byte held back because the network
         * client's ring is full can wait for ever. The backend drops it on
         * reset, or the line would stay busy after the master clear. */
        if (i == CHAR_DRAIN_POLLS)
            nd_char_reset_channel(q, q->_head->channel);
    }

    req = q->_head;
    while (req != NULL)
    {
        nd_char_request *next = req->_next;

        req->done    = true;
        req->error   = true;
        req->_queued = false;
        req->_next   = NULL;
        req = next;
    }
    (void)nd_char_queue_init(q, q->dev);
}

/* ---- the event, core 1 -> core 0 -------------------------------------------- *
 * One counter, written by core 1 only (single writer), read by core 0. An
 * aligned 32-bit store and load are atomic on the M33; core 0 compares it
 * with the last value it reported, so no event is lost and none is
 * reported twice, however late the service task runs. */
static volatile uint32_t g_mcl_count = 0u;
static uint32_t          g_mcl_reported = 0u;      /* core 0 only */
static nd_mcl_listener   g_listeners[ND_MCL_MAX_LISTENERS];
static unsigned          g_listener_n = 0u;

void nd_mcl_post(void)
{
    g_mcl_count = g_mcl_count + 1u;
}

uint32_t nd_mcl_count(void)
{
    return g_mcl_count;
}

bool nd_mcl_listen(nd_mcl_listener fn)
{
    if (fn == NULL || g_listener_n >= ND_MCL_MAX_LISTENERS)
        return false;
    g_listeners[g_listener_n++] = fn;
    return true;
}

void nd_mcl_service(void)
{
    const uint32_t now = g_mcl_count;

    while (g_mcl_reported != now)
    {
        unsigned i;

        g_mcl_reported++;
        printf("[BUS] master clear (BMCL) #%lu: bus engine and devices reset\r\n",
               (unsigned long)g_mcl_reported);
        for (i = 0u; i < g_listener_n; i++)
            g_listeners[i](g_mcl_reported);
    }
}
