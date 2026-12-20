/**************************************************************************
** HOST TEST - HDLC TCP route (src/net/ndm_hdlc_route.c)                  **
**                                                                        **
** Two routes back to back over their link messages: TCP bytes (RFC 1662, **
** with FCS) into A, HDLC_FRAME pieces A -> B under B's frame credit, TCP **
** bytes out of B, decoded by an independent libxmsg decoder.             **
**  1. HDLC_LINK: down at start, up when told.                            **
**  2. frames of 2 .. 2048 bytes, full of 7E / 7D / control bytes, fed in **
**     odd-sized chunks, read out slowly: every frame once, in order,     **
**     byte for byte, with a good FCS; A's TCP intake stops when its      **
**     queue is full; B never gets a frame without credit.                **
**  3. a frame with a bad FCS is dropped and counted.                     **
**  4. an aborted frame from the link is dropped; the next one arrives.   **
**  5. the other end restarts in the middle of a long frame: the frame is **
**     sent again from its first piece and arrives once.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_hdlc_route.h"
#include "libhdlc/byte_frame.h"

#define CH 3u

static ndm_hdlc_route A, B;
static uint32_t g_rng = 99u;
static uint32_t rng(void) { g_rng = g_rng * 1103515245u + 12345u; return g_rng >> 8; }

/* One link exchange: what A has for B, and what B has for A. */
static void exchange(void)
{
    static ndm_link_payload p;
    uint16_t off;
    ndm_link_msg m;

    ndm_link_payload_clear(&p);
    ndm_hr_fill(&A, &p);
    off = 0u;
    while (ndm_link_msg_next(p.buf, p.len, &off, &m))
        (void)ndm_hr_handle(&B, &m);

    ndm_link_payload_clear(&p);
    ndm_hr_fill(&B, &p);
    off = 0u;
    while (ndm_link_msg_next(p.buf, p.len, &off, &m))
        (void)ndm_hr_handle(&A, &m);
}

/* ---- the test frames ------------------------------------------------------------ */
#define NFRAMES 12
static const uint16_t SIZES[NFRAMES] = { 2, 3, 100, 489, 490, 491, 980, 1500, 2048, 7, 300, 1999 };
static uint8_t g_frame[NFRAMES][NDM_HR_FRAME_MAX];

static void make_frames(void)
{
    int i, j;
    for (i = 0; i < NFRAMES; i++)
        for (j = 0; j < SIZES[i]; j++)
        {
            uint32_t r = rng() % 6u;
            g_frame[i][j] = (r == 0u) ? 0x7Eu : (r == 1u) ? 0x7Du : (r == 2u) ? (uint8_t)(rng() % 0x20u)
                                                                             : (uint8_t)(i * 13 + j);
        }
}

/* The TCP stream into A: every frame encoded with its FCS. */
static uint8_t  g_in[NFRAMES * (2u * (NDM_HR_FRAME_MAX + 2u) + 2u) + 64u];
static size_t   g_in_len, g_in_pos;

/* What came out of B, decoded independently. */
static byte_frame_rx g_dec;
static uint8_t       g_dec_buf[NDM_HR_FRAME_MAX + 2u];
static int           g_got, g_bad;

static void drain_b(size_t max)
{
    uint8_t out[97];
    size_t n, off = 0u;
    if (max > sizeof(out))
        max = sizeof(out);
    n = ndm_hr_tcp_out(&B, out, max);
    while (off < n)
    {
        size_t used = 0u, len = 0u;
        byte_frame_rx_status st = byte_frame_rx_feed(&g_dec, out + off, n - off, &used);
        off += used;
        if (st == BYTE_FRAME_RX_FRAME)
        {
            const uint8_t *f = byte_frame_rx_frame(&g_dec, &len);
            int k = g_got % NFRAMES;
            if (len != SIZES[k] || memcmp(f, g_frame[k], len) != 0)
                g_bad++;
            g_got++;
        }
        else if (st != BYTE_FRAME_RX_NEED_MORE)
            g_bad++;
    }
}

static void encode_all(int rounds)
{
    int r, i;
    g_in_len = 0u;
    g_in_pos = 0u;
    for (r = 0; r < rounds; r++)
        for (i = 0; i < NFRAMES; i++)
            g_in_len += byte_frame_encode_accm(g_frame[i], SIZES[i], BYTE_FRAME_ACCM_NONE, true,
                                               &g_in[g_in_len], sizeof(g_in) - g_in_len);
}

int main(void)
{
    ndm_link_payload p;
    uint16_t off;
    ndm_link_msg m;
    int ex, partial = 0;

    make_frames();
    ndm_hr_init(&A, CH, BYTE_FRAME_ACCM_NONE);
    ndm_hr_init(&B, CH, BYTE_FRAME_ACCM_ALL_CONTROL);
    (void)byte_frame_rx_init(&g_dec, g_dec_buf, sizeof(g_dec_buf), true);

    printf("1. link state\n");
    ndm_link_payload_clear(&p);
    ndm_hr_fill(&A, &p);
    off = 0u;
    CHECK(ndm_link_msg_next(p.buf, p.len, &off, &m) && m.type == NDM_LINK_MSG_HDLC_LINK &&
          m.data[0] == CH && m.data[1] == 0u, "first: HDLC_LINK down");
    ndm_hr_set_state(&A, true, NDM_HDLC_ROUTE_TCP_SERVER);
    ndm_link_payload_clear(&p);
    ndm_hr_fill(&A, &p);
    off = 0u;
    CHECK(ndm_link_msg_next(p.buf, p.len, &off, &m) && m.type == NDM_LINK_MSG_HDLC_LINK &&
          m.data[1] == 1u && m.data[2] == NDM_HDLC_ROUTE_TCP_SERVER, "then: up, TCP server");
    /* That fill also granted B credit from A; let B see it (A -> B is the
     * direction under test, the grant was for B -> A). */
    off = 0u;
    while (ndm_link_msg_next(p.buf, p.len, &off, &m))
        (void)ndm_hr_handle(&B, &m);

    printf("2. frames both escape sets, slow reader, odd chunks\n");
    encode_all(3);
    for (ex = 0; ex < 20000 && g_got < 3 * NFRAMES; ex++)
    {
        if (g_in_pos < g_in_len)
        {
            size_t chunk = 1u + rng() % 700u, took;
            if (chunk > g_in_len - g_in_pos)
                chunk = g_in_len - g_in_pos;
            took = ndm_hr_tcp_in(&A, &g_in[g_in_pos], chunk);
            if (took < chunk)
                partial++;
            g_in_pos += took;
        }
        exchange();
        if (ex % 5 == 0)
            drain_b(1u + rng() % 97u);      /* the far TCP end reads slowly */
    }
    CHECK_EQ(g_got, 3 * NFRAMES, "every frame out of B");
    CHECK_EQ(g_bad, 0, "each identical, good FCS, in order");
    CHECK(partial > 0, "A's TCP intake stopped while its queue was full");
    CHECK_EQ(B.stats.link_overrun, 0u, "no frame without credit");
    CHECK_EQ(A.stats.frames_from_tcp, (uint32_t)(3 * NFRAMES), "A decoded them all");
    CHECK_EQ(A.stats.fcs_errors + B.stats.bad_msg + B.stats.too_long, 0u, "no errors");

    printf("3. bad FCS\n");
    {
        uint8_t  enc[64];
        size_t   n = byte_frame_encode_accm((const uint8_t *)"\x01\x03hello", 7u,
                                            BYTE_FRAME_ACCM_NONE, true, enc, sizeof(enc));
        enc[4] ^= 0x01u;                    /* a bit wrong in "hello" */
        (void)ndm_hr_tcp_in(&A, enc, n);
        for (ex = 0; ex < 20; ex++) { exchange(); drain_b(97u); }
        CHECK_EQ(A.stats.fcs_errors, 1u, "counted");
        CHECK_EQ(g_got, 3 * NFRAMES, "nothing passed on");
    }

    printf("4. an aborted frame from the link\n");
    {
        uint8_t d[6] = { CH, NDM_HDLC_F_FIRST, 1, 2, 3, 4 };
        uint32_t before = B.stats.frames_to_tcp;
        exchange();                          /* B grants A; A has nothing */
        /* Play A sending a frame by hand: it spends one of A's credits, as
         * ndm_hr_fill does for a first piece. */
        CHECK(A.credit_up > 0u, "A holds credit from B");
        A.credit_up--;
        m.type = NDM_LINK_MSG_HDLC_FRAME; m.tag = 0u; m.data = d; m.len = 6u;
        (void)ndm_hr_handle(&B, &m);
        d[1] = NDM_HDLC_F_ABORT;
        m.len = 2u;
        (void)ndm_hr_handle(&B, &m);
        CHECK_EQ(B.stats.link_aborts, 1u, "abort counted");
        drain_b(97u);
        CHECK_EQ(B.stats.frames_to_tcp, before, "nothing to TCP");
        encode_all(1);
        for (ex = 0; ex < 4000 && g_got < 4 * NFRAMES; ex++)
        {
            if (g_in_pos < g_in_len)
                g_in_pos += ndm_hr_tcp_in(&A, &g_in[g_in_pos], g_in_len - g_in_pos);
            exchange();
            drain_b(97u);
        }
        CHECK_EQ(g_got, 4 * NFRAMES, "the frames after it arrive");
        CHECK_EQ(g_bad, 0, "intact");
        CHECK_EQ(B.stats.link_overrun + B.stats.bad_msg, 0u, "no frame without credit, no stray piece");
    }

    printf("5. restart in the middle of a long frame\n");
    {
        int restarted = 0;
        encode_all(1);
        for (ex = 0; ex < 4000 && g_got < 5 * NFRAMES; ex++)
        {
            if (g_in_pos < g_in_len)
                g_in_pos += ndm_hr_tcp_in(&A, &g_in[g_in_pos], g_in_len - g_in_pos);
            exchange();
            if (!restarted && A.up_sent > 0u && A.up[A.up_head].len >= 1500u)
            {
                ndm_hr_peer_reset(&A);       /* both ends see the other restart */
                ndm_hr_peer_reset(&B);
                restarted = 1;
            }
            drain_b(97u);
        }
        CHECK(restarted, "a restart happened mid-frame");
        CHECK_EQ(g_got, 5 * NFRAMES, "every frame once");
        CHECK_EQ(g_bad, 0, "none damaged");
    }

    TD_DONE();
}
