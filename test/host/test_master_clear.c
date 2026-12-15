/**************************************************************************
** HOST TEST - nd_master_clear.c: dropping queued work on BMCL~          **
**                                                                       **
** The master clear drops every request queued in NDDeviceCore's DMA     **
** engine, storage queue and character queue, without the completion     **
** callback, and leaves each queue usable again. Run here against the    **
** genuine library queues (lib/NDDeviceCore) with small fake backends:    **
**   - every request done + error + no longer queued, callback NOT called **
**   - the same request structs can be submitted again and complete      **
**   - a storage request already started is reported (the caller must    **
**     abandon it at the backend)                                        **
**   - a character request in flight is polled to its end, so the        **
**     backend's one-at-a-time gate is free again                        **
**   - the core 1 -> core 0 event: one report and one listener call per  **
**     master clear, none lost, none twice                               **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "nd_master_clear.h"

/* ---- a DMA hal: one word in flight, completes on the second poll ------- */
static struct { bool busy; int polls; int starts; } g_hal_st;

static bool hal_start(void *ctx, uint32_t a, bool w, uint16_t d)
{
    (void)ctx; (void)a; (void)w; (void)d;
    if (g_hal_st.busy)
        return false;
    g_hal_st.busy  = true;
    g_hal_st.polls = 0;
    g_hal_st.starts++;
    return true;
}

static bool hal_poll(void *ctx, uint16_t *rd, bool *err)
{
    (void)ctx;
    if (!g_hal_st.busy || ++g_hal_st.polls < 2)
        return false;
    g_hal_st.busy = false;
    if (rd)  *rd  = 0x1111u;
    if (err) *err = false;
    return true;
}

static bool hal_busy(void *ctx)
{
    (void)ctx;
    return g_hal_st.busy;
}

static const nd_bus_hal g_hal = {
    .dma_start = hal_start,
    .dma_poll  = hal_poll,
    .dma_busy  = hal_busy
};

static int g_completions;

static void on_dma(void *r, nd_dma_request *req)     { (void)r; (void)req; g_completions++; }
static void on_stor(void *r, nd_storage_request *req) { (void)r; (void)req; g_completions++; }
static void on_char(void *r, nd_char_request *req)    { (void)r; (void)req; g_completions++; }

static void test_dma(void)
{
    nd_dma_engine e;
    nd_dma_request a, b;
    uint16_t buf_a[4] = { 1, 2, 3, 4 }, buf_b[2] = { 5, 6 };
    int i;

    memset(&g_hal_st, 0, sizeof g_hal_st);
    CHECK(nd_dma_engine_init(&e, &g_hal, NULL), "dma: engine init");
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    a.dir = ND_DMA_TO_MEMORY;   a.buffer = buf_a; a.word_count = 4; a.on_complete = on_dma;
    b.dir = ND_DMA_FROM_MEMORY; b.buffer = buf_b; b.word_count = 2; b.on_complete = on_dma;
    CHECK(nd_dma_submit(&e, &a) && nd_dma_submit(&e, &b), "dma: two requests queued");
    for (i = 0; i < 4; i++)
        nd_dma_engine_tick(&e);                 /* a: word 0 started, polled twice, word 1 started */
    CHECK(e._inflight, "dma: a word is in flight when the clear comes");

    g_completions = 0;
    g_hal_st.busy = false;                      /* the bus backend dropped its word */
    nd_mcl_abort_dma(&e);
    CHECK(nd_dma_engine_idle(&e), "dma: engine idle after the clear");
    CHECK(a.done && a.error && !a._queued, "dma: the active request is done + error, not queued");
    CHECK_EQ(a.words_moved, 1u, "dma: it records the words that did move");
    CHECK(b.done && b.error && !b._queued, "dma: the waiting request is done + error, not queued");
    CHECK_EQ(g_completions, 0, "dma: no completion callback");
    CHECK(e.hal == &g_hal, "dma: same backend after the clear");

    CHECK(nd_dma_submit(&e, &b), "dma: the same request can be submitted again");
    for (i = 0; i < 20 && !b.done; i++)
        nd_dma_engine_tick(&e);
    CHECK(b.done && !b.error && g_completions == 1, "dma: and it completes normally");
}

/* ---- a storage backend: start, then done on the third poll -------------- */
static struct { bool busy; int polls; } g_sd;

static bool sd_start(void *ctx, nd_storage_request *r)
{
    (void)ctx; (void)r;
    if (g_sd.busy)
        return false;
    g_sd.busy  = true;
    g_sd.polls = 0;
    return true;
}

static bool sd_poll(void *ctx, nd_storage_request *r)
{
    (void)ctx;
    if (!g_sd.busy || ++g_sd.polls < 3)
        return false;
    g_sd.busy = false;
    r->result = (int32_t)r->byte_count;
    return true;
}

static bool sd_busy(void *ctx)
{
    (void)ctx;
    return g_sd.busy;
}

static const nd_storage_dev g_sd_dev = { sd_start, sd_poll, sd_busy, NULL, NULL };

static void test_storage(void)
{
    nd_storage_queue q;
    nd_storage_request a, b;
    uint8_t buf[16];
    int i;

    memset(&g_sd, 0, sizeof g_sd);
    CHECK(nd_storage_queue_init(&q, &g_sd_dev), "storage: queue init");
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    a.buffer = buf; a.byte_count = 16; a.on_complete = on_stor;
    b.buffer = buf; b.byte_count = 16; b.on_complete = on_stor;

    /* nothing started yet: nothing to abandon */
    CHECK(nd_storage_submit(&q, &a), "storage: one queued");
    g_completions = 0;
    CHECK(!nd_mcl_abort_storage(&q), "storage: a request not yet started is not reported as started");
    CHECK(a.done && a.error && !a._queued && nd_storage_queue_idle(&q), "storage: dropped, queue idle");

    /* one started at the backend, one waiting */
    CHECK(nd_storage_submit(&q, &a) && nd_storage_submit(&q, &b), "storage: two queued");
    nd_storage_queue_tick(&q);                  /* a started */
    CHECK(nd_mcl_abort_storage(&q), "storage: the started request is reported");
    CHECK(a.done && a.error && !a._queued && b.done && b.error && !b._queued,
          "storage: both dropped");
    CHECK_EQ(g_completions, 0, "storage: no completion callback");
    CHECK(nd_storage_queue_idle(&q), "storage: queue idle");

    /* the backend still works on the abandoned op: a new request waits */
    CHECK(nd_storage_submit(&q, &b), "storage: resubmitted");
    nd_storage_queue_tick(&q);
    CHECK(!b.done, "storage: it waits while the backend is busy");
    g_sd.busy = false;                          /* the abandoned op let go (the bridge reaps it) */
    for (i = 0; i < 10 && !b.done; i++)
        nd_storage_queue_tick(&q);
    CHECK(b.done && !b.error && g_completions == 1, "storage: then it completes normally");
}

/* ---- a character backend: busy from start until the first poll --------- */
static struct { bool busy; int polls; } g_ch;

static bool ch_start(void *ctx, nd_char_request *r)
{
    (void)ctx; (void)r;
    if (g_ch.busy)
        return false;
    g_ch.busy = true;
    return true;
}

static bool ch_poll(void *ctx, nd_char_request *r)
{
    (void)ctx;
    g_ch.polls++;
    g_ch.busy = false;
    r->done = true;
    return true;
}

static bool ch_busy(void *ctx)
{
    (void)ctx;
    return g_ch.busy;
}

static const nd_char_dev g_ch_dev = { ch_start, ch_poll, ch_busy, NULL, NULL, NULL };

static void test_char(void)
{
    nd_char_queue q;
    nd_char_request a, b;

    memset(&g_ch, 0, sizeof g_ch);
    CHECK(nd_char_queue_init(&q, &g_ch_dev), "char: queue init");
    memset(&a, 0, sizeof a);
    memset(&b, 0, sizeof b);
    a.op = ND_CHAR_PUT; a.value = 'A'; a.on_complete = on_char;
    b.op = ND_CHAR_PUT; b.value = 'B'; b.on_complete = on_char;
    CHECK(nd_char_submit(&q, &a) && nd_char_submit(&q, &b), "char: two queued");
    nd_char_queue_tick(&q);                     /* a started: backend busy */
    CHECK(g_ch.busy, "char: the backend is busy with the first");

    g_completions = 0;
    nd_mcl_abort_char(&q);
    CHECK(!g_ch.busy && g_ch.polls == 1, "char: the request in flight was polled to its end");
    CHECK(a.done && !a._queued && b.done && b.error && !b._queued, "char: both dropped");
    CHECK_EQ(g_completions, 0, "char: no completion callback");
    CHECK(nd_char_queue_idle(&q), "char: queue idle");
    CHECK(nd_char_submit(&q, &b), "char: resubmitted");
    nd_char_queue_tick(&q);
    nd_char_queue_tick(&q);
    CHECK(b.done && g_completions == 1, "char: and it completes normally");
}

/* ---- the event --------------------------------------------------------- */
static uint32_t g_heard[8];
static int      g_heard_n;

static void listener(uint32_t count)
{
    if (g_heard_n < 8)
        g_heard[g_heard_n++] = count;
}

static void test_event(void)
{
    uint32_t base = nd_mcl_count();

    CHECK(nd_mcl_listen(listener), "event: listener registered");
    CHECK(!nd_mcl_listen(NULL), "event: a NULL listener is refused");
    nd_mcl_service();
    CHECK_EQ(g_heard_n, 0, "event: nothing reported before a clear");

    nd_mcl_post();
    nd_mcl_post();                              /* two before core 0 looks */
    CHECK_EQ(nd_mcl_count() - base, 2u, "event: counted");
    nd_mcl_service();
    CHECK_EQ(g_heard_n, 2, "event: both reported, none lost");
    CHECK(g_heard[0] == base + 1u && g_heard[1] == base + 2u, "event: in order, with the running count");
    nd_mcl_service();
    CHECK_EQ(g_heard_n, 2, "event: none reported twice");
}

int main(void)
{
    test_dma();
    test_storage();
    test_char();
    test_event();
    TD_DONE();
}
