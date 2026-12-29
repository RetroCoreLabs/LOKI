/**************************************************************************
** HOST TEST - HDLC frames between the controllers and the ESP32         **
** (src/link/ndm_link_hdlc.c, src/bus/nd_hdlc_backend.c)                  **
**                                                                        **
** The controller end is played here through the backend's calls for core **
** 1 (the real controller is in host_pio_devices); the other end of the   **
** messages is the ESP32's real route (ndm_hdlc_route.c), one per channel, **
** with TCP bytes in and out of it.                                       **
**  1. a channel without a controller: nothing sent, no credit, messages  **
**     taken and ignored.                                                 **
**  2. HDLC_LINK up and down is the carrier; frames while down are        **
**     dropped, not kept for the next caller.                             **
**  3. two channels, both ways at once, 1 to 1022 bytes (1088 out), slow  **
**     readers at both ends: every frame once, in order, byte for byte,   **
**     on its own channel; never one without credit.                      **
**  4. a stopped controller: the ring fills, no more credit, nothing      **
**     lost when it goes on.                                              **
**  5. too long a frame, one called off, one without credit, bad FCS.     **
**  6. the line drops in the middle of a frame each way; the ESP restarts  **
**     in the middle of a frame: the next frame is whole.                 **
**  7. the hook is called when core 1 leaves a frame or makes room.       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_hdlc.h"
#include "ndm_hdlc_route.h"

static ndm_link_hdlc  R;                    /* the RP2350's end                */
static ndm_hdlc_route E[2];                 /* the ESP's, channels 0 and 1     */
static ndm_link_payload P;

static uint8_t pat(unsigned ch, unsigned frame, unsigned i)
{
    return (uint8_t)(ch * 101u + frame * 37u + i * 7u + (i >> 8));
}

static void to_esp(void)
{
    uint16_t     off = 0u;
    ndm_link_msg m;

    ndm_link_payload_clear(&P);
    ndm_link_hdlc_fill(&R, &P);
    while (ndm_link_msg_next(P.buf, P.len, &off, &m))
        if (!ndm_hr_handle(&E[0], &m))
            CHECK(ndm_hr_handle(&E[1], &m), "a message for one of the two routes");
}

static void to_rp(ndm_hdlc_route *r)
{
    uint16_t     off = 0u;
    ndm_link_msg m;

    ndm_link_payload_clear(&P);
    ndm_hr_fill(r, &P);
    while (ndm_link_msg_next(P.buf, P.len, &off, &m))
        CHECK(ndm_link_hdlc_handle(&R, &m), "HDLC_* messages are ours");
}

static void exchange(void)
{
    to_esp();
    to_rp(&E[0]);
    to_rp(&E[1]);
}

static void msg(uint8_t type, const uint8_t *d, uint16_t n)
{
    ndm_link_msg m = { type, 0u, n, d };
    (void)ndm_link_hdlc_handle(&R, &m);
}

/* What core 1 does with a frame from the line. The backend's own call for that
 * wants a controller, so the test keeps one that is only a frame queue. */
static nd_hdlc H[2];

static void h_running(unsigned ch, bool on)
{
    if (on)
        H[ch].rrts |= ND_HDLC_RRTS_RECEIVER_ACTIVE;
    else
        H[ch].rrts &= (uint16_t)~ND_HDLC_RRTS_RECEIVER_ACTIVE;
}

/* Take one frame out of the controller's queue. @return its length or 0. */
static uint16_t h_take(unsigned ch, const uint8_t **data, bool *bad)
{
    nd_hdlc_rx_slot *s = &H[ch].rx_queue[H[ch].rx_q_head];

    if (H[ch].rx_q_count == 0u)
        return 0u;
    H[ch].rx_q_head = (uint8_t)((H[ch].rx_q_head + 1u) % ND_HDLC_RX_QUEUE_FRAMES);
    H[ch].rx_q_count--;
    *data = s->data;
    *bad  = s->fcs_bad;
    return s->len;
}

static bool send(unsigned ch, unsigned frame, uint16_t len)
{
    static uint8_t f[ND_HDLC_OUTBOUND_BYTES];
    unsigned       i;

    for (i = 0u; i < len; i++)
        f[i] = pat(ch, frame, i);
    return nd_hdlc_backend_send(nd_hdlc_backend_ctx((uint8_t)ch), f, len);
}

/* TCP bytes of one frame into the ESP. */
static bool tcp_in(unsigned ch, unsigned frame, uint16_t len)
{
    static uint8_t f[NDM_HR_FRAME_MAX], enc[2u * NDM_HR_FRAME_MAX + 16u];
    unsigned       i;
    size_t         n;

    if (E[ch].up_count >= NDM_HR_QUEUE)
        return false;
    for (i = 0u; i < len; i++)
        f[i] = pat(ch + 2u, frame, i);
    n = byte_frame_encode_accm(f, len, BYTE_FRAME_ACCM_NONE, true, enc, sizeof enc);
    return ndm_hr_tcp_in(&E[ch], enc, n) == n;
}

static byte_frame_rx g_dec[2];
static uint8_t       g_dec_buf[2][NDM_HR_FRAME_MAX + 2u];

/* TCP bytes out of the ESP. @return a frame's length, or 0. */
static size_t tcp_out(unsigned ch, const uint8_t **data)
{
    uint8_t b;
    size_t  used, len = 0u;

    while (ndm_hr_tcp_out(&E[ch], &b, 1u) == 1u)
        if (byte_frame_rx_feed(&g_dec[ch], &b, 1u, &used) == BYTE_FRAME_RX_FRAME)
        {
            *data = byte_frame_rx_frame(&g_dec[ch], &len);
            return len;
        }
    return 0u;
}

static bool same(const uint8_t *d, unsigned ch, unsigned frame, size_t len)
{
    size_t i;
    for (i = 0u; i < len; i++)
        if (d[i] != pat(ch, frame, (unsigned)i))
            return false;
    return true;
}

static int  g_hooks;
static void hook(void) { g_hooks++; }

static const uint16_t OUT[8] = { 2u, 490u, 491u, 1022u, 3u, 1088u, 980u, 64u };
static const uint16_t IN[8]  = { 1022u, 2u, 489u, 981u, 490u, 7u, 1021u, 300u };

int main(void)
{
    ndm_link_msg   m;
    uint16_t       off;
    const uint8_t *d = NULL;
    bool           bad = false;
    unsigned       ch, i, n, sent[2] = { 0u, 0u }, got[2] = { 0u, 0u };
    unsigned       fed[2] = { 0u, 0u }, seen[2] = { 0u, 0u }, wrong = 0u, waits = 0u;

    nd_hdlc_backend_set_hook(hook);
    nd_hdlc_backend_init();
    ndm_link_hdlc_init(&R);
    for (i = 0u; i < 2u; i++)
    {
        ndm_hr_init(&E[i], (uint8_t)i, BYTE_FRAME_ACCM_NONE);
        byte_frame_rx_init(&g_dec[i], g_dec_buf[i], sizeof g_dec_buf[i], true);
    }

    printf("1. no controller\n");
    {
        static const uint8_t up[3] = { 0u, 1u, 1u }, far[3] = { 200u, 1u, 1u };
        ndm_link_payload_clear(&P);
        ndm_link_hdlc_fill(&R, &P);
        CHECK_EQ(P.len, 0u, "nothing to send");
        msg(NDM_LINK_MSG_HDLC_LINK, up, 3u);
        CHECK(!R.ch[0].up, "HDLC_LINK for a channel without controller ignored");
        msg(NDM_LINK_MSG_HDLC_LINK, far, 3u);
        msg(NDM_LINK_MSG_HDLC_FRAME, up, 0u);
        m.type = NDM_LINK_MSG_PING; m.len = 0u; m.tag = 0u; m.data = NULL;
        CHECK(!ndm_link_hdlc_handle(&R, &m), "other kinds are not ours");
    }
    nd_hdlc_backend_use(0u);
    nd_hdlc_backend_use(1u);

    printf("2. carrier\n");
    CHECK(send(0u, 0u, 20u), "a frame while the line is down is taken");
    exchange();
    CHECK_EQ(R.ch[0].stats.dropped_down, 1u, "and dropped");
    nd_hdlc_backend_tick(0u, &H[0]);
    CHECK(!H[0].m_connected, "no carrier");
    ndm_hr_set_state(&E[0], true, NDM_HDLC_ROUTE_TCP_SERVER);
    ndm_hr_set_state(&E[1], true, NDM_HDLC_ROUTE_TCP_CLIENT);
    exchange();
    CHECK(R.ch[0].up && R.ch[1].up && R.ch[1].route == 2u, "up, with the route");
    nd_hdlc_backend_tick(0u, &H[0]);
    nd_hdlc_backend_tick(1u, &H[1]);
    CHECK(H[0].m_connected && H[1].m_connected, "the controllers have carrier");
    CHECK_EQ(tcp_out(0u, &d), 0u, "the dropped frame does not show up now");

    printf("3. both ways, two channels\n");
    h_running(0u, true);
    h_running(1u, true);
    for (n = 0u; n < 4000u && (got[0] < 24u || got[1] < 24u || seen[0] < 24u || seen[1] < 24u); n++)
    {
        for (ch = 0u; ch < 2u; ch++)
        {
            size_t len;

            if (sent[ch] < 24u)
            {
                if (send(ch, sent[ch], OUT[(sent[ch] + ch) % 8u]))
                    sent[ch]++;
                else
                    waits++;
            }
            if (fed[ch] < 24u && tcp_in(ch, fed[ch], IN[(fed[ch] + ch) % 8u]))
                fed[ch]++;
            nd_hdlc_backend_tick((uint8_t)ch, &H[ch]);
            /* slow readers: one of them now and then */
            if (n % 5u == ch && (len = tcp_out(ch, &d)) != 0u)
            {
                if (len != OUT[(got[ch] + ch) % 8u] || !same(d, ch, got[ch], len))
                    wrong++;
                got[ch]++;
            }
            if (n % 4u == ch && (len = h_take(ch, &d, &bad)) != 0u)
            {
                if (len != IN[(seen[ch] + ch) % 8u] || bad || !same(d, ch + 2u, seen[ch], len))
                    wrong++;
                seen[ch]++;
            }
        }
        exchange();
    }
    for (ch = 0u; ch < 2u; ch++)
    {
        CHECK_EQ(got[ch], 24u, "every frame to TCP");
        CHECK_EQ(seen[ch], 24u, "every frame to the controller");
        CHECK_EQ(R.ch[ch].stats.overrun + R.ch[ch].stats.bad_msg + R.ch[ch].stats.too_long, 0u,
                 "none without credit, none cut");
        CHECK_EQ(E[ch].stats.link_overrun + E[ch].stats.bad_msg + E[ch].stats.too_long, 0u,
                 "nor at the ESP");
    }
    CHECK_EQ(wrong, 0u, "whole, in order, on its own channel");
    CHECK(waits > 0u, "the controller had to offer a frame again");

    printf("4. a stopped controller\n");
    h_running(0u, false);
    for (i = 0u; i < 12u; i++)
    {
        (void)tcp_in(0u, 100u + i, 50u);
        exchange();
        nd_hdlc_backend_tick(0u, &H[0]);
    }
    CHECK_EQ(nd_hdlc_backend_rx_room(0u), 0u, "the ring is full");
    CHECK_EQ(R.ch[0].granted, 0u, "no credit out");
    CHECK_EQ(E[0].up_count, NDM_HR_QUEUE, "the ESP holds the rest, TCP waits");
    CHECK_EQ(H[0].rx_frames_refused, 0u, "a stopped receiver is not asked");
    h_running(0u, true);
    for (i = 0u, n = 0u; i < 60u; i++)
    {
        nd_hdlc_backend_tick(0u, &H[0]);
        if (h_take(0u, &d, &bad) == 50u && same(d, 2u, 100u + n, 50u))
            n++;
        exchange();
    }
    CHECK_EQ(n, NDM_HR_QUEUE + NDM_HDLC_FRAMES, "all it held, in order");

    printf("5. bad ones\n");
    {
        static uint8_t f[2u + NDM_LINK_HDLC_PIECE];
        uint8_t        g0 = R.ch[0].granted;

        CHECK(tcp_in(0u, 1u, 1023u), "1023 bytes from TCP");
        CHECK(tcp_in(0u, 2u, 30u), "and a good one");
        for (i = 0u; i < 10u; i++)
        {
            exchange();
            nd_hdlc_backend_tick(0u, &H[0]);
        }
        CHECK_EQ(R.ch[0].stats.too_long, 1u, "too long: counted");
        CHECK(h_take(0u, &d, &bad) == 30u && same(d, 2u, 2u, 30u), "the next one arrives");
        CHECK_EQ(R.ch[0].granted, g0, "credit as before");

        f[0] = 0u;
        f[1] = NDM_LINK_HDLC_FIRST;
        msg(NDM_LINK_MSG_HDLC_FRAME, f, 40u);
        f[1] = NDM_LINK_HDLC_ABORT;
        msg(NDM_LINK_MSG_HDLC_FRAME, f, 2u);
        CHECK_EQ(R.ch[0].stats.aborted, 1u, "called off");
        f[1] = NDM_LINK_HDLC_FIRST | NDM_LINK_HDLC_LAST | NDM_LINK_HDLC_BAD_FCS;
        msg(NDM_LINK_MSG_HDLC_FRAME, f, 12u);
        nd_hdlc_backend_tick(0u, &H[0]);
        CHECK(h_take(0u, &d, &bad) == 10u && bad, "bad FCS handed on as such");
        CHECK_EQ(R.ch[0].granted, 0u, "its credit is used up");
        msg(NDM_LINK_MSG_HDLC_FRAME, f, 12u);
        CHECK_EQ(R.ch[0].stats.overrun, 1u, "without credit: refused and counted");
        /* these did not come from E[0]: bring its count back in step */
        E[0].credit_up = 0u;
        exchange();
        CHECK_EQ(E[0].credit_up, NDM_HDLC_FRAMES, "credit for the free places again");
    }

    printf("6. line and ESP lost in the middle of a frame\n");
    CHECK(send(0u, 7u, 1000u) && send(0u, 8u, 900u), "two frames out");
    CHECK(tcp_in(0u, 7u, 1000u), "one in");
    exchange();
    CHECK(R.ch[0].sent != 0u && R.ch[0].assembling, "both ways half sent");
    ndm_hr_set_state(&E[0], false, NDM_HDLC_ROUTE_TCP_SERVER);
    exchange();
    exchange();
    CHECK(!E[0].assembling, "the ESP was told to forget its half");
    CHECK_EQ(R.ch[0].stats.dropped_down, 3u, "both frames out are gone");
    nd_hdlc_backend_tick(0u, &H[0]);
    CHECK(!H[0].m_connected, "carrier down");
    ndm_hr_set_state(&E[0], true, NDM_HDLC_ROUTE_TCP_SERVER);
    for (i = 0u; i < 6u; i++)
    {
        exchange();
        nd_hdlc_backend_tick(0u, &H[0]);
    }
    CHECK_EQ(h_take(0u, &d, &bad), 0u, "no half frame to the controller");
    CHECK(send(0u, 9u, 700u) && tcp_in(0u, 9u, 800u), "the next ones");
    exchange();
    CHECK(R.ch[0].sent != 0u && R.ch[0].assembling, "half sent again");

    ndm_hr_init(&E[0], 0u, BYTE_FRAME_ACCM_NONE);       /* the ESP starts again */
    ndm_link_hdlc_peer_reset(&R);
    nd_hdlc_backend_tick(0u, &H[0]);
    CHECK(!H[0].m_connected, "carrier down when the ESP restarts");
    exchange();
    ndm_hr_set_state(&E[0], true, NDM_HDLC_ROUTE_TCP_SERVER);
    exchange();
    CHECK(send(0u, 10u, 600u) && tcp_in(0u, 10u, 610u), "after it");
    for (i = 0u, n = 0u; i < 8u; i++)
    {
        size_t len;
        exchange();
        nd_hdlc_backend_tick(0u, &H[0]);
        if ((len = tcp_out(0u, &d)) != 0u)
            n += (len == 600u && same(d, 0u, 10u, 600u)) ? 1u : 100u;
        if ((len = h_take(0u, &d, &bad)) != 0u)
            n += (len == 610u && same(d, 2u, 10u, 610u)) ? 10u : 100u;
    }
    CHECK_EQ(n, 11u, "one whole frame each way, nothing else");

    printf("7. the hook\n");
    nd_hdlc_backend_service();
    g_hooks = 0;
    nd_hdlc_backend_service();
    CHECK_EQ(g_hooks, 0, "nothing new: not called");
    CHECK(send(1u, 1u, 5u), "a frame");
    nd_hdlc_backend_service();
    nd_hdlc_backend_service();
    CHECK_EQ(g_hooks, 1, "called once for it");
    nd_hdlc_backend_rx_put(1u, 4u, false);
    nd_hdlc_backend_service();
    nd_hdlc_backend_tick(1u, &H[1]);
    nd_hdlc_backend_service();
    CHECK_EQ(g_hooks, 2, "and once when core 1 has made room");
    (void)off;

    TD_DONE();
}
