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
#include "nd_master_clear.h"
#include "ndm_media.h"
#include "fixture_floppy_head.h"

/* host_storage_stub.c */
void host_storage_set_latency(int polls);
bool host_storage_busy(void);
extern void (*host_storage_info_hook)(uint8_t ctrl);

/* ---- the firmware's bus-loop pass ------------------------------------- */
static void firmware_pass(void)
{
    uint16_t bits;
    uint16_t level;

    nd_bus_pio_poll(nd_devices_bus_slave_dev());
    nd_bus_pio_work_begin();

    /* master clear, as nd_busloop.c */
    if (nd_bus_pio_take_master_clear())
    {
        nd_devices_master_clear();
        nd_mcl_post();
    }
    if (nd_bus_pio_master_clear_held())
    {
        for (level = 10u; level <= 13u; level++)
            nd_bus_pio_set_int(level, false);
        nd_bus_pio_work_end();
        return;
    }

    (void)nd_devices_tick_step();       /* one piece, as nd_busloop.c */
    bits = nd_devices_int_bits();
    for (level = 10u; level <= 13u; level++)
        nd_bus_pio_set_int(level, ((bits >> level) & 1u) != 0u);
    nd_bus_pio_work_end();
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

    host_storage_set_latency(3000);            /* the sector read takes ~600 us "on core 0" */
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

/* ---- 6. a write that takes the controller long -------------------------- *
 * The register write that starts an SMD command is up to 5 us of work on the
 * RP2350 (measured 2026-12-28; a pass is about 2 us). The ND-100 waits 8 us
 * for the answer to a write, and it may read the status right after: that
 * read has to be answered in time too, and must see the write done. */
#define SLOW_GO_CYCLES 750u                    /* 5 us at 150 MHz */
#define REAL_PASS      300u                    /* 2 us            */

static bool g_slow_armed;
static unsigned g_slow_cycles = SLOW_GO_CYCLES;
static int  g_slow_count;

static void slow_go(uint8_t ctrl)
{
    if (ctrl != (uint8_t)NDM_CTRL_SMD || !g_slow_armed)
        return;
    g_slow_armed = false;                      /* once a command */
    g_slow_count++;
    slow_work(g_slow_cycles);
}

static void test_slow_write(void)
{
    char msg[160];
    unsigned phase, late_writes = 0u, late_reads = 0u, stale = 0u;
    ps_t worst_wr = 0, worst_rd = 0;

    printf("test_slow_write\n");
    machine_reset();
    g_poll_period = REAL_PASS;
    host_storage_info_hook = slow_go;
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
    host_storage_info_hook = NULL;
    snprintf(msg, sizeof msg, "slow write: answered inside 8 us every time (%u late, worst %.2f us)",
             late_writes, (double)worst_wr / 1e6);
    CHECK(late_writes == 0u, msg);
    printf("  write %.2f us\n", (double)worst_wr / 1e6);
    snprintf(msg, sizeof msg, "the read right after it: inside 8 us every time (%u late, worst %.2f us)",
             late_reads, (double)worst_rd / 1e6);
    CHECK(late_reads == 0u, msg);
    printf("  read after it %.2f us\n", (double)worst_rd / 1e6);
    CHECK(stale == 0u, "the read after a write sees the write done");
    CHECK(g_slow_count > 0, "the slow write was really slow");
    expect_clean("slow write");
}

/* A long piece of device work and the CPU writing on meanwhile, more words
 * than the queue has places: none lost, none out of turn, each answered. */
static void test_writes_during_work(void)
{
    unsigned n, late = 0u;
    uint16_t v = 0u;

    printf("test_writes_during_work\n");
    machine_reset();
    g_poll_period = REAL_PASS;
    CHECK(iox_write(01545u, 0020u), "device clear answered");
    run_cycles(4u * REAL_PASS);
    host_storage_info_hook = slow_go;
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
    host_storage_info_hook = NULL;
    g_slow_cycles = SLOW_GO_CYCLES;
    expect_clean("writes during work");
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

    TD_DONE();
}
