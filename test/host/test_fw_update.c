/**************************************************************************
** HOST TEST - new ESP32 firmware over the link (src/link/ndm_fw_update.c)**
** Both ends over the real frame layer; the ESP end inside its real       **
** message layer (ndm_esp_link), the flash is an array.                   **
**                                                                        **
**  1. a program of an odd size arrives byte for byte; restart only after **
**     the RP2350 has acknowledged the result                             **
**  2. the same with one frame in five damaged, each way                  **
**  3. refused: too large, flash does not open, flash write fails, the    **
**     ESP's own check fails, wrong CRC                                   **
**  4. cancelled half way; a new update afterwards works                  **
**  5. the RP2350 restarts half way: the ESP drops the half program       **
**  6. the ESP restarts half way: the sender ends as "link lost"          **
**  7. bytes nobody asked for, and a stale tag                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_esp_link.h"
#include "ndm_fw_update.h"

#define IMG_SIZE 100003u        /* not a multiple of anything here */
#define SLOT     120000u

static uint8_t g_img[SLOT + 16u];

/* ---- the ESP's flash ---- */
static struct
{
    uint8_t  slot[SLOT];
    uint32_t n;
    int      begins, finishes, aborts;
    bool     open, bad_begin, bad_finish;
    uint32_t fail_at;           /* write fails once n reaches this; 0 = never */
} F;

static bool f_begin(void *c, uint32_t size) { (void)c; (void)size; F.begins++; F.n = 0u; F.open = !F.bad_begin; return F.open; }
static bool f_write(void *c, const uint8_t *d, uint16_t n)
{
    (void)c;
    if (!F.open || F.n + n > SLOT || (F.fail_at != 0u && F.n >= F.fail_at)) return false;
    memcpy(&F.slot[F.n], d, n);
    F.n += n;
    return true;
}
static bool f_finish(void *c) { (void)c; F.finishes++; F.open = false; return !F.bad_finish; }
static void f_abort(void *c) { (void)c; F.aborts++; F.open = false; }
static const ndm_fw_ops g_ops = { f_begin, f_write, f_finish, f_abort };

/* ---- both ends ---- */
static ndm_link_arq     g_arq;
static ndm_fw_tx        g_tx;
static ndm_link_payload g_out;
static bool             g_hello_due;
static ndm_esp_link     g_el;
static ndm_fw_rx        g_rx;
static unsigned         g_damage;       /* 1 in this many frames; 0 = none */
static bool             g_early_restart;
static uint8_t          g_buf[NDM_FW_CHUNK];

static void rp_boot(uint8_t session)
{
    ndm_link_arq_init(&g_arq, session);
    ndm_fw_tx_init(&g_tx);
    ndm_link_payload_clear(&g_out);
    g_hello_due = true;
}

static void esp_boot(uint8_t session)
{
    ndm_el_init(&g_el, session, "esp", NULL);
    ndm_fw_rx_init(&g_rx, &g_ops, NULL, SLOT);
    ndm_el_set_fw(&g_el, &g_rx);
}

static void damage(uint8_t *f)
{
    if (g_damage != 0u && (unsigned)rand() % g_damage == 0u)
        f[(unsigned)rand() % NDM_LINK_FRAME_SIZE] ^= 0x10u;
}

static void exchange(void)
{
    static uint8_t a[NDM_LINK_FRAME_SIZE], b[NDM_LINK_FRAME_SIZE];
    const uint8_t *pl;
    uint16_t len, off = 0u;
    ndm_link_msg m;
    unsigned r;
    uint32_t o, n;

    if (ndm_fw_tx_needs(&g_tx, &o, &n))         /* the console task's part */
    {
        memset(g_buf, 0xEE, sizeof(g_buf));     /* reuse must not harm what was sent */
        memcpy(g_buf, &g_img[o], n);
        CHECK(ndm_fw_tx_supply(&g_tx, o, g_buf, n), "supply taken");
    }
    if (ndm_link_arq_can_queue(&g_arq))
    {
        if (g_hello_due)
        {
            uint8_t h[6] = { NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION), 0u, NDM_LINK_ROLE_RP2350, 0u, 0u, 0u };
            g_hello_due = !ndm_link_msg_put(&g_out, NDM_LINK_MSG_HELLO, 0u, h, sizeof(h));
        }
        ndm_fw_tx_fill(&g_tx, &g_out);
        if (g_out.len > 0u && ndm_link_arq_queue(&g_arq, g_out.buf, g_out.len))
            ndm_link_payload_clear(&g_out);
    }
    ndm_link_arq_prepare(&g_arq, a);
    ndm_el_prepare(&g_el, b);
    damage(a);
    damage(b);
    ndm_el_receive(&g_el, a);
    r = ndm_link_arq_receive(&g_arq, b, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
    {
        ndm_fw_tx_peer_reset(&g_tx);
        ndm_link_payload_clear(&g_out);
        g_hello_due = true;
    }
    if (r & NDM_LINK_RX_DATA)
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_fw_tx_handle(&g_tx, &m);
    if (ndm_el_fw_restart_ready(&g_el) && g_tx.state == NDM_FW_TX_RUNNING)
        g_early_restart = true;                 /* the result would have been lost */
}

static void pump(int n) { while (n-- > 0) exchange(); }
static void run(void) { int n = 20000; while (n-- > 0 && g_tx.state == NDM_FW_TX_RUNNING) exchange(); pump(20); }

static void fresh(void)
{
    static uint8_t s = 1u;
    memset(&F, 0, sizeof(F));
    g_damage = 0u;
    g_early_restart = false;
    rp_boot(s++);
    esp_boot(s++);
    pump(8);
    CHECK(g_el.up, "link up");
}

static void refused(uint32_t size, uint32_t crc, uint8_t want, const char *what)
{
    CHECK(ndm_fw_tx_begin(&g_tx, size, crc), "started");
    run();
    CHECK(g_tx.state == NDM_FW_TX_ENDED, what);
    CHECK_EQ(g_tx.status, want, what);
    CHECK(!ndm_el_fw_restart_ready(&g_el), "no restart");
    CHECK(!F.open, "slot closed");
}

int main(void)
{
    uint32_t i, crc;

    srand(4711);
    for (i = 0u; i < sizeof(g_img); i++) g_img[i] = (uint8_t)(rand() >> 3);
    crc = ndm_link_crc32(g_img, IMG_SIZE);
    CHECK_EQ(ndm_link_crc32_add(ndm_link_crc32_add(0u, g_img, 1000u), &g_img[1000], IMG_SIZE - 1000u), crc,
             "CRC in pieces is the same CRC");

    printf("1. a whole program\n");
    fresh();
    CHECK(!ndm_fw_tx_begin(&g_tx, 0u, 0u), "size 0 refused here");
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
    CHECK(!ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "only one at a time");
    run();
    CHECK(g_tx.state == NDM_FW_TX_ENDED && g_tx.status == NDM_FW_OK, "ended ok");
    CHECK(F.n == IMG_SIZE && memcmp(F.slot, g_img, IMG_SIZE) == 0, "byte for byte");
    CHECK_EQ(F.finishes, 1, "checked once");
    CHECK(ndm_el_fw_restart_ready(&g_el), "the ESP may restart");
    CHECK(!g_early_restart, "but not before the sender knew");
    CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");

    printf("2. damaged frames\n");
    fresh();
    g_damage = 5u;
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
    run();
    CHECK(g_el.frames_bad > 10u, "frames were damaged");
    CHECK(g_tx.state == NDM_FW_TX_ENDED && g_tx.status == NDM_FW_OK, "ended ok");
    CHECK(F.n == IMG_SIZE && memcmp(F.slot, g_img, IMG_SIZE) == 0, "byte for byte");
    CHECK(!g_early_restart, "no early restart");

    printf("3. refusals\n");
    fresh();
    refused(SLOT + 1u, 0u, NDM_FW_BAD_SIZE, "too large");
    CHECK_EQ(F.begins, 0, "flash not touched");
    F.bad_begin = true;  refused(IMG_SIZE, crc, NDM_FW_FLASH, "flash does not open");  F.bad_begin = false;
    F.fail_at = 50000u;  refused(IMG_SIZE, crc, NDM_FW_FLASH, "write fails");          F.fail_at = 0u;
    refused(IMG_SIZE, crc ^ 1u, NDM_FW_BAD_CRC, "wrong CRC");
    CHECK_EQ(F.finishes, 0, "never made the next program");
    F.bad_finish = true; refused(IMG_SIZE, crc, NDM_FW_BAD_IMAGE, "own check fails");  F.bad_finish = false;

    printf("4. cancelled, then again\n");
    fresh();
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
    pump(60);
    CHECK(F.open && F.n > 0u, "half way");
    ndm_fw_tx_cancel(&g_tx);
    pump(20);
    CHECK(g_tx.status == NDM_FW_CANCELLED && !F.open && F.aborts == 1, "dropped at the ESP");
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started again");
    run();
    CHECK(g_tx.status == NDM_FW_OK && memcmp(F.slot, g_img, IMG_SIZE) == 0, "works");

    printf("5. the RP2350 restarts\n");
    fresh();
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
    pump(60);
    rp_boot(200u);
    pump(20);
    CHECK(!F.open && F.aborts == 1, "half program dropped");
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started again");
    run();
    CHECK(g_tx.status == NDM_FW_OK, "works");

    printf("6. the ESP restarts\n");
    fresh();
    CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
    pump(60);
    esp_boot(201u);
    pump(20);
    CHECK(g_tx.state == NDM_FW_TX_ENDED && g_tx.status == NDM_FW_LINK_LOST, "link lost");
    CHECK(!ndm_el_fw_restart_ready(&g_el), "no restart");

    printf("7. bytes nobody asked for\n");
    fresh();
    {
        uint8_t d[8] = { 0u, 0u, 1u, 0u, 9u, 9u, 9u, 9u };   /* offset 65536 */
        ndm_link_msg m = { NDM_LINK_MSG_FW_DATA, 0u, sizeof(d), d };
        int aborts;

        CHECK(ndm_fw_tx_begin(&g_tx, IMG_SIZE, crc), "started");
        pump(30);
        aborts = F.aborts;
        m.tag = (uint8_t)(g_rx.tag + 1u);
        CHECK(ndm_fw_rx_handle(&g_rx, &m) && F.open && F.aborts == aborts, "another update's bytes ignored");
        m.tag = g_rx.tag;
        CHECK(ndm_fw_rx_handle(&g_rx, &m) && !F.open, "wrong offset ends it");
        run();
        CHECK_EQ(g_tx.status, NDM_FW_SEQUENCE, "the sender is told");
    }

    TD_DONE();
}
