/**************************************************************************
** HOST TEST - the firmware's devices behind the PIO bus engine          **
**                                                                       **
** The same scripted CPU scenarios as NDDeviceCore's test_bus_script.c,  **
** but run ONE LEVEL UP, through the code that ships on the Pico:         **
**                                                                       **
**   scripted CPU (IOX / IDENT cycles) and memory, on the bus and board   **
**   model of test_pio_bus.c (included below, picosecond timing)          **
**   -> the eight PIO programs as pioasm assembled them (pio_sim.c)       **
**   -> the real driver src/bus/nd_bus_pio.c, its IDENT gate              **
**   -> the real device registry src/bus/nd_devices.c, FAT build, device  **
**      DMA routed to the bus pins (NDM_DMA_VIA_PINS + NDM_BUS_PIO), as   **
**      the card firmware is built                                        **
**   -> the NDDeviceCore cores (lib/NDDeviceCore, as pinned in LOKI)      **
**   -> a RAM floppy image holding the head of the real bootable          **
**      diskette (host_storage_stub.c)                                    **
**                                                                       **
** Each bus-loop pass is the firmware's (nd_busloop.c): poll the driver   **
** with the registry, one tick step, hand every level to the driver.      **
**                                                                       **
** Scripts:                                                              **
**   1. every IOX port of every registered device: read the even ones,   **
**      write 0 to the odd ones (address parity is the bus direction);   **
**      each answered inside the 8 us bus timer, documented status words **
**   2. IDENT on levels 10-13 with nothing pending: always passed on     **
**   3. interrupt + IDENT: lineprinter on level 10, floppy on level 11   **
**   4. `1560&` autoload of the real diskette by the microcode's loader  **
**      steps (ETLO1 / INCH / DVACT 004005, nd-120-delilah-K.uc), then   **
**      the booted program's first command: 1024 words by DMA into the   **
**      machine's memory, every word a real bus-master cycle             **
** After every script: no rule of the timing model broken, nothing of    **
** ours left on the bus, the driver never had to recover.                **
**                                                                       **
** NOT here, and why: the firmware registers no tape 400 reader, so the  **
** `400$` load has no LOKI path to run; the SMD has no media in a host   **
** build, so it gets the port sweep and IDENT only.                      **
***************************************************************************/
#define TEST_PIO_BUS_NO_MAIN 1
#include "test_pio_bus.c"

#include "nd_devices.h"
#include "nd_dev_lock.h"
#include "nd_terminal_backend.h"
#include "ndm_config.h"
#include "nd_master_clear.h"
#include "ndm_media.h"
#include "nd_dma.h"
#include "nd_memcard.h"
#include "nd_memcard_psram.h"
#include "nd_hdlc_backend.h"
#include "fixture_floppy_head.h"

/* host_storage_stub.c */
void host_storage_set_latency(int polls);
bool host_storage_busy(void);
extern void (*host_storage_info_hook)(uint8_t ctrl);
extern void (*host_storage_done_hook)(uint8_t ctrl);

/* A long piece of disc work in the bus task, when a test asks for one. */
static bool     g_slow_armed;
static unsigned g_slow_cycles;
static int      g_slow_count;

static void slow_piece(void)
{
    if (!g_slow_armed)
        return;
    g_slow_armed = false;                      /* once */
    g_slow_count++;
    slow_work(g_slow_cycles);
}

/* ---- the firmware's bus-loop pass ------------------------------------- */
static void firmware_pass(void)
{
    nd_bus_pio_poll(nd_devices_bus_slave_dev());

    /* master clear, as nd_busloop.c */
    if (nd_bus_pio_take_master_clear())
    {
        nd_devices_after_clear();       /* the devices: in the interrupt */
        nd_mcl_post();
    }
    if (nd_bus_pio_master_clear_held())
        return;

    slow_piece();
    (void)nd_devices_tick_step();       /* one piece, as nd_busloop.c */
}

static uint16_t g_mem[TEST_RAM_WORDS];

static void machine_reset(void)
{
    memset(g_mem, 0, sizeof g_mem);
    g_ram = g_mem;
    g_pass_hook = firmware_pass;
    g_poll_period = 30u;
    world_reset(CORNER_TYP, 7u, 2u, 1u, 0);
}

/* One IOX cycle through the whole stack. */
static bool iox_read(uint32_t addr, uint16_t *out)
{
    bool ok = cpu_cycle(CPU_IOX_READ, addr, 0u, false);
    *out = W.cpu_got;
    return ok;
}

static bool iox_write(uint32_t addr, uint16_t data)
{
    return cpu_cycle(CPU_IOX_WRITE, addr, data, false);
}

/* IDENT on `level`. other_answers: a card behind us that answers if we pass.
 * Returns the code the CPU got; *ours = LOKI drove BDRY. */
static uint16_t ident(uint16_t level, bool *ours, bool *ok)
{
    *ok   = cpu_cycle(CPU_IDENT, k_level_code[level - 10u], 0u, true);
    *ours = (W.loki_bdry_falls > 0);
    return W.cpu_got;
}

static void expect_clean(const char *when)
{
    char msg[320];

    run_cycles(6u * g_poll_period + 100u);
    snprintf(msg, sizeof msg, "%s: no timing rule broken (%s)", when,
             W.violations ? W.first_violation : "none");
    CHECK(W.violations == 0, msg);
    snprintf(msg, sizeof msg, "%s: simulator did not stop (%s)", when, S.error ? S.error : "ok");
    CHECK(S.error == NULL, msg);
    snprintf(msg, sizeof msg, "%s: the driver never had to recover", when);
    CHECK(no_recovery(), msg);
}

/* ---- 1. every IOX port ------------------------------------------------- */
typedef struct { const char *name; uint32_t first, last; } port_range;

static const port_range k_ports[] = {
    { "lineprinter", 00430u, 00433u },
    { "terminal",    00300u, 00307u },
    { "floppy",      01560u, 01567u },
    { "smd",         01540u, 01547u },
};

static void test_port_sweep(void)
{
    char msg[160];
    uint16_t v = 0;
    unsigned i;

    printf("test_port_sweep\n");
    machine_reset();

    /* Documented power-on words, through the whole stack. */
    CHECK(iox_read(01562u, &v), "floppy +2 answered");
    /* bits 15 dual density + 14 streamer interface (ND-11.021 sec 3.1 Note 1,
     * 3.7). NDDeviceCore has bit 14 since its commit 9fed239. */
    CHECK_EQ(v, 0140000u, "floppy +2 after reset");
    CHECK(iox_read(01564u, &v), "floppy +4 answered");
    CHECK_EQ(v, 0140000u, "floppy +4 = same word as +2");
    CHECK(iox_read(00432u, &v), "lineprinter +2 answered");
    CHECK_EQ(v, 0010u, "lineprinter +2 after reset (ready)");

    for (i = 0u; i < sizeof k_ports / sizeof k_ports[0]; i++)
    {
        uint32_t a;
        for (a = k_ports[i].first; a <= k_ports[i].last; a++)
        {
            bool ok = (a & 1u) ? iox_write(a, 0u) : iox_read(a, &v);
            snprintf(msg, sizeof msg, "%s %06o: %s answered inside 8 us",
                     k_ports[i].name, (unsigned)a, (a & 1u) ? "write" : "read");
            CHECK(ok, msg);
        }
    }
    run_cycles(6u * g_poll_period + 100u);
    CHECK_EQ(bus_mask(), 0u, "no interrupt line low after the sweep");

    /* An address nobody claims is left alone (another card answers it). */
    CHECK(cpu_cycle(CPU_IOX_WRITE, 00401u, 0u, true) && W.loki_bdry_falls == 0,
          "IOX 000401 (no LOKI device): not touched");
    expect_clean("port sweep");
}

/* ---- 2. IDENT with nothing pending ------------------------------------- */
static void test_ident_sweep(void)
{
    char msg[96];
    uint16_t level;
    bool ours, ok;

    printf("test_ident_sweep\n");
    machine_reset();
    for (level = 10u; level <= 13u; level++)
    {
        uint16_t code = ident(level, &ours, &ok);
        snprintf(msg, sizeof msg, "IDENT level %u: passed on to the card behind", (unsigned)level);
        CHECK(ok && !ours && code == W.other_code, msg);
    }
    expect_clean("IDENT sweep");
}

/* ---- 3. interrupt + IDENT ---------------------------------------------- */
static void test_interrupt_ident(void)
{
    uint16_t code;
    bool ours, ok;

    printf("test_interrupt_ident\n");
    machine_reset();

    /* Lineprinter: enable the ready interrupt (control +3 bit 0). */
    CHECK(iox_write(00433u, 0001u), "lineprinter control write");
    CHECK(wait_mask(0x01u), "BINT10 low");
    run_cycles(3u * g_poll_period);
    code = ident(10u, &ours, &ok);
    CHECK(ok && ours, "IDENT 10 answered by LOKI");
    CHECK_EQ(code, 003u, "IDENT 10 -> lineprinter 003");
    CHECK(wait_mask(0x00u), "BINT10 released");
    code = ident(10u, &ours, &ok);
    CHECK(ok && !ours, "IDENT 10 again: passed on");

    /* Floppy: device clear presets ready + interrupt enable (+3 = 022). */
    CHECK(iox_write(01563u, 0022u), "floppy control write");
    CHECK(wait_mask(0x02u), "BINT11 low");
    run_cycles(3u * g_poll_period);
    code = ident(11u, &ours, &ok);
    CHECK(ok && ours, "IDENT 11 answered by LOKI");
    CHECK_EQ(code, 021u, "IDENT 11 -> floppy 021");
    CHECK(wait_mask(0x00u), "BINT11 released");
    expect_clean("interrupt + IDENT");
}

/* ---- 4. 1560& autoload, then the booted program's DMA ------------------ */
typedef struct
{
    uint32_t chars, activates;
    bool     hung, bus_fail;
    uint16_t status_seen;
} loader;

static void dvact(loader *l)
{
    if (!iox_write(01563u, 004005u))          /* DVACT :6287 */
        l->bus_fail = true;
    l->activates++;
}

/* INCH :6258: poll +2 bit 3, read +0, mask with STS, re-activate. */
static int inch(loader *l, uint16_t sts)
{
    uint16_t st = 0, data = 0;
    int polls = 0;

    for (;;)
    {
        if (!iox_read(01562u, &st))
            l->bus_fail = true;
        if ((st & 0010u) != 0u)
            break;
        if (++polls > 2000 || l->bus_fail)
        {
            l->hung = true;
            return -1;
        }
    }
    l->status_seen = st;
    if (!iox_read(01560u, &data))
        l->bus_fail = true;
    l->chars++;
    dvact(l);
    return (int)(data & sts);
}

static int bin_word(loader *l)
{
    int hi = inch(l, 0377u), lo;
    if (hi < 0)
        return -1;
    lo = inch(l, 0377u);
    return (lo < 0) ? -1 : ((hi << 8) | lo);
}

static void test_floppy_1560(void)
{
    loader l;
    uint32_t p = 0u, r5 = 0u, i;
    uint16_t load = 0u, count = 0u, sum = 0u, ck = 0u, v = 0u;
    int c, action = -1, guard;

    printf("test_floppy_1560\n");
    machine_reset();
    memset(&l, 0, sizeof l);

    dvact(&l);                                 /* ETLO1 :6132 */
    for (;;)
    {
        c = inch(&l, 0177u);
        if (c < 0) break;
        if (c >= '0' && c <= '7') r5 = ((r5 << 3) | (uint32_t)(c - '0')) & 0177777u;
        else if (c == 015)        { p = r5; r5 = 0u; }
        else if (c == '!')        break;
    }
    if (c == '!' && (c = bin_word(&l)) >= 0)
    {
        load = (uint16_t)c;
        if ((c = bin_word(&l)) >= 0)
        {
            count = (uint16_t)c;
            for (i = 0u; i < count && (c = bin_word(&l)) >= 0; i++)
            {
                g_mem[(uint16_t)(load + i)] = (uint16_t)c;
                sum = (uint16_t)(sum + (uint16_t)c);
            }
            if (c >= 0 && (c = bin_word(&l)) >= 0)
            {
                ck = (uint16_t)c;
                action = inch(&l, 0377u);
            }
        }
    }

    CHECK(!l.bus_fail, "1560&: every IOX answered inside 8 us");
    CHECK(!l.hung, "1560&: status bit 3 always came");
    CHECK_EQ(p, 2u, "1560&: entry P = 2");
    CHECK_EQ(load, 0u, "1560&: load address 0");
    CHECK_EQ(count, 0100u, "1560&: word count 0100");
    CHECK_EQ(ck, 024176u, "1560&: checksum 024176");
    CHECK_EQ(sum, ck, "1560&: checksum matches the loaded words");
    CHECK_EQ(action, 0, "1560&: action byte 0 = start");
    CHECK_EQ(l.chars, 142u, "1560&: 142 characters read");
    CHECK_EQ(l.activates, 143u, "1560&: 143 activates");
    CHECK_EQ(l.status_seen, 0140010u, "1560&: poll released with status 140010");

    /* The booted program's first command (nd-120 gate log): +5 <- 0,
     * +7 <- 000072, +3 <- 000400; read 1024 words, LBA 0, format 3, to 002000. */
    g_mem[072 + 0] = 007400u;
    g_mem[072 + 1] = 0u;
    g_mem[072 + 2] = 0u;
    g_mem[072 + 3] = 002000u;
    g_mem[072 + 4] = 0100000u;
    g_mem[072 + 5] = 02000u;
    CHECK(iox_write(01565u, 0u) && iox_write(01567u, 072u) && iox_write(01563u, 000400u),
          "GO: three IOX writes answered");
    /* Poll the status while the DMA runs, as the booted program does (the
     * gate log shows its status reads between the DMA words). A poll that
     * fails is counted and the loop goes on, so the DMA result below is
     * reported on its own. */
    {
        int failed_polls = 0, timed_out = 0, never_done = 0;
        for (guard = 0; guard < 4000; guard++)
        {
            if (!iox_read(01562u, &v))
            {
                failed_polls++;
                if (!W.cpu_done)
                    never_done++;           /* no end inside 40 us (bus never free) */
                else if (W.cpu_timed_out)
                    timed_out++;            /* the CPU's 8 us bus timer ran out     */
            }
            else if ((v & 0010u) != 0u)
                break;
            run_cycles(2000u);
        }
        if (failed_polls != 0)
            printf("  status polls during the DMA: %d failed (%d hit the 8 us bus timer, "
                   "%d not ended inside 40 us)\n", failed_polls, timed_out, never_done);
        CHECK_EQ(failed_polls, 0, "GO: every status poll during the DMA answered inside 8 us");
    }
    CHECK_EQ(v, 0140010u, "GO: ready, no error, after the DMA");
    for (i = 0u; i < 1024u; i++)
    {
        uint16_t want = (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]);
        if (g_mem[02000u + i] != want)
        {
            CHECK_EQ(g_mem[02000u + i], want, "GO: word in memory matches the diskette (first bad one)");
            break;
        }
    }
    CHECK_EQ(g_mem[072 + 6] & 0010u, 0010u, "GO: status written back to the command block (ready)");
    expect_clean("1560& + DMA");
}

/* ---- 5. master clear (BMCL~) in the middle of a floppy command -------- *
 * The ND clears the bus while the floppy is reading a sector (the storage op
 * is "on core 0") and the line printer holds BINT10 low. Afterwards: nothing
 * of ours on the bus, every device in its power-on state, the abandoned
 * storage op still finishes in the background - and until it has, no DMA
 * word moves (it would fill the buffer the op is still writing). Then the
 * same command again runs to its end, with the right data. */
static void bmcl(ps_t width)
{
    at(W.now + NS(10), EV_LINE, L_BMCL, 0u);
    at(W.now + NS(10) + width, EV_LINE, L_BMCL, 1u);
}

static void floppy_go(void)
{
    g_mem[072 + 0] = 007400u;                  /* read, format 3 (as test 4) */
    g_mem[072 + 1] = 0u;
    g_mem[072 + 2] = 0u;
    g_mem[072 + 3] = 002000u;
    g_mem[072 + 4] = 0100000u;
    g_mem[072 + 5] = 02000u;
    g_mem[072 + 6] = 0u;
    CHECK(iox_write(01565u, 0u) && iox_write(01567u, 072u) && iox_write(01563u, 000400u),
          "BMCL: GO answered");
}

static void test_devices_master_clear(void)
{
    nd_bus_pio_stats st0, st;
    uint32_t mcl0, words_at_go, i;
    uint16_t v = 0u;
    unsigned n;
    int guard, held_passes = 0;

    printf("test_devices_master_clear\n");
    /* Let the previous test's command finish its status write-back first: a
     * fresh bus model cut under a DMA word in flight would leave the DMA
     * engine waiting for it (a test artefact, not a bus event). */
    run_cycles(50000u);
    machine_reset();
    nd_bus_pio_get_stats(&st0);
    mcl0 = nd_mcl_count();

    CHECK(iox_write(00433u, 0001u), "BMCL: lineprinter interrupt enabled");
    CHECK(wait_mask(0x01u), "BMCL: BINT10 low before the clear");

    host_storage_set_latency(140);             /* polled once a round: ~600 us "on core 0" */
    floppy_go();
    for (n = 0u; n < 200000u && !host_storage_busy(); n++)
        tick();
    if (!host_storage_busy())
    {
        nd_bus_pio_get_stats(&st);
        (void)iox_read(01562u, &v);
        printf("    no sector read: dma words %u, floppy +2 %06o, cb status %06o\n",
               (unsigned)(st.dma_words - st0.dma_words), (unsigned)v, (unsigned)g_mem[072 + 6]);
    }
    CHECK(host_storage_busy(), "BMCL: the floppy's sector read is in flight");
    memset(&g_mem[02000], 0, 1024u * sizeof g_mem[0]);

    bmcl(NS(300));
    run_cycles(20u * g_poll_period);
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.master_clears - st0.master_clears, 1u, "BMCL: seen once by the driver");
    CHECK_EQ(nd_mcl_count() - mcl0, 1u, "BMCL: posted once to core 0");
    CHECK(all_idle(), "BMCL: nothing of ours on the bus");
    CHECK(wait_mask(0x00u), "BMCL: BINT10 released (the lineprinter was reset)");
    CHECK_EQ(nd_devices_int_bits(), 0u, "BMCL: no device wants an interrupt");
    CHECK(iox_read(01562u, &v), "BMCL: floppy +2 answered right after");
    CHECK_EQ(v, 0140000u, "BMCL: floppy +2 = its power-on word (not busy, not ready)");
    CHECK(iox_read(00432u, &v), "BMCL: lineprinter +2 answered");
    CHECK_EQ(v, 0010u, "BMCL: lineprinter +2 = its power-on word (ready, no interrupt enable)");
    CHECK(host_storage_busy(), "BMCL: the abandoned sector read is still running in the background");

    /* The same command again at once. Its storage op waits for the slot and
     * no DMA word may move until the abandoned op has let go of the buffer. */
    host_storage_set_latency(2);
    nd_bus_pio_get_stats(&st);
    words_at_go = st.dma_words;
    floppy_go();
    while (host_storage_busy() && S.error == NULL && held_passes < 100000)
    {
        nd_bus_pio_get_stats(&st);
        if (st.dma_words != words_at_go)
            break;
        tick();
        held_passes++;
    }
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.dma_words, words_at_go, "BMCL: no DMA word while the abandoned op still owns the buffer");
    CHECK(!host_storage_busy(), "BMCL: ... and the abandoned op did finish");

    for (guard = 0; guard < 4000; guard++)
    {
        if (iox_read(01562u, &v) && (v & 0010u) != 0u)
            break;
        run_cycles(2000u);
    }
    CHECK_EQ(v, 0140010u, "BMCL: the command after the clear ends ready, no error");
    for (i = 0u; i < 1024u; i++)
    {
        uint16_t want = (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]);
        if (g_mem[02000u + i] != want)
        {
            CHECK_EQ(g_mem[02000u + i], want, "BMCL: word in memory matches the diskette (first bad one)");
            break;
        }
    }
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.master_clears - st0.master_clears, 1u, "BMCL: still one clear");

    /* a clear in the middle of the DMA words themselves */
    floppy_go();
    nd_bus_pio_get_stats(&st0);
    for (n = 0u; n < 400000u; n++)
    {
        nd_bus_pio_get_stats(&st);
        if (st.dma_words >= st0.dma_words + 200u)
            break;
        tick();
    }
    CHECK(st.dma_words >= st0.dma_words + 200u, "BMCL mid-DMA: the data words are moving");
    bmcl(NS(150));
    run_cycles(40u * g_poll_period);
    CHECK(all_idle(), "BMCL mid-DMA: nothing of ours on the bus");
    nd_bus_pio_get_stats(&st);
    words_at_go = st.dma_words;
    run_cycles(4000u);
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.dma_words, words_at_go, "BMCL mid-DMA: the rest of the transfer is not done");
    CHECK(iox_read(01562u, &v) && v == 0140000u, "BMCL mid-DMA: floppy back to its power-on word");
    W.violations = 0;                          /* the cut cycle itself is not a rule test */
    floppy_go();
    for (guard = 0; guard < 4000; guard++)
    {
        if (iox_read(01562u, &v) && (v & 0010u) != 0u)
            break;
        run_cycles(2000u);
    }
    CHECK_EQ(v, 0140010u, "BMCL mid-DMA: a new command runs to its end");
    expect_clean("master clear");
}

/* ---- 6. a write while the disc side is at a long piece of work ---------- *
 * The write is carried out in the interrupt, in the middle of it. The ND-100
 * waits 8 us for the answer, and it may read the status right after: that read
 * has to be answered in time too, and must see the write done. */
#define SLOW_CYCLES    750u                    /* 5 us at 150 MHz */
#define REAL_PASS      300u                    /* 2 us            */

static void test_slow_write(void)
{
    char msg[160];
    unsigned phase, late_writes = 0u, late_reads = 0u, stale = 0u;
    ps_t worst_wr = 0, worst_rd = 0;

    printf("test_slow_write\n");
    machine_reset();
    g_poll_period = REAL_PASS;
    g_slow_cycles = SLOW_CYCLES;
    for (phase = 0u; phase < REAL_PASS; phase += 7u)
    {
        uint16_t st = 0u;

        CHECK(iox_write(01545u, 0020u), "device clear answered");
        run_cycles(4u * REAL_PASS + phase);    /* the write falls anywhere in a pass */
        g_slow_armed = true;
        /* GO on unit 0: nothing mounted, so it ends at once, with bit 7 */
        if (!iox_write(01545u, 0004u))
            late_writes++;
        KEEP_MAX(worst_wr, W.cpu_t_bdry - W.cpu_t_start);
        if (!iox_read(01544u, &st))
            late_reads++;
        else if ((st & 0200u) == 0u)
            stale++;
        KEEP_MAX(worst_rd, W.cpu_t_bdry - W.cpu_t_start);
        run_cycles(6u * REAL_PASS);
    }
    snprintf(msg, sizeof msg, "slow write: answered inside 8 us every time (%u late, worst %.2f us)",
             late_writes, (double)worst_wr / 1e6);
    CHECK(late_writes == 0u, msg);
    printf("  write %.2f us\n", (double)worst_wr / 1e6);
    snprintf(msg, sizeof msg, "the read right after it: inside 8 us every time (%u late, worst %.2f us)",
             late_reads, (double)worst_rd / 1e6);
    CHECK(late_reads == 0u, msg);
    printf("  read after it %.2f us\n", (double)worst_rd / 1e6);
    CHECK(stale == 0u, "the read after a write sees the write done");
    CHECK(g_slow_count > 0, "the disc side was really busy");
    expect_clean("slow write");
}

/* A long piece of device work and the CPU writing on meanwhile, more words
 * than eight (a queue once had eight places): none lost, none out of turn, each answered. */
static void test_writes_during_work(void)
{
    unsigned n, late = 0u;
    uint16_t v = 0u;

    printf("test_writes_during_work\n");
    machine_reset();
    g_poll_period = REAL_PASS;
    CHECK(iox_write(01545u, 0020u), "device clear answered");
    run_cycles(4u * REAL_PASS);
    g_slow_cycles = 3600u;                     /* 24 us */
    g_slow_armed = true;
    CHECK(iox_write(01545u, 0004u), "the write that starts the long work");
    for (n = 1u; n <= 12u; n++)
        if (!iox_write(01541u, (uint16_t)(01000u + n)))
            late++;
    CHECK(!g_slow_armed, "the long work ran meanwhile");
    CHECK_EQ(late, 0u, "every write answered inside 8 us");
    CHECK(iox_read(01540u, &v), "the read after them answered");
    CHECK_EQ(v, 01014u, "the last write is the one that stands");
    expect_clean("writes during work");
}

/* ---- 7. the bus never waits for the disc side --------------------------- *
 * (Ronny, 2026-12-29) "we cannot hang a register read or write or interrupt
 * because a disk io is going on". The disc side is kept busy for 1 ms, 125 times
 * the ND-100's 8 us, and the CPU goes on with bus cycles all the time. Each has
 * to be answered as fast as with nothing going on: there is no length of disc
 * work that may show on the bus. */
#define BUSY_CYCLES 150000u                    /* 1 ms at 150 MHz */

static unsigned g_busy_runs, g_busy_reads, g_busy_late_rd, g_busy_late_wr, g_busy_late_id;
static unsigned g_busy_wrong;
static ps_t     g_busy_worst_rd, g_busy_worst_wr, g_busy_worst_id;

/* How often the disc task would be woken. A status read must not do it while the
 * controller waits for the SD card: the task goes before the SD card's on core 0,
 * so an ND-100 that polls would hold up the very sector it waits for. */
static unsigned g_wakes, g_wakes_reads, g_wakes_write;

static void count_wake(void)
{
    g_wakes++;
}

static void busy_disc_side(uint8_t ctrl)
{
    unsigned n;
    uint16_t st = 0u;

    const bool     was = g_polling;
    const uint64_t end = S.cycle + BUSY_CYCLES;

    if (ctrl != (uint8_t)NDM_CTRL_FLOPPY)
        return;
    host_storage_done_hook = NULL;             /* once */
    g_busy_runs++;
    g_polling = false;                         /* the bus task is in here, it does nothing else */
    nd_devices_set_wake(count_wake);
    g_wakes = 0u;
    for (n = 0u; n < 50u; n++)
        if (!iox_read(01562u, &st))
            g_busy_late_rd++;
    g_wakes_reads = g_wakes;
    if (!iox_write(01561u, 0u))
        g_busy_late_wr++;
    g_wakes_write = g_wakes - g_wakes_reads;
    nd_devices_set_wake(NULL);
    while (S.cycle < end)
    {
        uint16_t v = 0u;
        bool     ours = false, ok = false;

        if (!iox_read(01562u, &v))             /* the busy controller's own status */
            g_busy_late_rd++;
        else if ((v & 0014u) != 0004u)         /* active, not ready */
            g_busy_wrong++;
        KEEP_MAX(g_busy_worst_rd, W.cpu_t_bdry - W.cpu_t_start);
        if (!iox_write(00433u, 0u))            /* another card */
            g_busy_late_wr++;
        KEEP_MAX(g_busy_worst_wr, W.cpu_t_bdry - W.cpu_t_start);
        (void)ident(10u, &ours, &ok);          /* nothing pending: the card behind us answers */
        if (!ok || ours)
            g_busy_late_id++;
        KEEP_MAX(g_busy_worst_id, W.cpu_t_bdry - W.cpu_t_start);
        g_busy_reads++;
    }
    g_polling = was;
}

static void test_bus_never_waits_for_disc(void)
{
    char     msg[160];
    uint16_t v = 0u;
    int      guard;

    printf("test_bus_never_waits_for_disc\n");
    run_cycles(50000u);
    machine_reset();
    g_poll_period = 30u;
    host_storage_done_hook = busy_disc_side;
    floppy_go();
    for (guard = 0; guard < 4000; guard++)
    {
        run_cycles(2000u);
        if (g_busy_runs != 0u && iox_read(01562u, &v) && (v & 0010u) != 0u)
            break;
    }
    host_storage_done_hook = NULL;
    printf("  %u rounds in 1 ms; worst read %.2f, write %.2f, IDENT %.2f us\n", g_busy_reads,
           (double)g_busy_worst_rd / 1e6, (double)g_busy_worst_wr / 1e6, (double)g_busy_worst_id / 1e6);
    CHECK_EQ(g_busy_runs, 1u, "the disc side was busy once");
    snprintf(msg, sizeof msg, "disc side busy for 1 ms: %u of %u reads not answered",
             g_busy_late_rd, g_busy_reads);
    CHECK(g_busy_late_rd == 0u, msg);
    CHECK_EQ(g_busy_late_wr, 0u, "every write answered");
    CHECK_EQ(g_busy_late_id, 0u, "every IDENT passed on");
    CHECK_EQ(g_busy_wrong, 0u, "the status read meanwhile is right");
    CHECK_EQ(g_wakes_reads, 0u, "50 status reads do not wake the disc side");
    CHECK_EQ(g_wakes_write, 1u, "a register write does");
    CHECK(g_busy_worst_rd < NS(3000), "a read takes no longer than with nothing going on");
    CHECK_EQ(v, 0140010u, "the command itself runs to its end");
    expect_clean("disc side busy");
}

/* ---- 8. every controller at work at once --------------------------------- *
 * (Ronny, 2026-12-29) Two floppy controllers and the SMD each read 1024 words,
 * eight terminals and the printer take characters meanwhile, and two HDLC
 * controllers, joined by a line, send each other frames. All of these
 * share the one DMA engine: a controller has one job in it at a time, with its
 * own buffer, and is told when it is done. Each cycle has to reach the right
 * controller by its address, whatever the others do. Each time a disc access is
 * done the disc side is kept busy, and the DMA words of the others go on. */
extern bool host_storage_all_units;
void host_config_set(const ndm_config *c);

#define ALL_TERMS 8u
static unsigned g_all_late, g_all_wrong, g_all_busy, g_all_most_words, g_all_chars;

static void all_status_round(void)
{
    unsigned t;
    uint16_t v = 0u;

    /* words only that controller can answer: floppies b14-15, SMD on cylinder */
    if (!iox_read(01562u, &v))                 g_all_late++;
    else if ((v & 0140000u) != 0140000u)       g_all_wrong++;
    if (!iox_read(01572u, &v))                 g_all_late++;
    else if ((v & 0140000u) != 0140000u)       g_all_wrong++;
    if (!iox_read(01540u, &v))                 g_all_late++;
    if (!iox_read(00432u, &v))                 g_all_late++;
    for (t = 0u; t < ALL_TERMS; t++)
        if (!iox_read(nd_devices_term_iox((uint8_t)t) + 6u, &v))
            g_all_late++;
}

static void all_busy(uint8_t ctrl)
{
    const bool       was = g_polling;
    nd_bus_pio_stats a, b;
    uint64_t         end;
    uint16_t         got;

    (void)ctrl;
    host_storage_done_hook = NULL;              /* not from inside itself */
    g_all_busy++;
    g_polling = false;
    /* We may be inside a cycle of the test: there is one CPU, it ends that one
     * first - with the disc side busy already - and keeps what it read. */
    while (!W.cpu_done && S.error == NULL)
        tick();
    got = W.cpu_got;
    end = S.cycle + 30000u;                     /* 200 us */
    nd_bus_pio_get_stats(&a);
    while (S.cycle < end)
        all_status_round();
    nd_bus_pio_get_stats(&b);
    KEEP_MAX(g_all_most_words, b.dma_words - a.dma_words);
    W.cpu_got = got;
    g_polling = was;
    host_storage_done_hook = all_busy;
}

static void floppy_read_block(uint32_t base, uint32_t cb, uint32_t to)
{
    g_mem[cb + 0u] = 007400u;
    g_mem[cb + 1u] = 0u;
    g_mem[cb + 2u] = 0u;
    g_mem[cb + 3u] = (uint16_t)to;
    g_mem[cb + 4u] = 0100000u;
    g_mem[cb + 5u] = 02000u;
    g_mem[cb + 6u] = 0u;
    CHECK(iox_write(base + 5u, 0u) && iox_write(base + 7u, (uint16_t)cb) &&
          iox_write(base + 3u, 000400u), "all: floppy GO answered");
}

static void smd_read_block(uint32_t to)
{
    static const uint16_t w[][2] = {            /* register, word: 1024 words from sector 0 */
        { 5u, 0u }, { 1u, 0u }, { 1u, 0u }, { 7u, 0u }, { 7u, 02000u }, { 3u, 0u },
        { 5u, 0100000u }, { 3u, 0u }, { 5u, 0u }, { 5u, 0004u }
    };
    unsigned i;
    bool     ok = true;

    for (i = 0u; i < sizeof w / sizeof w[0]; i++)
        ok = iox_write(01540u + w[i][0], (i == 2u) ? (uint16_t)to : w[i][1]) && ok;
    CHECK(ok, "all: SMD GO answered");
}

/* Two HDLC cards, thumbwheels 1 and 2, each with three frames to send and a
 * receive list of its own. Card k's lists and buffers start at HDLC_MEM(k). */
#define HDLC_FRAMES 3u
#define HDLC_MEM(k) (020000u + (k) * 020000u)
static const uint16_t HDLC_LEN[HDLC_FRAMES] = { 600u, 3u, 1022u };

static uint8_t hdlc_byte(unsigned card, unsigned frame, unsigned i)
{
    return (uint8_t)(0x40u + card * 0x55u + frame * 29u + i * 3u + (i >> 8));
}

static bool hdlc_cmd(unsigned k, uint16_t cmd, uint32_t addr)
{
    const uint32_t io = 01640u + k * 020u;

    return iox_write(io + 015u, (uint16_t)addr) && iox_write(io + 017u, (uint16_t)(cmd << 8));
}

static void hdlc_go(unsigned k)
{
    const uint32_t m = HDLC_MEM(k), io = 01640u + k * 020u;
    unsigned       f, i;

    g_mem[m + 5u] = 02000u;                     /* longest receive block; the rest 0 */
    for (f = 0u; f < HDLC_FRAMES; f++)
    {
        const uint32_t buf = m + 01000u + f * 01000u;

        g_mem[m + 0100u + 4u * f]      = 002003u;               /* to transmit, one whole frame */
        g_mem[m + 0100u + 4u * f + 1u] = HDLC_LEN[f];
        g_mem[m + 0100u + 4u * f + 3u] = (uint16_t)buf;
        for (i = 0u; i < HDLC_LEN[f]; i++)
            g_mem[buf + i / 2u] |= (uint16_t)(hdlc_byte(k, f, i) << ((i & 1u) ? 0 : 8));
        g_mem[m + 0200u + 4u * f]      = 001000u;               /* empty receive block */
        g_mem[m + 0200u + 4u * f + 3u] = (uint16_t)(m + 010000u + f * 01000u);
    }
    g_mem[m + 0200u + 4u * HDLC_FRAMES] = 003000u;              /* a ring: back to the first */
    g_mem[m + 0200u + 4u * HDLC_FRAMES + 3u] = (uint16_t)(m + 0200u);
    CHECK(hdlc_cmd(k, 1u, m) && iox_write(io + 011u, 000014u) && hdlc_cmd(k, 2u, m + 0200u) &&
          iox_write(io + 013u, 000014u) && hdlc_cmd(k, 4u, m + 0100u), "all: HDLC started");
}

/* The line between the two cards: what the link on core 0 does with a frame. */
static void hdlc_wire(void)
{
    uint8_t ch;

    for (ch = 0u; ch < 2u; ch++)
    {
        const uint8_t from = ch, to = (uint8_t)(1u - ch);
        uint16_t       len = 0u;
        const uint8_t *f   = nd_hdlc_backend_tx_peek(from, &len);
        uint8_t       *slot = nd_hdlc_backend_rx_slot(to);

        if (f == NULL || slot == NULL)
            continue;
        memcpy(slot, f, len);
        nd_hdlc_backend_rx_put(to, len, false);
        nd_hdlc_backend_tx_done(from);
    }
}

static bool hdlc_received(unsigned k)
{
    unsigned f;

    for (f = 0u; f < HDLC_FRAMES; f++)
        if (g_mem[HDLC_MEM(k) + 0200u + 4u * f] != 001403u)     /* full, a whole frame */
            return false;
    return true;
}

/* Bytes that are not what the other card sent. */
static unsigned hdlc_bad(unsigned k)
{
    const uint32_t m = HDLC_MEM(k);
    unsigned       f, i, bad = 0u;

    for (f = 0u; f < HDLC_FRAMES; f++)
    {
        if (g_mem[m + 0200u + 4u * f + 1u] != HDLC_LEN[f])
            bad++;
        for (i = 0u; i < HDLC_LEN[f]; i++)
            if ((uint8_t)(g_mem[m + 010000u + f * 01000u + i / 2u] >> ((i & 1u) ? 0 : 8)) !=
                hdlc_byte(1u - k, f, i))
                bad++;
    }
    return bad;
}

static unsigned bad_words(uint32_t at_word)
{
    unsigned i, bad = 0u;

    for (i = 0u; i < 1024u; i++)
        if (g_mem[at_word + i] != (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]))
            bad++;
    return bad;
}

static void test_all_controllers_at_once(void)
{
    static uint8_t   got[ALL_TERMS][64];
    unsigned         got_n[ALL_TERMS] = { 0u };
    ndm_config       cfg;
    nd_bus_pio_stats st0, st;
    unsigned         t, i, round, bad = 0u;
    uint16_t         a = 0u, b = 0u, c = 0u;

    printf("test_all_controllers_at_once\n");
    run_cycles(50000u);
    ndm_config_defaults(&cfg);
    for (t = 5u; t <= ALL_TERMS; t++)
        CHECK(ndm_config_add_device(&cfg, NDM_KIND_TERMINAL, (uint8_t)t) == NULL, "all: terminal added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_FLOPPY, 1u) == NULL, "all: second floppy added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_HDLC, 1u) == NULL &&
          ndm_config_add_device(&cfg, NDM_KIND_HDLC, 2u) == NULL, "all: two HDLC added");
    host_config_set(&cfg);
    host_storage_all_units = true;
    g_pass_hook = NULL;
    nd_devices_init();
    CHECK(nd_devices_can_build(&cfg) == NULL, "all: there is room for all of them");
    machine_reset();
    host_storage_set_latency(20);
    nd_hdlc_backend_set_carrier(0u, true);
    nd_hdlc_backend_set_carrier(1u, true);
    run_cycles(60000u);                         /* the SMD looks at its packs */

    nd_bus_pio_get_stats(&st0);
    g_ram_mark  = HDLC_MEM(0u);
    g_ram_above = 0u;
    host_storage_done_hook = all_busy;
    hdlc_go(0u);
    hdlc_go(1u);
    floppy_read_block(01560u, 0072u, 02000u);
    floppy_read_block(01570u, 0120u, 06000u);
    smd_read_block(012000u);
    for (round = 0u; round < 4000u; round++)
    {
        all_status_round();
        if (round < 26u)
            for (t = 0u; t < ALL_TERMS; t++)
            {
                const uint32_t base = nd_devices_term_iox((uint8_t)t);
                uint16_t       v    = 0u;

                /* as a driver does: ready for transfer first */
                for (i = 0u; i < 200u && (!iox_read(base + 6u, &v) || (v & 0010u) == 0u); i++)
                    run_cycles(200u);
                if (!iox_write(base + 5u, (uint16_t)(0101u + round + t)))
                    g_all_late++;
                g_all_chars++;
            }
        for (t = 0u; t < ALL_TERMS; t++)
            got_n[t] += nd_terminal_backend_tx_get((uint8_t)t, &got[t][got_n[t]],
                                                   (uint16_t)(sizeof got[t] - got_n[t]));
        hdlc_wire();
        run_cycles(2000u);
        if (round > 30u && hdlc_received(0u) && hdlc_received(1u) && iox_read(01562u, &a) && iox_read(01572u, &b) && iox_read(01544u, &c) &&
            (a & 0010u) != 0u && (b & 0010u) != 0u && (c & 0014u) == 0010u)
            break;
    }
    host_storage_done_hook = NULL;
    host_storage_set_latency(2);
    nd_bus_pio_get_stats(&st);

    CHECK_EQ(a, 0140010u, "all: first floppy ended, no error");
    CHECK_EQ(b, 0140010u, "all: second floppy ended, no error");
    CHECK((c & 0034u) == 0010u, "all: SMD ended, no error");
    CHECK_EQ(bad_words(02000u), 0u, "all: first floppy's words, in its place");
    CHECK_EQ(bad_words(06000u), 0u, "all: second floppy's words, in its place");
    CHECK_EQ(bad_words(012000u), 0u, "all: SMD's words, in its place");
    CHECK_EQ(hdlc_bad(0u), 0u, "all: first HDLC has what the second one sent");
    CHECK_EQ(hdlc_bad(1u), 0u, "all: second HDLC has what the first one sent");
    CHECK(g_ram_above > 2u * 2u * 812u, "all: HDLC words counted apart");
    CHECK_EQ(st.dma_words - st0.dma_words - g_ram_above, 3u * 1024u + 2u * (12u + 6u), "all: every word once");
    CHECK_EQ(g_all_late, 0u, "all: every cycle answered");
    CHECK_EQ(g_all_wrong, 0u, "all: ... by the right controller");
    for (t = 0u; t < ALL_TERMS; t++)
        for (i = 0u; i < 26u; i++)
            if (got_n[t] != 26u || (got[t][i] & 0177u) != ((0101u + i + t) & 0177u))
                bad++;
    CHECK_EQ(bad, 0u, "all: each terminal's characters on its own line, in order");
    CHECK_EQ(g_all_busy, 3u, "all: the disc side was busy after each disc access");
    /* An interrupt raised by the disc side, when a command ends, reaches its line
     * and is found by the search. */
    CHECK(wait_mask(0u), "all: no line low");
    g_mem[0120u + 6u] = 0u;
    CHECK(iox_write(01575u, 0u) && iox_write(01577u, 0120u) && iox_write(01573u, 000402u),
          "all: second floppy GO with interrupt");
    for (i = 0u; i < 400u && nd_devices_int_bits() == 0u; i++)
        run_cycles(2000u);
    CHECK(wait_mask(0x02u), "all: BINT11 low when the command has ended");
    {
        bool ours, ok;
        CHECK(ident(11u, &ours, &ok) == 022u && ours && ok, "all: the search finds the second floppy");
    }
    CHECK(wait_mask(0u), "all: and the line is released");
    /* The second HDLC, transmitter interrupt, level 12: an empty list ends at once. */
    g_mem[HDLC_MEM(1u) + 0300u] = 0u;
    CHECK(iox_write(01660u + 013u, 000034u) && hdlc_cmd(1u, 4u, HDLC_MEM(1u) + 0300u),
          "all: HDLC with interrupt");
    CHECK(wait_mask(0x04u), "all: BINT12 low");
    {
        bool ours, ok;
        CHECK(ident(12u, &ours, &ok) == 0151u && ours && ok, "all: the search finds the second HDLC");
    }
    CHECK(wait_mask(0u), "all: and that line is released");

    /* The disc side keeps the interrupt out where it changes registers. */
    i = nd_dev_lock_count();
    nd_devices_tick();                          /* the rest of a round */
    nd_devices_tick();                          /* and a whole one     */
    CHECK(nd_dev_lock_count() - i >= 3u, "all: floppies and SMD take the lock in their tick");
    CHECK_EQ(nd_dev_lock_depth(), 0, "all: and give it back");

    /* The CPU leaves little of the bus free here; without the interrupt starting
     * the next word it would be one at most. */
    CHECK(g_all_most_words > 20u, "all: DMA words went on while the disc side was busy");
    printf("  %u characters, up to %u DMA words during 200 us of busy disc side\n",
           g_all_chars, g_all_most_words);
    expect_clean("all controllers");
}

/* ---- 9. our own memory ---------------------------------------------------- *
 * (Ronny, 2026-12-29) "we can't go via the ndbus for memory read write if its to
 * ourselves". LOKI's memory card at 1M words, 16K words long; the floppy reads
 * 1024 words that begin 100 words before its end: those go straight into it, the
 * rest, past its end, over the bus. The words live in PSRAM on the board. */
static uint32_t g_own[ND_MEMCARD_UNIT_WORDS];

static uint32_t own_load(void *ctx, uint32_t i)
{
    (void)ctx;
    return g_own[i];
}

static void own_store(void *ctx, uint32_t i, uint32_t w)
{
    (void)ctx;
    g_own[i] = w;
}

static const nd_memcard_store g_own_store = { own_load, own_store, NULL, ND_MEMCARD_UNIT_WORDS };

const nd_memcard_store *nd_memcard_psram_store(void)
{
    return &g_own_store;
}

static void test_own_memory(void)
{
    const uint32_t   start = 04000000u, to = start + ND_MEMCARD_UNIT_WORDS - 100u;
    ndm_config       cfg;
    nd_bus_pio_stats st0, st;
    unsigned         i, bad = 0u;
    uint16_t         v = 0u;

    printf("test_own_memory\n");
    run_cycles(50000u);
    ndm_config_defaults(&cfg);
    CHECK(ndm_config_set_memory(&cfg, true, start, ND_MEMCARD_UNIT_WORDS) == NULL, "own: memory set");
    host_config_set(&cfg);
    nd_devices_init();
    machine_reset();
    run_cycles(60000u);
    nd_bus_pio_get_stats(&st0);
    floppy_read_block(01560u, 0072u, to & 0177777u);
    g_mem[0072u + 2u] = (uint16_t)(to >> 16);
    for (i = 0u; i < 2000u && (v & 0010u) == 0u; i++)
    {
        run_cycles(2000u);
        if (!iox_read(01562u, &v))
            bad++;
    }
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(v, 0140010u, "own: floppy ended, no error");
    for (i = 0u; i < 1024u; i++)
    {
        const uint16_t want = (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]);
        const uint16_t got  = (i < 100u)
            ? nd_memcard_mem_read(nd_devices_memcard(), to + i).data
            : g_mem[(to + i) % TEST_RAM_WORDS];
        if (got != want)
            bad++;
    }
    CHECK_EQ(bad, 0u, "own: every word in its place, every cycle answered");
    CHECK_EQ(st.dma_words - st0.dma_words, 12u + 6u + 924u, "own: only the others went over the bus");
    expect_clean("own memory");
}

/* ---- 10. the ND-100 uses our memory over the bus ----------------------------- *
 * It writes a floppy command into LOKI's RAM, starts the floppy, and reads what
 * came: every one of its words is a memory cycle, the floppy's own go direct.
 * Then the ECC control register, which every memory card takes. */
static bool ram_write(uint32_t addr, uint16_t data)
{
    return cpu_cycle(CPU_MEM_WRITE, addr, data, false);
}

static bool ram_read(uint32_t addr, uint16_t *out)
{
    const bool ok = cpu_cycle(CPU_MEM_READ, addr, 0u, false);

    *out = W.cpu_got;
    return ok;
}

static void test_ram_on_bus(void)
{
    const uint32_t   start = 04000000u, cb = start + 0100u, to = start + 02000u;
    const uint32_t   last = start + ND_MEMCARD_UNIT_WORDS - 1u;
    const uint16_t   cmd[7] = { 007400u, 0u, (uint16_t)(to >> 16), (uint16_t)to, 0100000u, 02000u, 0u };
    nd_bus_pio_stats st0, st;
    unsigned         i, bad = 0u;
    uint16_t         v = 0u;

    printf("test_ram_on_bus\n");
    nd_bus_pio_get_stats(&st0);
    CHECK(ram_write(start, 0125252u) && ram_read(start, &v) && v == 0125252u, "ram: first word");
    CHECK(ram_write(last, 0052525u) && ram_read(last, &v) && v == 0052525u, "ram: last word");
    CHECK(!cpu_cycle(CPU_MEM_READ, last + 1u, 0u, false) && W.loki_bdry_falls == 0 &&
          !cpu_cycle(CPU_MEM_READ, start - 1u, 0u, false) && W.loki_bdry_falls == 0,
          "ram: outside it nobody answers");

    for (i = 0u; i < 7u; i++)
        if (!ram_write(cb + i, cmd[i]))
            bad++;
    CHECK(iox_write(01565u, (uint16_t)(cb >> 16)) && iox_write(01567u, (uint16_t)cb) &&
          iox_write(01563u, 000400u), "ram: floppy GO answered");
    for (i = 0u, v = 0u; i < 2000u && (v & 0010u) == 0u; i++)
    {
        /* the ND-100 goes on using the memory meanwhile */
        uint16_t w;

        if (!ram_write(last - (i & 077u), (uint16_t)(i * 7u)) || !ram_read(last - (i & 077u), &w) ||
            w != (uint16_t)(i * 7u))
            bad++;
        run_cycles(500u);
        if (!iox_read(01562u, &v))
            bad++;
    }
    CHECK_EQ(v, 0140010u, "ram: floppy ended, no error");
    for (i = 0u; i < 1024u; i++)
    {
        const uint16_t want = (uint16_t)((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]);

        if (!ram_read(to + i, &v) || v != want)
            bad++;
    }
    CHECK_EQ(bad, 0u, "ram: every word right, every cycle answered");
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.dma_words - st0.dma_words, 0u, "ram: the floppy never went over the bus");

    /* ECCR bit 0 (0TST): data bit 0 counts as 1 in the check bits, so a stored
     * even word reads back with bit 0 as a single error, corrected and - with
     * ANY, bit 2 - reported on BD16-21 (ND-06.015 5.8.1). */
    CHECK(cpu_cycle(CPU_IOX_WRITE, ND_MEMCARD_ECCR_IOX, 000005u, false), "ram: ECCR write answered");
    CHECK(ram_write(start, 0000100u) && ram_read(start, &v), "ram: with 0TST");
    {
        const nd_memcard_read_result r = nd_memcard_mem_read(nd_devices_memcard(), start);

        CHECK(r.perr && v == r.data && (W.cpu_got_high & 077u) == r.code, "ram: error code on BD16-21");
    }
    CHECK(cpu_cycle(CPU_IOX_WRITE, ND_MEMCARD_ECCR_IOX, 0u, false), "ram: ECCR off");
    CHECK(ram_write(start, 0000100u) && ram_read(start, &v) && v == 0000100u && (W.cpu_got_high & 077u) == 0u,
          "ram: no error after it");
    expect_clean("ram on the bus");
}

/* ---- 11. the ND-100's start command for a SCSI disc -------------------------- *
 * 21560&: the steps of its microcode (nd-120-delilah-K.uc, MASS). With SCSI
 * controller 0 the floppy controller puts ND's start program into memory. */
static uint16_t mass_load(void)
{
    static const uint8_t  REG[5]   = { 1u, 1u, 3u, 7u, 5u };
    static const uint16_t VALUE[5] = { 0u, 0u, 0u, 02000u, 4u };
    uint16_t st = 0u;
    unsigned i, late = 0u;

    for (i = 0u; i < 5u; i++)
        late += !iox_write(01560u + REG[i], VALUE[i]);
    for (i = 0u; i < 20000u; i++)
    {
        late += !iox_read(01564u, &st);
        if ((st & 0004u) == 0u)
            break;
        run_cycles(200u);
    }
    CHECK_EQ(late, 0u, "start: every cycle answered");
    return st;
}

static void test_scsi_start(void)
{
    ndm_config       cfg;
    nd_bus_pio_stats st0, st;
    unsigned         i, with, other;

    printf("test_scsi_start\n");
    for (with = 0u; with < 3u; with++)      /* no SCSI; controller 0; only controller 1 */
    {
        run_cycles(50000u);
        ndm_config_defaults(&cfg);
        if (with != 0u)
            CHECK(ndm_config_add_device(&cfg, NDM_KIND_SCSI, with == 2u ? 1u : 0u) == NULL, "start: SCSI added");
        host_config_set(&cfg);
        g_pass_hook = NULL;
        nd_devices_init();
        CHECK(nd_devices_can_build(&cfg) == NULL, "start: it fits");
        machine_reset();
        run_cycles(60000u);
        for (i = 0u; i < TEST_RAM_WORDS; i++)
            g_mem[i] = 0xDEADu;
        nd_bus_pio_get_stats(&st0);
        /* without SCSI nothing happens: "ready" stays off, as after any reset */
        CHECK_EQ(mass_load() & 0034u, with == 1u ? 0010u : 0u, "start: ended, no error");
        nd_bus_pio_get_stats(&st);
        if (with == 1u)
        {
            CHECK_EQ(st.dma_words - st0.dma_words, 598u, "start: 598 words over the bus");
            CHECK(g_mem[0] == 0125001u && g_mem[1] == 0006035u, "start: the jump at 0");
            CHECK(g_mem[06014u] == 0144300u && g_mem[06035u] == 0044052u, "start: the program at 6000");
            for (i = 2u, other = 0u; i < TEST_RAM_WORDS; i++)
                other += (i < 06000u || i >= 06000u + 596u) && g_mem[i] != 0xDEADu;
            CHECK_EQ(other, 0u, "start: nothing else");
        }
        else
        {
            CHECK_EQ(st.dma_words - st0.dma_words, 0u, "start: no SCSI controller 0, no program");
        }
        expect_clean("start from SCSI");
    }
}

int main(void)
{
    g_hal = nd_bus_pio_dma_hal();
    nd_devices_init();                         /* the real registry, FAT build */

    test_port_sweep();
    test_ident_sweep();
    test_interrupt_ident();
    test_floppy_1560();
    test_devices_master_clear();
    test_slow_write();
    test_writes_during_work();
    test_bus_never_waits_for_disc();
    test_all_controllers_at_once();
    test_own_memory();
    test_ram_on_bus();
    test_scsi_start();

    TD_DONE();
}
