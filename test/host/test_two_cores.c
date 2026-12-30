/**************************************************************************
** HOST TEST - the bus side and the disc side at the same time            **
**                                                                        **
** On the board core 1 answers the ND-100 bus and core 0 does the          **
** controllers' work (nd_busloop.c); between them is nd_dev_lock.c. The     **
** other tests call both sides from one thread, so nothing ever happens in  **
** the middle of anything. Here each side is a real thread: the real        **
** registry, lock and controllers, with two floppies, SMD, Winchester,      **
** two HDLC, eight terminals and the printer all at work, over and over.     **
** Every word and character is checked.                                     **
**                                                                        **
** Built with -fsanitize=thread (Linux) it also finds data that both sides  **
** use without the lock: docs/TESTING.md.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

#include "hardware/sync.h"
#include "td_test.h"
#include "nd_devices.h"
#include "nd_dev_lock.h"
#include "nd_memcard_psram.h"
#include "nd_ndmem.h"
#include "nd_terminal_backend.h"
#include "nd_hdlc_backend.h"
#include "nd_hdlc.h"
#include "ndm_config.h"
#include "ndm_scsi_host.h"
#include "fixture_floppy_head.h"

void host_config_set(const ndm_config *c);
extern bool host_storage_all_units;

#define TERMS       8u
#define FRAMES      3u
#define FRAME_BYTES 101u
#define HDLC_MEM(k) (014000u + (k) * 02000u)

_Thread_local unsigned g_shim_core = 0u;        /* shim/pico/platform.h */

static bool g_stop;                             /* atomic access only */

/* 1..127, round and round: a terminal ignores the character 0 (nd_terminal.c). */
static uint8_t char_after(uint8_t c)
{
    return (uint8_t)((c == 0177u) ? 1u : c + 1u);
}

/* ---- core 0 ------------------------------------------------------------- */
static uint8_t  g_next[TERMS];                  /* the character that has to come */
static unsigned g_chars, g_chars_wrong;
static bool     g_typing;                       /* atomic: characters come in */
static uint8_t  g_typed[TERMS];

static void wire(void)
{
    uint8_t ch;

    for (ch = 0u; ch < 2u; ch++)
    {
        uint16_t       len  = 0u;
        const uint8_t *f    = nd_hdlc_backend_tx_peek(ch, &len);
        uint8_t       *slot = nd_hdlc_backend_rx_slot((uint8_t)(1u - ch));

        if (f == NULL || slot == NULL)
            continue;
        memcpy(slot, f, len);
        nd_hdlc_backend_rx_put((uint8_t)(1u - ch), len, false);
        nd_hdlc_backend_tx_done(ch);
    }
}

/* Turns of each side, atomic. A command goes on by hand-overs: the disc side does
 * a piece, the bus side moves its words, the disc side goes on. On a busy PC the
 * two threads may never run at the same moment; each then spins through its whole
 * time slice, millions of turns, and there is one hand-over a slice. So neither
 * turns nor seconds tell a hang from a busy PC - hand-overs do. */
static unsigned g_disc_turns, g_bus_turns;

/* The other side has stood still for this many of our turns: let it run. */
#define ALONE 2000u

static void give_way(unsigned *alone, unsigned *seen, const unsigned *other)
{
    const unsigned now = __atomic_load_n(other, __ATOMIC_ACQUIRE);

    if (now != *seen)
    {
        *seen  = now;
        *alone = 0u;
    }
    else if (++*alone >= ALONE)
    {
        struct timespec none = { 0, 1 };

        *alone = 0u;
        nanosleep(&none, NULL);
    }
}

static void *disc_side(void *arg)
{
    unsigned alone = 0u, seen = 0u;

    (void)arg;
    g_shim_core = 0u;
    while (!__atomic_load_n(&g_stop, __ATOMIC_ACQUIRE))
    {
        uint8_t t, buf[16];

        (void)nd_devices_tick_step();
        __atomic_fetch_add(&g_disc_turns, 1u, __ATOMIC_RELEASE);
        give_way(&alone, &seen, &g_bus_turns);
        wire();
        for (t = 0u; t < TERMS; t++)
        {
            uint16_t n = nd_terminal_backend_tx_get(t, buf, sizeof buf), i;

            if (__atomic_load_n(&g_typing, __ATOMIC_ACQUIRE) &&
                nd_terminal_backend_rx_push(t, g_typed[t]))
                g_typed[t] = char_after(g_typed[t]);

            for (i = 0u; i < n; i++, g_chars++)
            {
                if ((buf[i] & 0177u) != g_next[t])
                    g_chars_wrong++;
                g_next[t] = char_after((uint8_t)(buf[i] & 0177u));
            }
        }
    }
    return NULL;
}

/* ---- core 1: the CPU's cycles and the DMA words -------------------------- */
/* A hand-over: the disc side has had time for all its controllers and queues
 * since the last one. A command that has not ended after this many hangs. The time is
 * only there so that a hang on a busy PC does not take hours: with more threads
 * than the PC has processors a round took over a minute and was still moving
 * (each byte an HDLC card receives is several hand-overs; measured 2026-12-30). */
#define ALL_ITS_WORK 100u
#define HAND_OVERS   100000u
#define LONGEST_S    240

static unsigned g_hand_overs, g_disc_then;
static time_t   g_began;

static void begin(void)
{
    g_hand_overs = 0u;
    g_disc_then  = __atomic_load_n(&g_disc_turns, __ATOMIC_ACQUIRE);
    g_began      = time(NULL);
}

static bool patient(void)
{
    static unsigned alone, seen;
    const unsigned  now = __atomic_load_n(&g_disc_turns, __ATOMIC_ACQUIRE);

    __atomic_fetch_add(&g_bus_turns, 1u, __ATOMIC_RELEASE);
    give_way(&alone, &seen, &g_disc_turns);
    if (now - g_disc_then >= ALL_ITS_WORK)
    {
        g_disc_then = now;
        g_hand_overs++;
    }
    return g_hand_overs < HAND_OVERS && time(NULL) - g_began < LONGEST_S;
}

static unsigned g_accesses;

static uint16_t rd(uint32_t a)
{
    bus_cycle    c = { 0 };
    bus_response r;

    c.op = BUS_IOX_READ; c.address = a;
    nd_devices_dispatch(&c, &r);
    nd_devices_bus_step();
    g_accesses++;
    return r.rdata;
}

static void wr(uint32_t a, uint16_t v)
{
    bus_cycle    c = { 0 };
    bus_response r;

    c.op = BUS_IOX_WRITE; c.address = a; c.wdata = v;
    nd_devices_dispatch(&c, &r);
    nd_devices_bus_step();
    g_accesses++;
}

/* Interrupt lines low: ask who, as the CPU does. Somebody must answer. */
static unsigned g_idents, g_ident_lost;

static void ident_all(void)
{
    const uint16_t bits = nd_devices_int_bits();
    uint16_t       level;

    for (level = 10u; level <= 13u; level++)
        if (bits & (1u << level))
        {
            bus_cycle    c = { 0 };
            bus_response r;

            c.op = BUS_IDENT; c.level = level;
            nd_devices_dispatch(&c, &r);
            g_idents++;
            if (r.ident_code == 0u)
                g_ident_lost++;
        }
}

/* Characters typed on the terminals: each once and in order. */
static uint8_t  g_read[TERMS];
static unsigned g_in, g_in_wrong;

static void read_typed(void)
{
    unsigned t;

    for (t = 0u; t < TERMS; t++)
    {
        const uint32_t base = nd_devices_term_iox((uint8_t)t);

        wr(base + 3u, 004005u);                 /* 7 bits, active, interrupt */
        wr(base + 7u, 1u);
        if (rd(base + 2u) & 0010u)
        {
            if ((rd(base) & 0177u) != g_read[t])
                g_in_wrong++;
            g_read[t] = char_after(g_read[t]);
            g_in++;
        }
    }
}

static void floppy_go(uint32_t base, uint32_t cb, uint32_t to)
{
    static const uint16_t w[6] = { 007400u, 0u, 0u, 0u, 0100000u, 02000u };
    unsigned i;

    for (i = 0u; i < 6u; i++)
        nd_ndmem_write(cb + i, (i == 3u) ? (uint16_t)to : w[i]);
    wr(base + 5u, 0u); wr(base + 7u, (uint16_t)cb); wr(base + 3u, 000400u);
}

static void smd_go(uint32_t to)
{
    static const uint16_t w[][2] = {
        { 5u, 0u }, { 1u, 0u }, { 1u, 0u }, { 7u, 0u }, { 7u, 02000u }, { 3u, 0u },
        { 5u, 0100000u }, { 3u, 0u }, { 5u, 0u }, { 5u, 0004u }
    };
    unsigned i;

    for (i = 0u; i < sizeof w / sizeof w[0]; i++)
        wr(01540u + w[i][0], (i == 2u) ? (uint16_t)to : w[i][1]);
}

/* The Winchester: two sectors, or a seek home, which ends in the same status. */
#define WD_TO 010000u

static void wd_go(uint16_t control)
{
    (void)rd(0504u);
    wr(0501u, 0u); wr(0501u, WD_TO); wr(0503u, 0u); wr(0507u, 02000u); wr(0505u, control);
}

static uint8_t frame_byte(unsigned card, unsigned round, unsigned f, unsigned i)
{
    return (uint8_t)(card * 0x55u + round * 7u + f * 29u + i * 3u);
}

/* As a driver does: IOX+16 shows a command until the card has carried it out. A
 * device clear (0) does not wait for anything. */
static void hdlc_cmd(unsigned k, uint16_t cmd, uint32_t addr)
{
    /* The controller has taken the last one when the register reads 0. */
    for (begin(); cmd != 0u && patient() && rd(01640u + k * 020u + 016u) != 0u; )
        ;
    wr(01640u + k * 020u + 015u, (uint16_t)addr);
    wr(01640u + k * 020u + 017u, (uint16_t)(cmd << 8));
}

static void hdlc_go(unsigned k, unsigned round)
{
    const uint32_t m = HDLC_MEM(k), io = 01640u + k * 020u;
    unsigned f, i;

    for (i = 0u; i < 02000u; i++)
        nd_ndmem_write(m + i, 0u);
    nd_ndmem_write(m + 5u, 0200u);              /* longest receive block, bytes */
    for (f = 0u; f < FRAMES; f++)
    {
        const uint32_t tx = m + 0100u + 4u * f, rx = m + 0200u + 4u * f, buf = m + 0400u + f * 0100u;

        nd_ndmem_write(tx, 002003u);
        nd_ndmem_write(tx + 1u, FRAME_BYTES);
        nd_ndmem_write(tx + 3u, (uint16_t)buf);
        for (i = 0u; i < FRAME_BYTES; i++)
            nd_ndmem_write(buf + i / 2u, (uint16_t)(nd_ndmem_read(buf + i / 2u) |
                           (frame_byte(k, round, f, i) << ((i & 1u) ? 0 : 8))));
        nd_ndmem_write(rx, 001000u);
        nd_ndmem_write(rx + 3u, (uint16_t)(m + 01000u + f * 0100u));
    }
    nd_ndmem_write(m + 0200u + 4u * FRAMES, 003000u);
    nd_ndmem_write(m + 0200u + 4u * FRAMES + 3u, (uint16_t)(m + 0200u));
    hdlc_cmd(k, 1u, m);
    wr(io + 011u, 000014u);
    hdlc_cmd(k, 2u, m + 0200u);
    wr(io + 013u, 000014u);
}

static bool hdlc_received(unsigned k)
{
    unsigned f;

    for (f = 0u; f < FRAMES; f++)
        if (nd_ndmem_read(HDLC_MEM(k) + 0200u + 4u * f) != 001403u)
            return false;
    return true;
}

static unsigned hdlc_bad(unsigned k, unsigned round)
{
    unsigned f, i, bad = 0u;

    for (f = 0u; f < FRAMES; f++)
        for (i = 0u; i < FRAME_BYTES; i++)
            if ((uint8_t)(nd_ndmem_read(HDLC_MEM(k) + 01000u + f * 0100u + i / 2u) >> ((i & 1u) ? 0 : 8)) !=
                frame_byte(1u - k, round, f, i))
                bad++;
    return bad;
}

/* ---- LOKI's own RAM: 16K words from 040000 -------------------------------- */
#define RAM_START 0040000u
#define SMD_TO    (RAM_START + 012000u)         /* the SMD's words never go on the bus */
#define CPU_AT    (RAM_START + 030000u)         /* and the CPU has these to itself */

/* A word is stored in two goes, as in the PSRAM, so that half a word can be seen.
 * On a PC the time between the two is so short that nobody ever does: now and
 * then the disc side gives way there, and the CPU reads the very word it is at.
 * Without the lock that fails in every run (tried 2026-12-29). */
static uint32_t g_storing;                      /* atomic: the disc side's word */

static uint16_t g_ram_data[ND_MEMCARD_UNIT_WORDS];
static uint8_t  g_ram_check[ND_MEMCARD_UNIT_WORDS];

static uint32_t ram_load(void *ctx, uint32_t i)
{
    (void)ctx;
    return ((uint32_t)g_ram_check[i] << 16) | g_ram_data[i];
}

static void ram_store(void *ctx, uint32_t i, uint32_t w)
{
    (void)ctx;
    g_ram_data[i]  = (uint16_t)w;
    if (g_shim_core == 0u && (i & 037u) == 0u)
    {
        __atomic_store_n(&g_storing, i, __ATOMIC_RELAXED);
        (void)sched_yield();
    }
    g_ram_check[i] = (uint8_t)(w >> 16);
}

const nd_memcard_store *nd_memcard_psram_store(void)
{
    static const nd_memcard_store st = { ram_load, ram_store, NULL, ND_MEMCARD_UNIT_WORDS };
    return &st;
}

static unsigned g_ram_cycles, g_ram_wrong;

/* Memory cycles of the CPU while the disc side stores the SMD's words: its own
 * words come back as written, and a word of the SMD's is whole, old or new. */
static void ram_cycles(void)
{
    static uint16_t n;
    const nd_bus_slave_dev *d = nd_devices_bus_slave_dev();
    const uint32_t a = CPU_AT + (n & 01777u);

    d->mem_write(d->ctx, a, n);
    if (d->mem_read(d->ctx, a) != n)
        g_ram_wrong++;
    if ((d->mem_read(d->ctx, RAM_START + __atomic_load_n(&g_storing, __ATOMIC_RELAXED)) >> 16) != 0u)
        g_ram_wrong++;
    n++;
    g_ram_cycles += 3u;
}

static unsigned ram_block_bad(uint32_t at)
{
    const nd_bus_slave_dev *d = nd_devices_bus_slave_dev();
    unsigned i, bad = 0u;

    for (i = 0u; i < 1024u; i++)
    {
        if (d->mem_read(d->ctx, at + i) != (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]))
            bad++;
        d->mem_write(d->ctx, at + i, 0125252u);
    }
    return bad;
}

static unsigned block_bad(uint32_t at)
{
    unsigned i, bad = 0u;

    for (i = 0u; i < 1024u; i++)
    {
        if (nd_ndmem_read(at + i) != (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]))
            bad++;
        nd_ndmem_write(at + i, 0125252u);       /* the next round has to put it there again */
    }
    return bad;
}

#define SCSI_TO 04000u          /* free ND memory for its two blocks */

/* The bus side while a SCSI command runs: the other work goes on. */
static bool scsi_wait(void)
{
    ident_all();
    ram_cycles();
    return patient();
}

/* @return the words that are wrong, or 1000000 if the command failed */
static unsigned scsi_read_two(void)
{
    static const uint8_t cdb[6] = { 8, 0, 0, 0, 2, 0 };
    static const ndm_scsi_host h = { 0144300u, 0170u, rd, wr, nd_ndmem_write, scsi_wait };
    uint32_t left;

    begin();
    if (ndm_scsi_command(&h, 0u, cdb, 6u, SCSI_TO, 2048u, &left) != 0 || left != 0u)
        return 1000000u;
    return block_bad(SCSI_TO);
}

/* Where the last command stopped, for the message when one fails. */
static void scsi_where(unsigned round, const char *what, unsigned bad)
{
    unsigned steps, phase, interrupt;
    uint16_t card;

    ndm_scsi_command_steps(&steps, &phase, &interrupt, &card);
    printf("  round %u: %s %u, step %u, phase %u, chip %02x, card %06o, %u hand-overs\n", round, what, bad,
           steps, phase, interrupt, card, g_hand_overs);
}

/* Blocks 4 to 7 of the disc, which nobody else reads: write two, read them back. */
static unsigned scsi_write_two(unsigned round)
{
    static const ndm_scsi_host h = { 0144300u, 0170u, rd, wr, nd_ndmem_write, scsi_wait };
    const uint8_t at = (uint8_t)(4u + 2u * (round & 1u));
    const uint8_t put[6] = { 10, 0, 0, at, 2, 0 }, get[6] = { 8, 0, 0, at, 2, 0 };
    uint32_t left;
    unsigned i, bad = 0u;

    for (i = 0u; i < 1024u; i++)
        nd_ndmem_write(SCSI_TO + i, (uint16_t)(i * 40503u + round));
    begin();
    if (ndm_scsi_command(&h, 0u, put, 6u, SCSI_TO, 2048u, &left) != 0 || left != 0u)
        return 1000000u;
    for (i = 0u; i < 1024u; i++)
        nd_ndmem_write(SCSI_TO + i, 0125252u);
    begin();
    if (ndm_scsi_command(&h, 0u, get, 6u, SCSI_TO, 2048u, &left) != 0 || left != 0u)
        return 2000000u;
    for (i = 0u; i < 1024u; i++)
        if (nd_ndmem_read(SCSI_TO + i) != (uint16_t)(i * 40503u + round))
            bad++;
    return bad;
}

static int tape_do(uint8_t op, uint8_t b1, uint8_t blocks, uint32_t bytes, uint32_t *left)
{
    static const ndm_scsi_host h = { 0144300u, 0170u, rd, wr, nd_ndmem_write, scsi_wait };
    const uint8_t cdb[6] = { op, b1, 0, 0, blocks, 0 };

    begin();
    return ndm_scsi_command(&h, 4u, cdb, 6u, SCSI_TO, bytes, left);
}

/* Three blocks and a filemark on the tape, rewind, and read them back. Now and
 * then somebody at the console puts in another cartridge first.
 * @return the words that are wrong, or 1000000 x the step that failed */
static unsigned tape_round(unsigned round)
{
    uint32_t left;
    unsigned i, bad = 0u;

    if (round % 5u == 0u)
    {
        nd_devices_scsi_image(0u, 4u, "/scsi/T.TAP");
        if (tape_do(0u, 0u, 0u, 0u, &left) != 2)            /* told once */
            return 1000000u;
    }
    if (tape_do(1u, 0u, 0u, 0u, &left) != 0)
        return 2000000u;
    for (i = 0u; i < 768u; i++)
        nd_ndmem_write(SCSI_TO + i, (uint16_t)(i * 40503u + round * 3u));
    if (tape_do(10u, 1u, 3u, 1536u, &left) != 0 || left != 0u)
        return 3000000u;
    if (tape_do(16u, 0u, 1u, 0u, &left) != 0 || tape_do(1u, 0u, 0u, 0u, &left) != 0)
        return 4000000u;
    for (i = 0u; i < 1024u; i++)
        nd_ndmem_write(SCSI_TO + i, 0125252u);
    /* Four asked for: the filemark stops it after three. */
    if (tape_do(8u, 1u, 4u, 2048u, &left) != 2 || left != 512u)
        return 5000000u;
    for (i = 0u; i < 768u; i++)
        if (nd_ndmem_read(SCSI_TO + i) != (uint16_t)(i * 40503u + round * 3u))
            bad++;
    return bad;
}

int main(void)
{
    const char *secs = getenv("NDM_TWO_CORES_S");
    const time_t end = time(NULL) + (secs ? atoi(secs) : 2);
    ndm_config   cfg;
    pthread_t    other;
    uint8_t      ch[TERMS];
    unsigned     t, rounds = 0u, sent = 0u, bad_disc = 0u, bad_hdlc = 0u, bad_status = 0u, late = 0u;
    unsigned     bad_scsi = 0u;

    printf("=== the bus side and the disc side at the same time ===\n");
    ndm_config_defaults(&cfg);
    for (t = 5u; t <= TERMS; t++)
        CHECK(ndm_config_add_device(&cfg, NDM_KIND_TERMINAL, (uint8_t)t) == NULL, "terminal added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_FLOPPY, 1u) == NULL, "second floppy added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_WINCHESTER, 0u) == NULL, "winchester added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_HDLC, 1u) == NULL &&
          ndm_config_add_device(&cfg, NDM_KIND_HDLC, 2u) == NULL, "two HDLC added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_SCSI, 0u) == NULL &&
          ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, 0u, "/scsi/A.IMG") == NULL &&
          ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, 4u, "/scsi/T.TAP") == NULL, "SCSI disc and tape added");
    CHECK(ndm_config_set_memory(&cfg, true, RAM_START, ND_MEMCARD_UNIT_WORDS) == NULL, "own RAM set");
    memset(ch, 1, sizeof ch);
    memset(g_next, 1, sizeof g_next);
    memset(g_typed, 1, sizeof g_typed);
    memset(g_read, 1, sizeof g_read);
    host_config_set(&cfg);
    host_storage_all_units = true;
    nd_devices_init();
    CHECK(nd_devices_can_build(&cfg) == NULL, "room for all of them");
    nd_hdlc_backend_set_carrier(0u, true);
    nd_hdlc_backend_set_carrier(1u, true);
    for (t = 0u; t < 20u; t++)
        nd_devices_tick();                      /* the SMD looks at its packs */
    (void)block_bad(02000u); (void)block_bad(06000u); (void)ram_block_bad(SMD_TO);
    (void)block_bad(WD_TO);
    CHECK(nd_devices_bus_slave_dev()->mem_claims != NULL, "own RAM is there");
    wr(0100115u, 4u);                           /* ECCR: report every wrong bit */

    CHECK(pthread_create(&other, NULL, disc_side, NULL) == 0, "the disc side runs");
    g_shim_core = 1u;
    __atomic_store_n(&g_typing, true, __ATOMIC_RELEASE);
    do
    {
        unsigned guard;

        /* Commands called off in the middle: a device clear at any point. What
         * comes after must be right all the same. */
        hdlc_go(0u, rounds); hdlc_go(1u, rounds);
        smd_go(SMD_TO);
        wd_go((rounds & 1u) ? 0034005u : 0000005u);
        for (guard = 0u; guard < (rounds * 37u) % 400u; guard++)
        {
            (void)rd(01544u);
            (void)rd(0504u);
            ram_cycles();
        }
        wr(01545u, 0000020u);
        wr(0505u, 0000020u);
        hdlc_cmd(0u, 0u, 0u);
        hdlc_cmd(1u, 0u, 0u);
        bool     done = false;

        hdlc_go(0u, rounds); hdlc_go(1u, rounds);
        hdlc_cmd(0u, 4u, HDLC_MEM(0u) + 0100u);
        hdlc_cmd(1u, 4u, HDLC_MEM(1u) + 0100u);
        floppy_go(01560u, 0072u, 02000u);
        floppy_go(01570u, 0120u, 06000u);
        smd_go(SMD_TO);
        wd_go(0000005u);
        {
            const unsigned bad = scsi_read_two();

            if (bad != 0u)
                scsi_where(rounds, "SCSI read", bad);
            bad_scsi += bad;
        }
        {
            const unsigned bad = scsi_write_two(rounds);

            if (bad != 0u)
                scsi_where(rounds, "SCSI write", bad);
            bad_scsi += bad;
        }
        {
            const unsigned bad = tape_round(rounds);

            if (bad != 0u)
                scsi_where(rounds, "tape", bad);
            bad_scsi += bad;
        }
        for (begin(); patient() && !done; )
        {
            const uint16_t a = rd(01562u), b = rd(01572u), c = rd(01544u),
                           d = rd(0504u);

            if ((a & 0140000u) != 0140000u || (b & 0140000u) != 0140000u)
                bad_status++;
            read_typed();
            ident_all();
            ram_cycles();
            for (t = 0u; t < TERMS; t++)
            {
                const uint32_t base = nd_devices_term_iox((uint8_t)t);

                if (rd(base + 6u) & 0010u)      /* ready for transfer */
                {
                    wr(base + 5u, ch[t]);
                    ch[t] = char_after(ch[t]);
                    sent++;
                }
            }
            done = a == 0140010u && b == 0140010u && (c & 0034u) == 0010u && (d & 0077774u) == 0070010u &&
                   hdlc_received(0u) && hdlc_received(1u);
        }
        if (!done)
        {
            late++;
            printf("  round %u: %06o %06o %06o %06o hdlc %d %d\n", rounds, rd(01562u), rd(01572u), rd(01544u), rd(0504u),
                   hdlc_received(0u), hdlc_received(1u));
        }
        bad_disc += block_bad(02000u) + block_bad(06000u) + ram_block_bad(SMD_TO) + block_bad(WD_TO);
        bad_hdlc += hdlc_bad(0u, rounds) + hdlc_bad(1u, rounds);
        rounds++;
        /* A busy PC gives one of the threads little time: not done before there
         * were enough rounds, or the pass would say nothing. */
    } while ((time(NULL) < end || (rounds < 40u && time(NULL) < end + LONGEST_S)) && late == 0u);

    for (t = 0u; t < 1000u && late == 0u; t++)
    {
        struct timespec ms = { 0, 1000000 };
        nanosleep(&ms, NULL);                   /* the last characters come out */
        if (t > 50u)
            break;
    }
    __atomic_store_n(&g_stop, true, __ATOMIC_RELEASE);
    pthread_join(other, NULL);

    CHECK_EQ(late, 0u, "every command ends");
    CHECK_EQ(bad_disc, 0u, "every disc word right");
    CHECK_EQ(bad_scsi, 0u, "every SCSI command ends well, every word right");
    CHECK_EQ(g_ram_wrong, 0u, "every word of the own RAM right and whole");
    CHECK_EQ(bad_hdlc, 0u, "every HDLC byte right");
    CHECK_EQ(bad_status, 0u, "every status word whole");
    CHECK_EQ(g_chars, sent, "every character came out");
    CHECK_EQ(g_chars_wrong, 0u, "in order");
    CHECK(g_in > 100u, "characters came in");
    CHECK_EQ(g_in_wrong, 0u, "each once, in order");
    CHECK(g_idents > 100u, "interrupts came");
    CHECK_EQ(g_ident_lost, 0u, "somebody answers every one");
    CHECK_EQ(nd_dev_lock_depth(), 0u, "the lock is free");
    for (t = 0u; t < 2u; t++)
        CHECK_EQ(nd_devices_hdlc((uint8_t)t)->cmd_queue_overflow, 0u, "no HDLC command dropped");
    CHECK(rounds >= 40u || late != 0u, "at least 40 rounds");
    printf("  %u rounds, %u register accesses, %u characters out, %u in, %u IDENT, %u memory cycles\n", rounds,
           g_accesses, sent, g_in, g_idents, g_ram_cycles);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    printf("TB_RESULT: %s\n", (g_failures == 0) ? "PASS" : "FAIL");
    return (g_failures == 0) ? 0 : 1;
}
