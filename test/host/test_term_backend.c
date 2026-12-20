/**************************************************************************
** HOST TEST - nd_terminal_backend.c: per-line rings and held output     **
**                                                                       **
** Drives the backend through real nd_char queues, one per line, as      **
** nd_devices.c does.                                                     **
**  1. A line a network session owns: 32 bytes fill its ring, the next    **
**     PUT stays in flight (the ND sees its transmitter busy) - and the   **
**     other line's PUTs still complete. tx_get makes room, the held      **
**     byte goes out, in order.                                           **
**  2. A line nobody owns is drained by service() (never held).           **
**  3. Receive ring level for the link's credit.                          **
**  4. Master clear while a byte is held: the line is free afterwards.    **
**  5. The console: a network session taking its line detaches it; the   **
**     connect hook reports the line left and the line taken.             **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "nd_char.h"
#include "nd_master_clear.h"
#include "nd_terminal_backend.h"

static nd_char_queue   q[2];
static nd_char_request rq[2];
static int             completed[2];

static void on_done(void *who, nd_char_request *r)
{
    (void)r;
    completed[(int)(intptr_t)who]++;
}

static void put(int line, uint8_t b)
{
    memset(&rq[line], 0, sizeof(rq[line]));
    rq[line].op          = ND_CHAR_PUT;
    rq[line].channel     = 0u;   /* what a core at tw 0 or 1 sends: the line comes from the dev */
    rq[line].value       = b;
    rq[line].requester   = (void *)(intptr_t)line;
    rq[line].on_complete = on_done;
    CHECK(nd_char_submit(&q[line], &rq[line]), "submit");
}

static void tick_both(int n)
{
    while (n-- > 0)
    {
        nd_char_queue_tick(&q[0]);
        nd_char_queue_tick(&q[1]);
    }
}

static int hook_prev = -9, hook_next = -9, hook_calls = 0;
static void hook(int prev, int next) { hook_prev = prev; hook_next = next; hook_calls++; }

int main(void)
{
    int i;
    uint8_t buf[64];
    uint16_t n;

    nd_terminal_backend_init();
    nd_char_queue_init(&q[0], nd_terminal_backend_dev(0u));
    nd_char_queue_init(&q[1], nd_terminal_backend_dev(1u));

    printf("1. held output on a network line, the other line runs\n");
    nd_terminal_backend_set_link(0u, true);
    for (i = 0; i < ND_TERM_TX_DEPTH; i++)
    {
        put(0, (uint8_t)i);
        tick_both(2);
    }
    CHECK_EQ(completed[0], ND_TERM_TX_DEPTH, "32 bytes fill the ring");
    put(0, 0xAAu);
    tick_both(50);
    CHECK_EQ(completed[0], ND_TERM_TX_DEPTH, "the 33rd stays in flight (transmitter busy)");
    CHECK(!nd_char_queue_idle(&q[0]), "line 1 queue busy");
    for (i = 0; i < 10; i++)
    {
        put(1, (uint8_t)i);
        tick_both(2);
    }
    CHECK_EQ(completed[1], 10, "line 2 is not blocked by line 1");

    n = nd_terminal_backend_tx_get(0u, buf, 5u);
    CHECK_EQ(n, 5u, "the link takes 5");
    CHECK(buf[0] == 0u && buf[4] == 4u, "in order");
    tick_both(2);
    CHECK_EQ(completed[0], ND_TERM_TX_DEPTH + 1, "room made: the held byte went out");
    n = nd_terminal_backend_tx_get(0u, buf, 64u);
    CHECK_EQ(n, ND_TERM_TX_DEPTH - 5 + 1, "the rest, held byte last");
    CHECK_EQ(buf[n - 1u], 0xAAu, "held byte last");

    printf("2. a line nobody owns is drained by service()\n");
    for (i = 0; i < 100; i++)
    {
        put(1, (uint8_t)'.');
        tick_both(2);
        nd_terminal_backend_service();
    }
    CHECK_EQ(completed[1], 110, "never held");
    CHECK_EQ(nd_terminal_backend_tx_get(1u, buf, 64u), 0u, "nothing left in its ring");

    printf("3. receive ring level\n");
    CHECK_EQ(nd_terminal_backend_rx_level(0u), 0u, "empty");
    for (i = 0; i < ND_TERM_RX_DEPTH; i++)
        CHECK(nd_terminal_backend_rx_push(0u, (uint8_t)i), "push");
    CHECK(!nd_terminal_backend_rx_push(0u, 0u), "33rd refused");
    CHECK_EQ(nd_terminal_backend_rx_level(0u), ND_TERM_RX_DEPTH, "level 32");

    printf("4. master clear with a byte held\n");
    for (i = 0; i < ND_TERM_TX_DEPTH; i++)
    {
        put(0, (uint8_t)i);
        tick_both(2);
    }
    put(0, 0xBBu);
    tick_both(10);
    CHECK(!nd_char_queue_idle(&q[0]), "held");
    nd_mcl_abort_char(&q[0]);
    CHECK(nd_char_queue_idle(&q[0]), "queue empty after master clear");
    (void)nd_terminal_backend_tx_get(0u, buf, 64u);
    {
        int before = completed[0];
        put(0, 0x11u);
        tick_both(2);
        CHECK_EQ(completed[0], before + 1, "the line works again (not left busy)");
    }

    printf("5. console and network sessions\n");
    nd_terminal_backend_set_console_hook(hook);
    nd_terminal_backend_connect(1);
    CHECK_EQ(hook_calls, 1, "hook called");
    CHECK(hook_prev == -1 && hook_next == 1, "nothing left, line 2 taken");
    nd_terminal_backend_set_link(1u, true);
    CHECK_EQ(nd_terminal_backend_connected(), -1, "network session took the console's line");
    nd_terminal_backend_service();   /* prints the notice */
    nd_terminal_backend_connect(0);
    CHECK(hook_prev == -1 && hook_next == 0, "after being detached, prev is -1");
    nd_terminal_backend_connect(-1);
    CHECK(hook_prev == 0 && hook_next == -1, "detach reports the line left");

    TD_DONE();
}
