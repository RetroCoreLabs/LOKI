/**************************************************************************
** HOST TEST - ndm_link_proto.c: the companion link's portable core      **
**                                                                       **
** 1. CRC-32 against the IEEE 802.3 check value.                          **
**    (Frame size, payload and message limits follow ndm_link_proto.h.)    **
** 2. Frame build/check: good frame, corrupted byte, slave not armed,     **
**    other major version, oversize LEN.                                  **
** 3. Messages: put until full, walk them back, a malformed length.       **
** 4. Delivery: two end points (the RP2350 master and the ESP32 slave)    **
**    exchange frames full duplex like the real SPI link, with ~1 in 7   **
**    frames corrupted in each direction. Every payload carries a running **
**    number; the receiver checks it gets each number exactly once and in **
**    order. Then one end "reboots" (new session) in the middle of the    **
**    stream and both streams must start again cleanly.                   **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"

/* ---- a tiny deterministic PRNG for the corruption pattern --------------- */
static uint32_t g_rng = 12345u;

static uint32_t rng(void)
{
    g_rng = g_rng * 1103515245u + 12345u;
    return g_rng >> 8;
}

/* ---- one simulated end point: ARQ + a numbered stream ------------------- */
typedef struct
{
    ndm_link_arq arq;
    uint32_t next_to_queue;   /* running number of the next payload to queue */
    uint32_t next_expected;   /* running number we expect from the peer next */
    uint32_t delivered;
    int      order_errors;
} endpoint;

static void ep_init(endpoint *e, uint8_t session)
{
    memset(e, 0, sizeof(*e));
    ndm_link_arq_init(&e->arq, session);
}

static void ep_fill(endpoint *e, uint32_t total)
{
    while (e->next_to_queue < total && ndm_link_arq_can_queue(&e->arq))
    {
        ndm_link_payload p;
        uint8_t num[4];

        ndm_link_payload_clear(&p);
        memcpy(num, &e->next_to_queue, 4);
        ndm_link_msg_put(&p, NDM_LINK_MSG_PING, 0, num, 4);
        ndm_link_arq_queue(&e->arq, p.buf, p.len);
        e->next_to_queue++;
    }
}

static void ep_take(endpoint *e, const uint8_t *frame)
{
    const uint8_t *payload = NULL;
    uint16_t len = 0;
    unsigned r = ndm_link_arq_receive(&e->arq, frame, &payload, &len);

    if (r & NDM_LINK_RX_PEER_RESET)
    {
        /* What a real application does: everything queued was dropped,
         * start the stream again (a real one would send HELLO first). */
        e->next_to_queue = 0;
        e->next_expected = 0;
    }
    if (r & NDM_LINK_RX_DATA)
    {
        uint16_t off = 0;
        ndm_link_msg m;
        uint32_t num;

        if (ndm_link_msg_next(payload, len, &off, &m) && m.len == 4)
        {
            memcpy(&num, m.data, 4);
            if (num != e->next_expected)
            {
                e->order_errors++;
            }
            e->next_expected = num + 1;
            e->delivered++;
        }
        else
        {
            e->order_errors++;
        }
    }
}

/* Run exchanges until both streams are complete or `limit` is hit.
 * corrupt_one_in = 0 disables corruption. Returns the exchanges used. */
static uint32_t run(endpoint *a, endpoint *b, uint32_t total, uint32_t limit,
                    uint32_t corrupt_one_in)
{
    uint8_t fa[NDM_LINK_FRAME_SIZE];
    uint8_t fb[NDM_LINK_FRAME_SIZE];
    uint32_t n;

    for (n = 0; n < limit; n++)
    {
        ep_fill(a, total);
        ep_fill(b, total);
        if (a->next_expected >= total && b->next_expected >= total
            && !ndm_link_arq_wants_exchange(&a->arq) && !ndm_link_arq_wants_exchange(&b->arq))
        {
            break;
        }
        /* The master clocks only when one side wants it (REQ or RDY). */
        if (!ndm_link_arq_wants_exchange(&a->arq) && !ndm_link_arq_wants_exchange(&b->arq))
        {
            break;
        }
        ndm_link_arq_prepare(&a->arq, fa);
        ndm_link_arq_prepare(&b->arq, fb);
        if (corrupt_one_in && (rng() % corrupt_one_in) == 0)
        {
            fa[rng() % NDM_LINK_FRAME_SIZE] ^= (uint8_t)(1u << (rng() % 8));
        }
        if (corrupt_one_in && (rng() % corrupt_one_in) == 0)
        {
            fb[rng() % NDM_LINK_FRAME_SIZE] ^= (uint8_t)(1u << (rng() % 8));
        }
        ep_take(a, fb);
        ep_take(b, fa);
    }
    return n;
}

int main(void)
{
    uint8_t frame[NDM_LINK_FRAME_SIZE];
    ndm_link_frame_info info;
    uint32_t crc;

    /* --- 1. CRC-32 check value ---------------------------------------- */
    CHECK_EQ(ndm_link_crc32((const uint8_t *)"123456789", 9), 0xCBF43926u,
             "CRC-32 of \"123456789\" is the IEEE check value");

    /* --- 2. frames ------------------------------------------------------ */
    ndm_link_frame_build(frame, 0x21, 0x42, 7, 6, (const uint8_t *)"abc", 3);
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_OK, "good frame accepted");
    CHECK_EQ(info.session, 0x21, "session read back");
    CHECK_EQ(info.ack_session, 0x42, "ack session read back");
    CHECK_EQ(info.seq, 7, "seq read back");
    CHECK_EQ(info.ack, 6, "ack read back");
    CHECK_EQ(info.len, 3, "len read back");
    CHECK(memcmp(info.payload, "abc", 3) == 0, "payload read back");
    CHECK_EQ(frame[NDM_LINK_OFF_PAYLOAD + 3], 0, "payload padded with zeros");

    frame[100] ^= 0x10;
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_BAD_CRC, "one flipped bit is caught");

    memset(frame, 0, sizeof(frame));
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_NOT_ARMED, "all zeros = slave not armed");
    memset(frame, 0xFF, sizeof(frame));
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_NOT_ARMED, "all ones = slave not armed");

    ndm_link_frame_build(frame, 1, 0, 0, 0, NULL, 0);
    frame[NDM_LINK_OFF_VERSION] = 0x20;
    crc = ndm_link_crc32(frame, NDM_LINK_OFF_CRC);
    memcpy(&frame[NDM_LINK_OFF_CRC], &crc, 4);   /* host is little-endian, as the frame */
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_BAD_VERSION, "major version 2 refused");

    ndm_link_frame_build(frame, 1, 0, 0, 0, NULL, 0);
    frame[NDM_LINK_OFF_VERSION] = 0x13;
    crc = ndm_link_crc32(frame, NDM_LINK_OFF_CRC);
    memcpy(&frame[NDM_LINK_OFF_CRC], &crc, 4);
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_OK, "minor version 1.3 accepted");

    ndm_link_frame_build(frame, 1, 0, 0, 0, NULL, 0);
    frame[NDM_LINK_OFF_LEN]     = (uint8_t)((NDM_LINK_MAX_PAYLOAD + 1u) & 0xFFu);
    frame[NDM_LINK_OFF_LEN + 1] = (uint8_t)((NDM_LINK_MAX_PAYLOAD + 1u) >> 8);
    crc = ndm_link_crc32(frame, NDM_LINK_OFF_CRC);
    memcpy(&frame[NDM_LINK_OFF_CRC], &crc, 4);
    CHECK_EQ(ndm_link_frame_check(frame, &info), NDM_LINK_FRAME_BAD_LEN, "LEN one past the payload refused");

    /* --- 3. messages ---------------------------------------------------- */
    {
        ndm_link_payload p;
        ndm_link_msg m;
        uint8_t big[NDM_LINK_MSG_MAX_DATA + 1];
        uint16_t off = 0;
        int count = 0;

        memset(big, 0x5A, sizeof(big));
        ndm_link_payload_clear(&p);
        CHECK(!ndm_link_msg_put(&p, 0x42, 0, big, NDM_LINK_MSG_MAX_DATA + 1), "one byte over the message maximum refused");
        CHECK(ndm_link_msg_put(&p, 0x42, 0, big, NDM_LINK_MSG_MAX_DATA), "the message maximum fits");
        CHECK_EQ(p.len, NDM_LINK_MAX_PAYLOAD, "one full message fills the payload");
        CHECK(!ndm_link_msg_put(&p, 0x02, 0, NULL, 0), "no room for even an empty message");

        ndm_link_payload_clear(&p);
        while (ndm_link_msg_put(&p, NDM_LINK_MSG_PING, (uint8_t)count, "1234", 4))
        {
            count++;
        }
        CHECK_EQ(count, NDM_LINK_MAX_PAYLOAD / 8, "8-byte PINGs fill the payload exactly");
        count = 0;
        while (ndm_link_msg_next(p.buf, p.len, &off, &m))
        {
            if (m.type != NDM_LINK_MSG_PING || m.tag != count || m.len != 4)
            {
                break;
            }
            count++;
        }
        CHECK_EQ(count, NDM_LINK_MAX_PAYLOAD / 8, "all walked back with type, tag and length");

        ndm_link_payload_clear(&p);
        ndm_link_msg_put(&p, NDM_LINK_MSG_PING, 1, "1234", 4);
        p.buf[2] = 200;   /* LEN now runs past the payload */
        off = 0;
        CHECK(!ndm_link_msg_next(p.buf, p.len, &off, &m), "malformed length stops the walk");
    }

    /* --- 4. delivery ---------------------------------------------------- */
    {
        static endpoint rp;
        static endpoint esp;
        const uint32_t total = 2000;
        uint32_t used;

        /* Clean link first: how many exchanges does it take? */
        ep_init(&rp, 0x11);
        ep_init(&esp, 0x22);
        used = run(&rp, &esp, total, 100000, 0);
        CHECK_EQ(rp.delivered, total, "clean link: RP2350 got every ESP frame");
        CHECK_EQ(esp.delivered, total, "clean link: ESP got every RP2350 frame");
        CHECK_EQ(rp.order_errors + esp.order_errors, 0, "clean link: in order, no repeats");
        CHECK(used <= total + 8, "clean link: about one exchange per frame (window 2 keeps it full)");
        CHECK_EQ(rp.arq.stats.tx_retx + esp.arq.stats.tx_retx, 0, "clean link: no retransmission");

        /* Noisy link: ~1 frame in 7 corrupted in each direction. */
        ep_init(&rp, 0x33);
        ep_init(&esp, 0x44);
        used = run(&rp, &esp, total, 100000, 7);
        CHECK_EQ(rp.delivered, total, "noisy link: RP2350 got every ESP frame");
        CHECK_EQ(esp.delivered, total, "noisy link: ESP got every RP2350 frame");
        CHECK_EQ(rp.order_errors + esp.order_errors, 0, "noisy link: still in order, exactly once");
        CHECK(rp.arq.stats.rx_bad > 0 && esp.arq.stats.rx_bad > 0, "noisy link: corruption was really injected");
        CHECK(rp.arq.stats.tx_retx > 0, "noisy link: go-back retransmission was exercised");
        printf("  noisy link: %u exchanges for %u frames each way, %u + %u bad frames\n",
               (unsigned)used, (unsigned)total,
               (unsigned)rp.arq.stats.rx_bad, (unsigned)esp.arq.stats.rx_bad);

        /* Reboot in the middle: the ESP restarts with a new session. */
        ep_init(&rp, 0x55);
        ep_init(&esp, 0x66);
        run(&rp, &esp, total, 700, 7);
        CHECK(rp.delivered > 0 && rp.delivered < total, "reboot test: stream was mid-way");
        ep_init(&esp, 0x67);
        rp.delivered = 0;
        rp.order_errors = 0;
        run(&rp, &esp, total, 100000, 7);
        CHECK(rp.arq.stats.peer_resets >= 2, "reboot test: RP2350 saw the ESP's new session");
        CHECK_EQ(rp.next_expected, total, "reboot test: RP2350 got the restarted stream to the end");
        CHECK_EQ(esp.next_expected, total, "reboot test: ESP got the RP2350's restarted stream");
        CHECK_EQ(rp.order_errors + esp.order_errors, 0, "reboot test: nothing from before the reboot leaked in");
    }

    TD_DONE();
}
