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
#include "hardware/dma.h"
#include "hardware/sync.h"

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
            /* Interrupts held back: the card's own time, not that of a task
             * switch in the middle (the bus side runs above FreeRTOS). */
            const uint32_t ps = save_and_disable_interrupts();
            uint32_t t0 = DWT_CYCCNT;
            nd_memcard_mem_write(m, a, (uint16_t)i);
            uint32_t t1 = DWT_CYCCNT;
            r = nd_memcard_mem_read(m, a);
            uint32_t t2 = DWT_CYCCNT;
            restore_interrupts(ps);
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

    /* 4. time one word by the chip's DMA, no processor in the path: the address
     *    is written to a channel, the channel reads PSRAM. That is what an
     *    answer to the ND-100 made by PIO and DMA alone would wait for. The
     *    figure includes this code's own look at "done" (some cycles). */
    {
        static volatile uint16_t got;
        const int          ch   = dma_claim_unused_channel(false);
        uint32_t           seed = 0x7654321u, max = 0u, over = 0u;
        uint64_t           sum  = 0u;
        const uint32_t     n    = 200000u;

        if (ch < 0)
            printf("  no free DMA channel: DMA read not timed\n");
        else
        {
            dma_channel_config c = dma_channel_get_default_config((uint)ch);

            channel_config_set_transfer_data_size(&c, DMA_SIZE_16);
            channel_config_set_read_increment(&c, false);
            channel_config_set_high_priority(&c, true);
            dma_channel_configure((uint)ch, &c, &got, g_mc_data, 1u, false);
            for (i = 0; i < n; i++)
            {
                const uint32_t a  = xorshift(&seed) % words;
                const uint32_t ps = save_and_disable_interrupts();
                uint32_t       t0 = DWT_CYCCNT, t1;

                dma_hw->ch[ch].al3_read_addr_trig = (uintptr_t)&g_mc_data[a];
                while (dma_hw->ch[ch].ctrl_trig & DMA_CH0_CTRL_TRIG_BUSY_BITS)
                {
                }
                t1 = DWT_CYCCNT - t0;
                restore_interrupts(ps);
                expect(got == g_mc_data[a], "DMA reads the word the processor sees");
                if (t1 > max) max = t1;
                if (t1 > hz / 1000000u) over++;
                sum += t1;
                if ((i & 0x3FFFu) == 0x3FFFu)
                    vTaskDelay(1);
            }
            dma_channel_unclaim((uint)ch);
            printf("  DMA read  : avg %lu ns, worst %lu ns, %lu of %lu over 1 us\n",
                   (unsigned long)(sum * 1000000000ull / hz / n),
                   (unsigned long)((uint64_t)max * 1000000000ull / hz),
                   (unsigned long)over, (unsigned long)n);
        }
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
        if (nd_memcard_cfg_ok(m))
        {
            self_test(m);
            return;
        }
        /* Not in the running configuration, so not on the bus either: test
         * the PSRAM as one card of its full size, then switch it off again. */
        nd_memcard_init(m, NULL, NULL, nd_memcard_psram_store(), 0u,
                        (uint16_t)(NDM_MEMCARD_WORDS / ND_MEMCARD_UNIT_WORDS));
        self_test(m);
        nd_memcard_set_switches(m, 0u, 0u);
        return;
    }
    printf("memcard: LL %o UL %o (%s), %lu words in PSRAM, ECCR %o, error lamp %s\n",
           m->ll_units, nd_memcard_ul_units(m), nd_memcard_cfg_ok(m) ? "valid" : "OFF",
           (unsigned long)NDM_MEMCARD_WORDS, m->eccr, m->err_lamp ? "ON" : "off");
    printf("         %lu reads, %lu writes answered; bus side NOT connected yet\n",
           (unsigned long)m->reads, (unsigned long)m->writes);
    printf("         `memcard test` = destructive self-test (pattern, ECC, timing)\n");
}
