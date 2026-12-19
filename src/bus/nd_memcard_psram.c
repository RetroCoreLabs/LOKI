/**************************************************************************
** ND MEMORY CARD ON LOKI - PSRAM storage + board self-test              **
**                                                                        **
** See nd_memcard_psram.h. The self-test (`memcard test`) proves on the   **
** board what the PC unit test (NDDeviceCore test_memcard.c) cannot:      **
**   - every one of the 1M words in PSRAM stores and returns its own      **
**     pattern through the real core (no aliasing, no stuck bits);        **
**   - the ECC works on the stored PSRAM words (SINTRAN probe, the        **
**     never-written pattern, each of the 22 single stored-bit faults);   **
**   - how long one core read / write takes from this code, measured      **
**     with the cycle counter over random addresses: the worst case must  **
**     stay well inside the ND bus time-out of 8 us (ND-06.016), because  **
**     the bus side still needs its share of that budget;                 **
**   - whether this code itself runs from SRAM or from flash.             **
** The test overwrites the card's memory and leaves it all zero.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/platform/sections.h"   /* __uninitialized_psram */
#include "hardware/clocks.h"

#include "FreeRTOS.h"
#include "task.h"

#include "nd_memcard.h"
#include "nd_memcard_psram.h"
#include "nd_devices.h"

/* --- storage ------------------------------------------------------------ *
 * Data and check bits in two arrays, so a word costs 3 bytes, not 4: 1M words
 * = 2 MB + 1 MB of the 8 MB PSRAM. __uninitialized_psram: the boot does not
 * clear PSRAM, so the first use clears it (a never-written word must read
 * back as zero, see nd_memcard.h). */
static uint16_t __uninitialized_psram("ndmmcd") g_mc_data [NDM_MEMCARD_WORDS];
static uint8_t  __uninitialized_psram("ndmmcc") g_mc_check[NDM_MEMCARD_WORDS];
static bool     g_mc_cleared = false;

static uint32_t psram_load(void *ctx, uint32_t index)
{
    (void)ctx;
    if (index >= NDM_MEMCARD_WORDS)
        return 0u;
    return ((uint32_t)g_mc_check[index] << 16) | g_mc_data[index];
}

static void psram_store(void *ctx, uint32_t index, uint32_t word)
{
    (void)ctx;
    if (index >= NDM_MEMCARD_WORDS)
        return;
    g_mc_data [index] = (uint16_t)(word & 0177777u);
    g_mc_check[index] = (uint8_t)((word >> 16) & 077u);
}

static void clear_all(void)
{
    memset(g_mc_data,  0, sizeof g_mc_data);
    memset(g_mc_check, 0, sizeof g_mc_check);
}

static const nd_memcard_store g_store = { psram_load, psram_store, NULL, NDM_MEMCARD_WORDS };

const nd_memcard_store *nd_memcard_psram_store(void)
{
    if (!g_mc_cleared)
    {
        clear_all();
        g_mc_cleared = true;
    }
    return &g_store;
}

/* --- cycle counter (Cortex-M33 DWT) ------------------------------------- */

#define DEMCR       (*(volatile uint32_t *)0xE000EDFCu)
#define DWT_CTRL    (*(volatile uint32_t *)0xE0001000u)
#define DWT_CYCCNT  (*(volatile uint32_t *)0xE0001004u)

static void cyccnt_on(void)
{
    DEMCR    |= (1u << 24);   /* TRCENA: DWT on */
    DWT_CTRL |= 1u;           /* CYCCNTENA      */
}

/* --- self-test ------------------------------------------------------------ */

static uint16_t pattern(uint32_t i)
{
    return (uint16_t)((i ^ (i >> 16) ^ 0x5A5Au) & 0xFFFFu);
}

static uint32_t xorshift(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static int g_fail;

static void expect(bool ok, const char *what)
{
    if (!ok)
    {
        g_fail++;
        printf("  FAIL: %s\n", what);
    }
}

static void eccr(nd_memcard *m, uint16_t v)
{
    m->base.vt->write(&m->base, ND_MEMCARD_ECCR_IOX, v);
}

static void self_test(nd_memcard *m)
{
    const uint32_t base  = (uint32_t)m->ll_units * ND_MEMCARD_UNIT_WORDS;
    const uint32_t words = (uint32_t)m->size_units * ND_MEMCARD_UNIT_WORDS;
    const uint32_t hz    = clock_get_hz(clk_sys);
    nd_memcard_read_result r;
    uint32_t i;

    g_fail = 0;
    printf("memcard test: LL %o, %lu words at %lo..%lo, clk_sys %lu Hz\n",
           m->ll_units, (unsigned long)words, (unsigned long)base,
           (unsigned long)(base + words - 1u), (unsigned long)hz);
    printf("  this code runs from %s (handle_memcard at %p)\n",
           ((uintptr_t)&handle_memcard >= 0x20000000u) ? "SRAM" : "FLASH",
           (void *)&handle_memcard);
    if (!nd_memcard_cfg_ok(m) || words > NDM_MEMCARD_WORDS)
    {
        printf("TB_RESULT: FAIL (switch setting not valid)\n");
        return;
    }

    /* 1. every word holds its own pattern, read back through the core */
    eccr(m, 04u);   /* ANY: report every error */
    for (i = 0; i < words; i++)
    {
        nd_memcard_mem_write(m, base + i, pattern(i));
        if ((i & 0xFFFFu) == 0xFFFFu)
            vTaskDelay(1);   /* let the console task's neighbours run */
    }
    {
        uint32_t bad = 0;
        for (i = 0; i < words; i++)
        {
            r = nd_memcard_mem_read(m, base + i);
            if (r.data != pattern(i) || r.perr)
            {
                if (bad < 4u)
                    printf("  word %lo: got %06o perr %d code %o, want %06o\n",
                           (unsigned long)(base + i), r.data, r.perr, r.code, pattern(i));
                bad++;
            }
            if ((i & 0xFFFFu) == 0xFFFFu)
                vTaskDelay(1);
        }
        printf("  pattern over all words: %lu bad\n", (unsigned long)bad);
        expect(bad == 0u, "every word stores and returns its own pattern");
    }

    /* 2. ECC on the PSRAM words (expected values: ND-06.015, as test_memcard.c) */
    eccr(m, 011u);
    nd_memcard_mem_write(m, base + 4u, 0u);
    eccr(m, 04u);
    r = nd_memcard_mem_read(m, base + 4u);
    expect(r.perr && r.code == 003u, "SINTRAN probe: E0 reported");

    psram_store(NULL, 5u, 0u);   /* a word never written: all 22 bits zero */
    r = nd_memcard_mem_read(m, base + 5u);
    expect(r.perr && r.code == 065u, "never-written word: FATAL 10101");
    {
        static const uint8_t want[22] =
        {
            003u, 005u, 007u, 011u, 013u, 014u, 015u, 016u,
            021u, 022u, 023u, 024u, 026u, 030u, 032u, 034u,
            001u, 002u, 004u, 010u, 020u, 037u,
        };
        for (unsigned b = 0; b < 22u; b++)
        {
            nd_memcard_mem_write(m, base + 6u, 0052525u);
            psram_store(NULL, 6u, psram_load(NULL, 6u) ^ (1u << b));
            r = nd_memcard_mem_read(m, base + 6u);
            if (!(r.perr && r.code == want[b] && r.data == 0052525u))
                printf("  bit %u: code %o (want %o) data %06o\n", b, r.code, want[b], r.data);
            expect(r.perr && r.code == want[b] && r.data == 0052525u,
                   "single stored-bit fault: manual's code, data corrected");
        }
    }

    /* 3. time one core read / write at random addresses (PSRAM cache misses) */
    {
        uint32_t seed = 0x1234567u;
        uint32_t rmax = 0, wmax = 0;
        uint64_t rsum = 0, wsum = 0;
        const uint32_t n = 200000u;
        cyccnt_on();
        eccr(m, 0u);
        for (i = 0; i < n; i++)
        {
            const uint32_t a = base + (xorshift(&seed) % words);
            uint32_t t0 = DWT_CYCCNT;
            nd_memcard_mem_write(m, a, (uint16_t)i);
            uint32_t t1 = DWT_CYCCNT;
            r = nd_memcard_mem_read(m, a);
            uint32_t t2 = DWT_CYCCNT;
            (void)r;
            if (t1 - t0 > wmax) wmax = t1 - t0;
            if (t2 - t1 > rmax) rmax = t2 - t1;
            wsum += t1 - t0;
            rsum += t2 - t1;
            if ((i & 0x3FFFu) == 0x3FFFu)
                vTaskDelay(1);
        }
        /* cycles -> ns at clk_sys */
        const uint32_t ns_r_max = (uint32_t)((uint64_t)rmax * 1000000000ull / hz);
        const uint32_t ns_w_max = (uint32_t)((uint64_t)wmax * 1000000000ull / hz);
        const uint32_t ns_r_avg = (uint32_t)(rsum * 1000000000ull / hz / n);
        const uint32_t ns_w_avg = (uint32_t)(wsum * 1000000000ull / hz / n);
        printf("  core read : avg %lu ns, worst %lu ns (%lu random addresses)\n",
               (unsigned long)ns_r_avg, (unsigned long)ns_r_max, (unsigned long)n);
        printf("  core write: avg %lu ns, worst %lu ns\n",
               (unsigned long)ns_w_avg, (unsigned long)ns_w_max);
        printf("  ND bus time-out 8000 ns: worst read leaves %ld ns for the bus side\n",
               (long)8000 - (long)ns_r_max);
        expect(ns_r_max < 8000u && ns_w_max < 8000u, "worst core access inside the 8 us time-out");
    }

    /* leave the card clean: all zero, ECCR 0, lamp off */
    clear_all();
    m->base.vt->reset(&m->base);

    if (g_fail == 0)
        printf("TB_RESULT: PASS\n");
    else
        printf("TB_RESULT: FAIL (%d)\n", g_fail);
}

void handle_memcard(const char *args)
{
    nd_memcard *m = nd_devices_memcard();
    if (m == NULL)
    {
        printf("memcard: not registered\n");
        return;
    }
    while (args && *args == ' ')
        args++;
    if (args && strncmp(args, "test", 4) == 0)
    {
        self_test(m);
        return;
    }
    printf("memcard: LL %o UL %o (%s), %lu words in PSRAM, ECCR %o, error lamp %s\n",
           m->ll_units, nd_memcard_ul_units(m), nd_memcard_cfg_ok(m) ? "valid" : "OFF",
           (unsigned long)NDM_MEMCARD_WORDS, m->eccr, m->err_lamp ? "ON" : "off");
    printf("         %lu reads, %lu writes answered; bus side NOT connected yet\n",
           (unsigned long)m->reads, (unsigned long)m->writes);
    printf("         `memcard test` = destructive self-test (pattern, ECC, timing)\n");
}
