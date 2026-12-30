/**************************************************************************
** ND DEVICE REGISTRY - see nd_devices.h.                                 **
**                                                                        **
** Owns the NDDeviceCore instances and their backends, and dispatches      **
** decoded bus cycles to whichever core claims the address. Registered:     **
**   - line printer (thumbwheel 0, base 0430, ident 03, level 10) on the    **
**     nd_char seam, backed by a "paper" sink that logs each printed byte.   **
**   - floppy DMA controller (thumbwheel 0, base 01560, ident 021, level    **
**     11), a real bus master: it drives the shared nd_dma_engine (over the  **
**     virtual ND memory) and the shared nd_storage_queue (over ndm_media -  **
**     the attached /floppy image). Present only in a FAT build.            **
**                                                                        **
** Dispatch is a LINQ-free scan of a small table; each entry carries the     **
** device's logger class + unit so responses are tagged correctly.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/time.h"          /* time_us_64 - the hal tick counter */

#include "nd_device.h"
#include "nd_char.h"
#include "nd_bus_hal.h"
#include "nd_lineprinter.h"
#include "nd_terminal.h"             /* async terminal core (rx L12 / tx L10) */
#include "nd_terminal_backend.h"     /* console-multiplexed rx/tx bridge (core 0) */
#include "nd_devices.h"
#include "nd_dev_lock.h"           /* between core 1 (bus) and core 0 (disc side) */
#include "nd_core1_bridge.h"   /* char-out + storage marshalled to core 0 (Phase D) */
#include "nd_watchpoint.h"     /* task #4: self-hosted DWT write-watchpoint */
#include "nd_master_clear.h"   /* BMCL: drop queued work, reset every device */
#include "ndm_config.h"        /* which devices, which thumbwheels, memory card */
#include "ndm_config_fw.h"     /* the configuration this boot runs with */

#if NDM_ENABLE_FAT
#include "nd_dma.h"
#include "nd_storage.h"
#include "nd_floppy_dma.h"
#include "nd_smd.h"
#include "nd_winchester.h"
#include "nd_scsi.h"
#include "nd_scsi_disc.h"
#include "nd_scsi_tape.h"
#include "nd_hdlc.h"
#include "nd_hdlc_backend.h"     /* its frames, to and from the ESP32 link on core 0 */
#include "nd_ndmem.h"
#include "ndm_media.h"
#if NDM_DMA_VIA_PINS
#if NDM_BUS_PIO
#include "nd_bus_pio.h"          /* route device DMA to the real bus pins (PIO engine) */
#else
#include "nd_bus_gpio.h"         /* route device DMA to the real bus pins */
#endif
#endif
#if NDM_DMA_VIA_MASTER
#include "nd_bus_master_hal.h"   /* route device DMA through the real bus master */
#endif
#endif

/* The PC tests have none of these, and then PICO_PSRAM_SIZE_BYTES is not set. */
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico/stdlib.h"              /* PICO_PSRAM_SIZE_BYTES, from the board header */
#include "pico/platform/sections.h"   /* __uninitialized_psram */
#include "hardware/psram.h"           /* psram_is_available */
#endif

#if NDM_ENABLE_MEMCARD
#include "nd_memcard.h"
#include "nd_memcard_psram.h"    /* the card's words in PSRAM */
#endif

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
/* The memory card's only IOX cycle is the ECCR write; the logger has no
 * memory class, so it is tagged as a plain bus event. */
#define MEMCARD_DEVCLASS NDM_DEV_BUS
#define LP_DEVCLASS      NDM_DEV_LINEPRINTER
#define FLOPPY_DEVCLASS  NDM_DEV_FLOPPY
#define SMD_DEVCLASS     NDM_DEV_SMD
#define SCSI_DEVCLASS    NDM_DEV_SCSI
#define TERM_DEVCLASS    NDM_DEV_TERMINAL
#define HDLC_DEVCLASS    NDM_DEV_HDLC
#define WD_DEVCLASS      NDM_DEV_WINCHESTER
#else
#define LP_DEVCLASS      5u        /* mirrors ndm_dev_class ordering */
#define FLOPPY_DEVCLASS  1u
#define SMD_DEVCLASS     2u
#define SCSI_DEVCLASS    3u
#define TERM_DEVCLASS    4u
#define HDLC_DEVCLASS    7u
#define WD_DEVCLASS      10u
#define MEMCARD_DEVCLASS 0u
#endif

/* Controller instances this firmware has room for (static, SRAM).
 * SMD: one controller, which always carries its 4 drive units. Measured in the
 * lokiram build: one nd_smd is 8552 bytes whatever the number of units (the
 * formatted-track table 4160, the block buffer 2048, the compare buffer 2048,
 * the rest about 300), so each further controller would cost that again.
 * Ronny: one controller is the normal case. A configuration naming a second
 * one is told so at boot (nd_devices_can_build) and that one is left out. */
#define NDM_FLOPPY_MAX 2
#define NDM_SMD_MAX    1
#define NDM_WD_MAX     1         /* with its 2 drives; 8.6 KB, like an SMD */
#define NDM_HDLC_MAX   2         /* a machine has 0 to 2 (Ronny); NDM_HDLC_CHANNELS */

#define NDM_SCSI_MAX   1
#define NDM_SCSI_DISCS 4         /* drives; 7 IDs are free on the SCSI bus */
#define NDM_SCSI_TAPES 1

/* Terminals + line printer + floppy controllers + SMD controllers + HDLC
 * controllers + SCSI controllers + winchester controllers + memory card. */
#define ND_MAX_DEVICES (NDM_TERM_LINES + 1 + NDM_FLOPPY_MAX + NDM_SMD_MAX + NDM_HDLC_MAX + \
                        NDM_SCSI_MAX + NDM_WD_MAX + 1)

/* One registered device + how to tag its events. */
typedef struct
{
    nd_device *dev;
    uint8_t    dev_type;   /* ndm_dev_class for the logger */
    uint8_t    unit;
} dev_entry;

static dev_entry g_devs[ND_MAX_DEVICES];
static int       g_dev_count = 0;

/* HANG LOCATOR sub-stage for nd_devices_tick(): which step core 1 is in.
 * Read via nd_devices_tick_stage() when the heartbeat freezes. Encoded:
 *   1000+i = ticking device i's vtable       1100 = paper char queue tick
 *   1200   = terminal char queue tick        1300 = DMA drain loop
 *   1400   = storage queue tick              1500 = HDLC frames
 *   1999   = tick returning */
static volatile uint32_t g_dev_stage = 0;
#define DEV_STAGE(n) (g_dev_stage = (uint32_t)(n))

/* Where the round is: 0..g_dev_count-1 = tick that device, then the STEP_*
 * pieces (nd_devices_tick_step). Core 1 only. */
static int g_step = 0;

uint32_t nd_devices_tick_stage(void)
{
    return g_dev_stage;
}

/* ====================================================================== *
 *  CORRUPTION GUARD (task #4)                                            *
 * ====================================================================== *
 * STATUS 2026-07-30: the corruption (GAP B, DMA-STORAGE-CONCURRENCY.md) does
 * NOT reproduce on the current FreeRTOS-SMP firmware. Three lines agree: the
 * DMA FIFO has only core-1 writers (can't be a race ON the FIFO); the host
 * enforcing test (NDDeviceCore test_multicontroller) is clean; and tens of
 * millions of tight `stress` iterations on the board left the guard clean and
 * the watchpoint silent. It was almost certainly a bare-metal-era layout
 * artifact the 2026-07-19 core-1-task pivot closed. This scaffolding is KEPT as
 * a cheap, `guard off`-toggleable REGRESSION TRIPWIRE (the passive DWT
 * watchpoint below costs nothing and latches a future writer's PC for free) -
 * it is no longer an active hunt. Do not "clean it up" without re-reading that.
 *
 * The bus loop hung, faulting on a corrupted g_devs[].dev->vt (bare-metal)
 * and a corrupted g_dma_engine (SMP). Those pointers are INVARIANT after init,
 * so we snapshot them and re-verify every loop stage. On the FIRST mismatch we
 * LATCH what/expected/got and stop - the loop then skips dispatch/tick so the
 * board survives (no lockup) and `info` can report the capture. 'got' often
 * hints at the writer (a byte value, a bus address, an SPSC index...). */
static void       *g_expect_dev[ND_MAX_DEVICES];
static const void *g_expect_vt [ND_MAX_DEVICES];
#if NDM_ENABLE_FAT
static const void *g_expect_dma_hal = NULL;
#endif
/* Extra sentinels: if the corruptor is a broad wild write it may clobber these
 * too (placement is not guaranteed adjacent, but it is a cheap extra net). */
static volatile uint32_t g_guard_lo = 0xAA5511EEu;
static volatile uint32_t g_guard_hi = 0xEE1155AAu;

static volatile uint32_t g_guard_code   = 0;   /* 0 ok; see codes below       */
static volatile uint32_t g_guard_expect = 0;
static volatile uint32_t g_guard_got    = 0;
static volatile int      g_guard_idx    = -1;
/* guard_capture() + nd_devices_check_integrity() are DEFINED below, after
 * g_dma_engine is declared (they read its invariant .hal). */

/* ====================================================================== *
 *  Line printer + its "paper" character backend                          *
 * ====================================================================== */

typedef struct
{
    bool     busy;
    uint8_t  last;
    uint32_t count;
} paper_ctx;

static paper_ctx g_paper;

static bool paper_start(void *ctx, nd_char_request *req)
{
    paper_ctx *p = (paper_ctx *)ctx;
    if (p->busy)
        return false;
    if (req->op == ND_CHAR_PUT)
        p->busy = true;
    return true;
}

static bool paper_poll(void *ctx, nd_char_request *req)
{
    paper_ctx *p = (paper_ctx *)ctx;

    if (req->op == ND_CHAR_PUT)
    {
        p->last = req->value;
        p->count++;
#if NDM_ENABLE_DEBUG
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, LP_DEVCLASS, req->channel, 0,
                     (uint32_t)req->value);
#endif
        /* Runs on core 1 (Phase D): NO printf here. Hand the byte to core 0,
         * which prints it (nd_core1_bridge_service). */
        nd_core1_bridge_char_out(LP_DEVCLASS, req->channel, req->value);
        req->error = false;
    }
    else
    {
        req->have_byte = false;
        req->value_in  = -1;
    }
    req->done = true;
    p->busy   = false;
    return true;
}

static bool paper_busy(void *ctx)
{
    return ((paper_ctx *)ctx)->busy;
}

static const nd_char_dev g_paper_dev = {
    paper_start, paper_poll, paper_busy, NULL, NULL, &g_paper
};

/* Bus services the cores may call OUT to (irq_set NULL: poll interrupt_bits). */
static uint64_t hal_ticks(void *ctx)
{
    (void)ctx;
    /* One tick is one ND-100 instruction, 527.5 a ms (nd_bus_hal.h, nd100x). */
    /* No division: a 64-bit one is a library call in the flash, and this is asked
     * with the device lock held. 34570 / 65536 = 0.52750. */
    return (time_us_64() * 34570u) >> 16;
}

/* Designated init: only .ticks is used (irq_set NULL: poll interrupt_bits; no
 * DMA on this HAL; .trace NULL: tracing off). Designated so a new nd_bus_hal
 * field never silently leaves a positional slot uninitialised. */
static const nd_bus_hal g_hal = {
    /* The bus side is another core and comes in the middle of a tick(). */
    .lock   = nd_dev_lock,
    .unlock = nd_dev_unlock,
    .ticks = hal_ticks
};

static nd_char_queue  g_paper_q;
static nd_lineprinter g_lp;

/* ====================================================================== *
 *  Terminals (console 0300 + group lines 0310/0320/0330)                 *
 * ====================================================================== *
 * Each terminal has its OWN nd_char_queue, all on the one terminal       *
 * backend: a line whose output is held back (a network client that has   *
 * not caught up) must not block the other lines' bytes. Each line gets a  *
 * distinct channel (0..N-1) from its thumbwheel (decode note below). */
static nd_char_queue g_term_q[NDM_TERM_LINES];
static nd_terminal   g_terms[NDM_TERM_LINES];
static int8_t        g_term_tw[NDM_TERM_LINES];   /* -1 = line not in use */

int nd_devices_term_tw(uint8_t line)
{
    return (line < NDM_TERM_LINES) ? (int)g_term_tw[line] : -1;
}

uint16_t nd_devices_term_iox(uint8_t line)
{
    if (line >= NDM_TERM_LINES || g_term_tw[line] < 0)
        return 0u;
    return (uint16_t)g_terms[line].base.start_address;   /* what the core decodes */
}

/* ====================================================================== *
 *  Floppy DMA controller + its storage backend (FAT only)                *
 * ====================================================================== */

#if NDM_ENABLE_FAT

/* The nd_storage backend is the CROSS-CORE BRIDGE (nd_core1_bridge): the floppy
 * runs on core 1, but ndm_media_read/write are FatFs/SD = core 0 only, so
 * start/poll marshal the block op to a core-0 service. (info() = SRAM-only
 * ndm_media lookups, so it stays synchronous - handled inside the bridge.) */

/* ONE shared DMA engine (single bus master). Each block controller gets its OWN
 * nd_storage_queue bound to a controller-specific bridge backend, so a storage
 * request routes to the right image. The bridge has one request slot per
 * controller, so a busy controller never stops another from starting; core 0
 * still works the one SD/FatFs stack one op at a time, in arrival order. */
static nd_dma_engine    g_dma_engine;
static nd_storage_queue g_floppy_q[NDM_FLOPPY_MAX];
static nd_floppy_dma    g_floppy[NDM_FLOPPY_MAX];
static uint8_t          g_floppy_tw[NDM_FLOPPY_MAX];
static int              g_floppy_n;
static nd_storage_queue g_smd_q[NDM_SMD_MAX];
static nd_smd           g_smd[NDM_SMD_MAX];
static int              g_smd_n;
static nd_storage_queue g_wd_q[NDM_WD_MAX];
static nd_winchester    g_wd[NDM_WD_MAX];
static int              g_wd_n;

/* SCSI: one controller with its drives. A SCSI ID has a drive when the
 * configuration names an image for it; the image may be taken out and put back
 * (the drive is then "not ready"), but a drive does not come and go. */
static nd_storage_queue g_scsi_q[NDM_SCSI_MAX];
static nd_scsi          g_scsi[NDM_SCSI_MAX];
static int              g_scsi_n;
static nd_scsi_disc     g_scsi_disc[NDM_SCSI_DISCS];
static uint8_t          g_scsi_disc_tw[NDM_SCSI_DISCS];
static int              g_scsi_disc_n;
static nd_scsi_tape     g_scsi_tape[NDM_SCSI_TAPES];
static uint8_t          g_scsi_tape_tw[NDM_SCSI_TAPES];
static int              g_scsi_tape_n;

/* The storage of each controller, but an image of the wrong kind (a tape image in
 * a disc drive, a disc image in the tape drive) counts as no image at all: the
 * tape drive would write over the disc. Bit n = SCSI ID n. */
static nd_storage_dev        g_scsi_dev[NDM_SCSI_MAX];
static const nd_storage_dev *g_scsi_dev_below;
static volatile uint8_t      g_scsi_wrong_image;

static bool scsi_info(void *ctx, uint8_t unit, uint64_t *size, bool *read_only, bool *attached)
{
    const bool known = g_scsi_dev_below->info(ctx, unit, size, read_only, attached);

    if (attached != NULL && (g_scsi_wrong_image & (1u << unit)) != 0u)
        *attached = false;
    return known;
}

/* What the discs' READ BUFFER and WRITE BUFFER commands use, and nothing else:
 * big and seldom needed, so in PSRAM. Only the processor reads and writes it. */
#if defined(PICO_PSRAM_SIZE_BYTES) && (PICO_PSRAM_SIZE_BYTES > 0)
static uint8_t __uninitialized_psram("ndmscsi")
    g_scsi_buffer[NDM_SCSI_DISCS][ND_SCSI_DISC_BUFFER_BYTES];
static uint8_t __uninitialized_psram("ndmscsi")
    g_scsi_tape_buffer[NDM_SCSI_TAPES][ND_SCSI_TAPE_BUFFER_BYTES];
#define SCSI_BUFFERS_THERE() psram_is_available()
#else
static uint8_t g_scsi_buffer[NDM_SCSI_DISCS][ND_SCSI_DISC_BUFFER_BYTES];
static uint8_t g_scsi_tape_buffer[NDM_SCSI_TAPES][ND_SCSI_TAPE_BUFFER_BYTES];
#define SCSI_BUFFERS_THERE() true
#endif

/* HDLC: channel n is the n-th one configured. Its receive and transmit lists
 * and frames move over the one DMA engine like the discs' blocks. */
_Static_assert(NDM_HDLC_MAX == NDM_HDLC_CHANNELS, "a frame ring for each HDLC controller");
static nd_hdlc          g_hdlc[NDM_HDLC_MAX];
static int              g_hdlc_n;

const struct nd_hdlc *nd_devices_hdlc(uint8_t ch)
{
    return ((int)ch < g_hdlc_n) ? &g_hdlc[ch] : NULL;
}
#else
const struct nd_hdlc *nd_devices_hdlc(uint8_t ch)
{
    (void)ch;
    return NULL;
}
#endif /* NDM_ENABLE_FAT */

/* ====================================================================== *
 *  Memory card (NDM_ENABLE_MEMCARD): 1M words in PSRAM, ECCR at 100115   *
 * ====================================================================== */
#if !NDM_ENABLE_MEMCARD
uint32_t nd_devices_ram_uses(void)
{
    return 0u;
}
#endif
#if NDM_ENABLE_MEMCARD
static nd_memcard g_memcard;

nd_memcard *nd_devices_memcard(void)
{
    return &g_memcard;
}

/* Two counters read one after the other without the lock: only asked whether the
 * sum changes. */
uint32_t nd_devices_ram_uses(void)
{
    return g_memcard.reads + g_memcard.writes;
}

#if NDM_ENABLE_FAT
/* The card seen by the DMA engine: words of a transfer that lie in LOKI's own
 * memory are read and written here and never go on the ND bus. A card cannot
 * answer itself there: it is the bus master of that cycle. */
static bool own_claims(void *ctx, uint32_t address)
{
    return nd_memcard_claims_mem((const nd_memcard *)ctx, address);
}

static uint16_t own_read(void *ctx, uint32_t address)
{
    const uint32_t was  = nd_ram_lock();
    const uint16_t data = nd_memcard_mem_read((nd_memcard *)ctx, address).data;

    nd_ram_unlock(was);
    return data;
}

static void own_write(void *ctx, uint32_t address, uint16_t data)
{
    const uint32_t was = nd_ram_lock();

    nd_memcard_mem_write((nd_memcard *)ctx, address, data);
    nd_ram_unlock(was);
}

static const nd_dma_local g_own_memory = { own_claims, own_read, own_write, &g_memcard };
#endif
#else
struct nd_memcard *nd_devices_memcard(void)
{
    return NULL;   /* the card is not built in */
}
#endif

/* --- corruption guard implementation (see the state block up top) ------- */

/* Snapshot the invariants. Call AFTER all devices are registered. */
static void guard_capture(void)
{
    int i;
    for (i = 0; i < g_dev_count; i++)
    {
        g_expect_dev[i] = (void *)g_devs[i].dev;
        g_expect_vt[i]  = (const void *)g_devs[i].dev->vt;
    }
#if NDM_ENABLE_FAT
    g_expect_dma_hal = (const void *)g_dma_engine.hal;
#endif
    g_guard_code = 0;
    g_guard_idx  = -1;
}

/* Verify the invariants. Returns 0 if intact, else a latched non-zero code:
 *   1000+i = g_devs[i].dev pointer changed
 *   2000+i = g_devs[i].dev->vt pointer changed
 *   3000   = g_dma_engine.hal changed
 *   4000   = a sentinel word changed
 * Latches the first failure (expect/got/idx) so it survives the hang. */
static uint32_t guard_check_common(void)
{
    if (g_guard_code != 0)
        return g_guard_code;                /* already tripped - keep the first */

    if (g_guard_lo != 0xAA5511EEu || g_guard_hi != 0xEE1155AAu)
    {
        g_guard_code   = 4000u;
        g_guard_expect = 0xAA5511EEu;
        g_guard_got    = g_guard_lo;
        return g_guard_code;
    }
#if NDM_ENABLE_FAT
    if ((const void *)g_dma_engine.hal != g_expect_dma_hal)
    {
        g_guard_code   = 3000u;
        g_guard_expect = (uint32_t)(uintptr_t)g_expect_dma_hal;
        g_guard_got    = (uint32_t)(uintptr_t)g_dma_engine.hal;
        return g_guard_code;
    }
#endif
    return 0;
}

static uint32_t guard_check_dev(int i)
{
    if ((void *)g_devs[i].dev != g_expect_dev[i])
    {
        g_guard_code   = 1000u + (uint32_t)i;
        g_guard_expect = (uint32_t)(uintptr_t)g_expect_dev[i];
        g_guard_got    = (uint32_t)(uintptr_t)g_devs[i].dev;
        g_guard_idx    = i;
        return g_guard_code;                /* dev ptr bad - do NOT deref it */
    }
    if ((const void *)g_devs[i].dev->vt != g_expect_vt[i])
    {
        g_guard_code   = 2000u + (uint32_t)i;
        g_guard_expect = (uint32_t)(uintptr_t)g_expect_vt[i];
        g_guard_got    = (uint32_t)(uintptr_t)g_devs[i].dev->vt;
        g_guard_idx    = i;
        return g_guard_code;
    }
    return 0;
}

uint32_t nd_devices_check_integrity(void)
{
    uint32_t code = guard_check_common();
    int      i;

    for (i = 0; i < g_dev_count && code == 0; i++)
        code = guard_check_dev(i);
    return code;
}

/* The device the next nd_devices_tick_step() calls, so every device is checked
 * right before its tick and all of them once a round. */
uint32_t nd_devices_check_integrity_step(void)
{
    uint32_t code = guard_check_common();

    if (code == 0 && g_step < g_dev_count)
        code = guard_check_dev(g_step);
    return code;
}

void nd_devices_guard_detail(uint32_t *code, uint32_t *expect, uint32_t *got, int *idx)
{
    if (code)   *code   = g_guard_code;
    if (expect) *expect = g_guard_expect;
    if (got)    *got    = g_guard_got;
    if (idx)    *idx    = g_guard_idx;
}

/* ====================================================================== *
 *  Registry                                                              *
 * ====================================================================== */

static bool g_lp_used;
#if NDM_ENABLE_MEMCARD
static bool g_memcard_used;
#endif

/* Which controller has an IOX address: one look, however many there are. The IOX
 * instruction reaches 2048 addresses; IOXT also those above, where few devices
 * are (the memory card's ECCR), found one by one. 0 = nobody, else index + 1. */
#define IOX_TABLE 2048u
static uint8_t g_dev_at[IOX_TABLE];
_Static_assert(ND_MAX_DEVICES < 255, "device index in a byte");

static nd_device *dev_at(uint32_t address, int *index)
{
    int i;

    if (address < IOX_TABLE)
    {
        i = (int)g_dev_at[address] - 1;
        if (i < 0)
            return NULL;
    }
    else
    {
        for (i = 0; i < g_dev_count && !nd_device_claims(g_devs[i].dev, address); i++)
            ;
        if (i == g_dev_count)
            return NULL;
    }
    if (index != NULL)
        *index = i;
    return g_devs[i].dev;
}

static void add_dev(nd_device *dev, uint8_t type, uint8_t unit)
{
    uint32_t a;

    /* The first one configured keeps an address that two of them have. */
    for (a = dev->start_address; a <= dev->end_address && a < IOX_TABLE; a++)
        if (g_dev_at[a] == 0u)
            g_dev_at[a] = (uint8_t)(g_dev_count + 1);
    g_devs[g_dev_count].dev      = dev;
    g_devs[g_dev_count].dev_type = type;
    g_devs[g_dev_count].unit     = unit;
    g_dev_count++;
}

/* What of `c` this firmware cannot build, as one message, or NULL. The
 * configuration itself allows more (see ndm_config.c); the limits here are
 * the static objects in this file and what is compiled in. */
const char *nd_devices_can_build(const ndm_config *c)
{
    static char msg[160];
    unsigned i, terms = 0u, lps = 0u, floppies = 0u, smds = 0u, hdlcs = 0u, scsis = 0u, wds = 0u;

    msg[0] = '\0';
    for (i = 0u; i < c->dev_count; i++)
    {
        switch ((ndm_kind)c->dev[i].kind)
        {
        case NDM_KIND_TERMINAL:    terms++;    break;
        case NDM_KIND_LINEPRINTER: lps++;      break;
        case NDM_KIND_FLOPPY:      floppies++; break;
        case NDM_KIND_SMD:         smds++;     break;
        case NDM_KIND_HDLC:        hdlcs++;    break;
        case NDM_KIND_SCSI:        scsis++;    break;
        case NDM_KIND_TAPE400:
            snprintf(msg, sizeof(msg), "no tape reader in this firmware (left out)");
            break;
        case NDM_KIND_WINCHESTER:  wds++;      break;
        default:
            break;
        }
    }
    if (terms > NDM_TERM_LINES)
        snprintf(msg, sizeof(msg), "%u terminals configured, this firmware has %u lines "
                 "(the rest are left out)", terms, (unsigned)NDM_TERM_LINES);
    if (lps > 1u)
        snprintf(msg, sizeof(msg), "one line printer only (the second is left out)");
#if NDM_ENABLE_FAT
    if (floppies > NDM_FLOPPY_MAX || smds > NDM_SMD_MAX || hdlcs > NDM_HDLC_MAX ||
        scsis > NDM_SCSI_MAX || wds > NDM_WD_MAX)
        snprintf(msg, sizeof(msg), "room for %u floppy, %u SMD, %u winchester, %u SCSI and %u HDLC "
                 "controllers (the rest are left out)", NDM_FLOPPY_MAX, NDM_SMD_MAX, NDM_WD_MAX,
                 NDM_SCSI_MAX, NDM_HDLC_MAX);
    if (scsis > 0u)
    {
        unsigned drives = 0u, tapes = 0u;

        for (i = 0u; i < c->img_count; i++)
            if (c->img[i].kind == (uint8_t)NDM_KIND_SCSI)
            {
                if (nd_devices_scsi_kind_of(c->img[i].path) == ND_SCSI_DRIVE_TAPE)
                    tapes++;
                else
                    drives++;
            }
        if (drives > NDM_SCSI_DISCS || tapes > NDM_SCSI_TAPES)
            snprintf(msg, sizeof(msg), "%u discs and %u tapes on SCSI, this firmware has room for "
                     "%u and %u (the rest are left out)", drives, tapes,
                     (unsigned)NDM_SCSI_DISCS, (unsigned)NDM_SCSI_TAPES);
        if (!SCSI_BUFFERS_THERE())
            snprintf(msg, sizeof(msg), "no PSRAM: no SCSI controller");
    }
#else
    if (hdlcs > 0u)
        snprintf(msg, sizeof(msg), "no HDLC controllers in this firmware (no SD card support)");
    if (floppies + smds + scsis + wds > 0u)
        snprintf(msg, sizeof(msg), "no disc controllers in this firmware (no SD card support)");
#endif
#if NDM_ENABLE_MEMCARD
    if (c->mem_on && c->mem_size > NDM_MEMCARD_WORDS)
        snprintf(msg, sizeof(msg), "memory %lo words is more than the PSRAM holds (%lo); "
                 "no memory card", (unsigned long)c->mem_size, (unsigned long)NDM_MEMCARD_WORDS);
#else
    if (c->mem_on)
        snprintf(msg, sizeof(msg), "no memory card in this firmware (build with NDM_ENABLE_MEMCARD)");
#endif
    return (msg[0] != '\0') ? msg : NULL;
}

const char *nd_devices_room(void)
{
    static char text[120];

#if NDM_ENABLE_FAT
    snprintf(text, sizeof text, "%u terminals, 1 line printer, %u floppy, %u SMD, %u winchester, %u SCSI, %u HDLC",
             (unsigned)NDM_TERM_LINES, NDM_FLOPPY_MAX, NDM_SMD_MAX, NDM_WD_MAX, NDM_SCSI_MAX, NDM_HDLC_MAX);
#else
    snprintf(text, sizeof text, "%u terminals, 1 line printer", (unsigned)NDM_TERM_LINES);
#endif
    return text;
}

void nd_devices_init(void)
{
    nd_dev_lock_init();
    g_dev_count = 0;
    memset(g_dev_at, 0, sizeof g_dev_at);
    memset(&g_paper, 0, sizeof g_paper);

    const ndm_config *cfg = ndm_config_running();
    unsigned          di;
    int               term_lines = 0;

    g_lp_used = false;
#if NDM_ENABLE_FAT
    g_floppy_n = 0;
    g_smd_n    = 0;
    g_wd_n     = 0;
    g_scsi_n   = 0;
    g_scsi_disc_n = 0;
    g_scsi_tape_n = 0;
    g_scsi_wrong_image = 0u;
    g_hdlc_n   = 0;
    nd_hdlc_backend_init();
#endif
#if NDM_ENABLE_MEMCARD
    g_memcard_used = false;
#endif

    /* Every configured device that this firmware can build, in the order the
     * configuration lists them. nd_devices_can_build() says beforehand which
     * ones it cannot (the `config` command prints that). */
    nd_char_queue_init(&g_paper_q, &g_paper_dev);
    nd_terminal_backend_init();
    {
        int i;
        for (i = 0; i < NDM_TERM_LINES; i++)
        {
            g_term_tw[i] = -1;
            nd_char_queue_init(&g_term_q[i], nd_terminal_backend_dev((uint8_t)i));
        }
    }
#if NDM_ENABLE_FAT
    /* Virtual ND memory + the one DMA engine all block controllers share. */
    nd_ndmem_init();
#if NDM_DMA_VIA_PINS
    /* The real thing: each DMA word is a bus-master cycle on the ND-100 bus
     * (BREQ, grant, address, data) into the machine's own memory, run by the
     * real-pins backend: in PIO (nd_bus_engine.pio), or by the gpio backend
     * from nd_bus_gpio_poll(). nd_ndmem is not involved. */
#if NDM_BUS_PIO
    nd_dma_engine_init(&g_dma_engine, nd_bus_pio_dma_hal(), NULL);
#else
    nd_dma_engine_init(&g_dma_engine, nd_bus_gpio_dma_hal(), NULL);
#endif
#elif NDM_DMA_VIA_MASTER
    /* Route each DMA word through the real nd_bus_master request/grant/data
     * handshake (against a virtual BCU over the same nd_ndmem window). Default
     * OFF: the plain nd_ndmem_dma_hal is the proven same-tick path. */
    nd_bus_master_hal_init();
    nd_dma_engine_init(&g_dma_engine, nd_bus_master_hal_get(), NULL);
#else
    nd_dma_engine_init(&g_dma_engine, nd_ndmem_dma_hal(), NULL);
#endif
#endif

    for (di = 0u; di < cfg->dev_count && g_dev_count < ND_MAX_DEVICES; di++)
    {
        uint8_t tw = cfg->dev[di].tw;

        switch ((ndm_kind)cfg->dev[di].kind)
        {
        case NDM_KIND_LINEPRINTER:
            /* One paper backend: one line printer (can_build refuses a second). */
            if (g_lp_used)
                break;
            if (nd_lineprinter_init(&g_lp, tw, &g_hal, NULL, &g_paper_q))
            {
                add_dev(nd_lineprinter_device(&g_lp), LP_DEVCLASS, g_lp.channel);
                g_lp_used = true;
            }
            break;

        case NDM_KIND_TERMINAL:
            /* Lines are given out in configuration order: line n is port n+1
             * on the ESP32 and `connect n+1` on the console. */
            if (term_lines >= NDM_TERM_LINES)
                break;
            if (nd_terminal_init(&g_terms[term_lines], tw, &g_hal, NULL, &g_term_q[term_lines]))
            {
                add_dev(nd_terminal_device(&g_terms[term_lines]), TERM_DEVCLASS,
                        (uint8_t)term_lines);
                g_term_tw[term_lines] = (int8_t)tw;
                term_lines++;
            }
            break;

#if NDM_ENABLE_FAT
        case NDM_KIND_FLOPPY:
        {
            int slot = ndm_media_slot("floppy", tw);
            if (g_floppy_n >= NDM_FLOPPY_MAX || slot < 0)
                break;
            nd_storage_queue_init(&g_floppy_q[g_floppy_n],
                                  nd_core1_bridge_storage_dev((uint8_t)slot));
            if (nd_floppy_dma_init(&g_floppy[g_floppy_n], tw, &g_hal, NULL,
                                   &g_dma_engine, &g_floppy_q[g_floppy_n]))
            {
                add_dev(nd_floppy_dma_device(&g_floppy[g_floppy_n]), FLOPPY_DEVCLASS, tw);
                g_floppy_tw[g_floppy_n] = tw;
                g_floppy_n++;
            }
            break;
        }

        case NDM_KIND_SMD:
        {
            /* Each SMD has its own storage queue on its own media slot, but all
             * share the one DMA engine (the single bus master, FIFO order). */
            int slot = ndm_media_slot("smd", tw);
            if (g_smd_n >= NDM_SMD_MAX || slot < 0)
                break;
            nd_storage_queue_init(&g_smd_q[g_smd_n],
                                  nd_core1_bridge_storage_dev((uint8_t)slot));
            if (nd_smd_init(&g_smd[g_smd_n], tw, &g_hal, NULL,
                            &g_dma_engine, &g_smd_q[g_smd_n]))
            {
                add_dev(nd_smd_device(&g_smd[g_smd_n]), SMD_DEVCLASS, tw);
                g_smd_n++;
            }
            break;
        }

        case NDM_KIND_WINCHESTER:
        {
            const int slot = ndm_media_slot("wd", tw);
            if (g_wd_n >= NDM_WD_MAX || slot < 0)
                break;
            nd_storage_queue_init(&g_wd_q[g_wd_n], nd_core1_bridge_storage_dev((uint8_t)slot));
            if (nd_winchester_init(&g_wd[g_wd_n], tw, &g_hal, NULL, &g_dma_engine, &g_wd_q[g_wd_n]))
            {
                add_dev(nd_winchester_device(&g_wd[g_wd_n]), WD_DEVCLASS, tw);
                g_wd_n++;
            }
            break;
        }

        case NDM_KIND_SCSI:
        {
            const int slot = ndm_media_slot("scsi", tw);
            uint8_t   id;

            if (g_scsi_n >= NDM_SCSI_MAX || slot < 0 || !SCSI_BUFFERS_THERE())
                break;
            g_scsi_dev_below = nd_core1_bridge_storage_dev((uint8_t)slot);
            if (g_scsi_dev_below == NULL)
                break;
            g_scsi_dev[g_scsi_n]      = *g_scsi_dev_below;
            g_scsi_dev[g_scsi_n].info = scsi_info;
            nd_storage_queue_init(&g_scsi_q[g_scsi_n], &g_scsi_dev[g_scsi_n]);
            if (!nd_scsi_init(&g_scsi[g_scsi_n], tw, &g_hal, NULL, &g_dma_engine))
                break;
            for (id = 0u; id < 7u; id++)
            {
                const nd_scsi_drive_kind kind =
                    nd_devices_scsi_kind_of(ndm_config_image(cfg, NDM_KIND_SCSI, tw, id));
                nd_scsi_disc *d = &g_scsi_disc[g_scsi_disc_n];
                nd_scsi_tape *t = &g_scsi_tape[g_scsi_tape_n];

                if (kind == ND_SCSI_DRIVE_TAPE && g_scsi_tape_n < NDM_SCSI_TAPES &&
                    nd_scsi_tape_init(t, &g_scsi[g_scsi_n].bus, id, &g_hal, NULL,
                                      &g_scsi_q[g_scsi_n], id,
                                      g_scsi_tape_buffer[g_scsi_tape_n]) &&
                    nd_scsi_connect(&g_scsi[g_scsi_n], &t->target))
                {
                    g_scsi_tape_tw[g_scsi_tape_n] = tw;
                    g_scsi_tape_n++;
                }
                if (kind != ND_SCSI_DRIVE_DISC || g_scsi_disc_n >= NDM_SCSI_DISCS)
                    continue;
                if (nd_scsi_disc_init(d, &g_scsi[g_scsi_n].bus, id, &g_hal, NULL,
                                      &g_scsi_q[g_scsi_n], id, g_scsi_buffer[g_scsi_disc_n]) &&
                    nd_scsi_connect(&g_scsi[g_scsi_n], &d->target))
                {
                    g_scsi_disc_tw[g_scsi_disc_n] = tw;
                    g_scsi_disc_n++;
                }
            }
            add_dev(&g_scsi[g_scsi_n].base, SCSI_DEVCLASS, tw);
            g_scsi_n++;
            break;
        }

        case NDM_KIND_HDLC:
            if (g_hdlc_n >= NDM_HDLC_MAX)
                break;
            if (nd_hdlc_init(&g_hdlc[g_hdlc_n], tw, &g_hal, NULL, &g_dma_engine,
                             nd_hdlc_backend_send, nd_hdlc_backend_ctx((uint8_t)g_hdlc_n)))
            {
                add_dev(nd_hdlc_device(&g_hdlc[g_hdlc_n]), HDLC_DEVCLASS, tw);
                nd_hdlc_backend_use((uint8_t)g_hdlc_n);
                g_hdlc_n++;
            }
            break;
#endif

        default:
            /* tape reader: no core wired in this firmware;
             * nd_devices_can_build() reports it. */
            break;
        }
    }

#if NDM_ENABLE_FAT
    /* ND's SCSI card has the floppy controller on it too, and its floppy half is
     * what the ND-100 starts a SCSI disc through (21560&). So floppy controller 0
     * and SCSI controller 0 work together, in whatever order they were built. The
     * start program knows only 144300, SCSI controller 0. */
    {
        bool scsi0 = false;
        int  i;

        for (i = 0; i < g_scsi_n; i++)
            scsi0 = scsi0 || g_scsi[i].base.start_address == 0144300u;
        for (i = 0; i < g_floppy_n; i++)
            nd_floppy_dma_set_scsi(&g_floppy[i], scsi0 && g_floppy_tw[i] == 0u);
    }
#endif

#if NDM_ENABLE_MEMCARD
    /* Memory card: where and how big comes from the configuration, in units
     * of 16K words. The ECCR at 100115 is its one IOX register; memory cycles
     * do not go through this table but through nds_mem_read/_write. Not registered when the configuration
     * has no memory or asks for more than the PSRAM holds. */
    if (cfg->mem_on && cfg->mem_size <= NDM_MEMCARD_WORDS && g_dev_count < ND_MAX_DEVICES)
    {
        nd_memcard_init(&g_memcard, &g_hal, NULL, nd_memcard_psram_store(),
                        (uint16_t)(cfg->mem_start / ND_MEMCARD_UNIT_WORDS),
                        (uint16_t)(cfg->mem_size / ND_MEMCARD_UNIT_WORDS));
        add_dev(&g_memcard.base, MEMCARD_DEVCLASS, 0u);
        g_memcard_used = true;
#if NDM_ENABLE_FAT
        nd_dma_engine_set_local(&g_dma_engine, &g_own_memory);
#endif
    }
#endif

    {
        const char *why = nd_devices_can_build(cfg);
        if (why != NULL)
            printf("devices: %s\r\n", why);
    }

    /* Snapshot invariants for the corruption guard - AFTER all devices exist. */
    guard_capture();

    /* Task #4: self-hosted DWT write-watchpoints. The hang is a bad vtable CALL
     * while ticking device 0 (dev-substage 1000), so watch BOTH words that make
     * that call fault: comp0 = the vtable pointer field (g_devs[0].dev->vt), and
     * comp1 = the device-pointer array slot (g_devs[0].dev). Self-test FIRST so a
     * later "0 hits" is trustworthy. Arm on THIS core (core 0); core 1 arms its
     * own per-core DWT at the top of busloop_task. */
    nd_wp_selftest();
    nd_wp_arm_write(0u, nd_devices_watch_vt_addr());
    nd_wp_arm_write(1u, nd_devices_watch_dev_addr());
}

/* Addresses of the two words the task-#4 DWT traps guard, exposed so the core-1
 * bus task can arm its own (per-core) DWT on the same targets.
 *
 * RE-TARGETED 2026-07-19: the earlier targets (device 0's vtable field + array
 * slot) proved SILENT under the repeated-floppytest race and the guard confirms
 * those pointers stay intact - so the hang is NOT a device-pointer clobber. The
 * race is in the FLOPPY DMA path (core 0's dbg_floppytest builds a command block
 * in nd_ndmem while core 1's DMA engine walks it). A hang there most plausibly
 * comes from a corrupt DMA-FIFO linkage, so watch the engine's private FIFO
 * pointers: comp0 = _head (the ACTIVE request the tick dereferences), comp1 =
 * _tail. Either going bad makes nd_dma_engine_tick() follow a wild pointer -
 * exactly a hardfault/hang - and the DWT latches the WRITER's PC.
 *
 * STATUS 2026-07-30: no hit under tens of millions of `stress` iterations (see
 * the CORRUPTION GUARD note above) - GAP B is believed resolved by the SMP
 * pivot. Left armed as a zero-cost regression tripwire, NOT an open hunt. */
#if NDM_ENABLE_FAT
void *nd_devices_watch_vt_addr(void)  { return (void *)&g_dma_engine._head; }
void *nd_devices_watch_dev_addr(void) { return (void *)&g_dma_engine._tail; }
#else
void *nd_devices_watch_vt_addr(void)  { return (void *)&g_devs[0].dev->vt; }
void *nd_devices_watch_dev_addr(void) { return (void *)&g_devs[0].dev; }
#endif

/* BUS SIDE AND DISC SIDE (Ronny, 2026-12-29: "we cannot hang a register read or
 * write or interrupt because a disk io is going on").
 *
 * Bus side, core 1: claims, read, write, ident, int_bits, dma_word and
 * master_clear below. With the PIO engine they run in its interrupt. They work
 * on the controllers' own data in SRAM: no message to the other core and no wait
 * for an answer. A register write is carried out at once too: the cores only
 * note what a command asks for (nd_bus_hal.h, lock). Only this side touches the
 * bus: it starts and takes every DMA word.
 *
 * Disc side, core 0: nd_devices_tick_step(), in the disc task (nd_busloop.c).
 * Only this side touches the storage and character queues and submits DMA.
 *
 * Between them: nd_dev_lock.h. The bus side holds it for one access, the disc
 * side for a few stores.
 *
 * Between 2026-12-28 and 29 a write waited in a queue here for the bus task, and
 * a read waited for the task's piece of work to end. */

/* The disc side has something to do now (nd_devices_set_wake). */
static void (*g_wake_disc)(void);

void nd_devices_set_wake(void (*wake)(void))
{
    g_wake_disc = wake;
}

static void wake_disc(void)
{
    if (g_wake_disc != NULL)
        g_wake_disc();
}

/* This controller has something to do that waits for nobody. Not asked of the
 * others: they are done within the rounds of one wake-up. */
static bool dev_has_work(int i)
{
#if NDM_ENABLE_FAT
    const nd_device *d = g_devs[i].dev;

    switch (g_devs[i].dev_type)
    {
    case FLOPPY_DEVCLASS:
        return nd_floppy_dma_has_work((const nd_floppy_dma *)d);
    case SMD_DEVCLASS:
        return nd_smd_has_work((const nd_smd *)d);
    case WD_DEVCLASS:
        return nd_winchester_has_work((const nd_winchester *)d);
    case SCSI_DEVCLASS:
        return nd_scsi_has_work((const nd_scsi *)d);
    case HDLC_DEVCLASS:
        return nd_hdlc_has_work((const nd_hdlc *)d);
    default:
        break;
    }
#endif
    (void)i;
    return false;
}

static void dispatch_locked(const bus_cycle *c, bus_response *r)
{
    nd_device *d = NULL;
    int        i = 0;

    switch (c->op)
    {
    case BUS_IOX_READ:
        d = dev_at(c->address, &i);
        if (d != NULL)
        {
            r->rdata      = d->vt->read(d, c->address);
            r->drove_data = true;
        }
        break;

    case BUS_IOX_WRITE:
        d = dev_at(c->address, &i);
        if (d != NULL)
            d->vt->write(d, c->address, c->wdata);
        break;

    case BUS_IDENT:
        for (i = 0; i < g_dev_count; i++)
        {
            r->ident_code = g_devs[i].dev->vt->ident(g_devs[i].dev, c->level);
            if (r->ident_code != 0)            /* first answerer wins */
            {
                d = g_devs[i].dev;
                break;
            }
        }
        break;

    default:
        break;
    }
    if (d == NULL)
        return;                                /* no claimant: response stays zeroed */
    r->dev_type = g_devs[i].dev_type;
    r->dev_unit = g_devs[i].unit;
}

/* After a register read. Mostly it gives the disc side nothing to do, and an
 * ND-100 that waits for a disc reads the status all the time: core 0 would never
 * get to the SD card it waits for. (An autoload read may use up the last word of
 * a block.) */
static void wake_if_work(uint32_t address)
{
    int i;

    if (dev_at(address, &i) != NULL && dev_has_work(i))
        wake_disc();
}

void nd_devices_dispatch(const bus_cycle *c, bus_response *r)
{
    uint32_t was;

    memset(r, 0, sizeof *r);
    if (c == NULL)
        return;
    was = nd_dev_lock(NULL);
    dispatch_locked(c, r);
    nd_dev_unlock(NULL, was);
    if (c->op == BUS_IOX_WRITE)         /* reads: as in nds_read */
        wake_disc();
    else if (c->op == BUS_IOX_READ)
        wake_if_work(c->address);
}

/* ====================================================================== *
 *  nd_bus_slave device adapter                                           *
 * ====================================================================== *
 * The registry viewed as the four callbacks the ND-100 bus handshake
 * (nd_bus_slave.c) drives. Same claim/read/write/ident semantics as
 * nd_devices_dispatch() above - the handshake just calls them at the exact
 * bus edges (read at BINACK, write at BIOXE, ident at OUTIDENT) instead of as
 * one decoded transaction. */

bool nd_devices_claims(uint32_t address)
{
    return dev_at(address, NULL) != NULL;
}

static bool nds_claims(void *ctx, uint32_t address)
{
    (void)ctx;
    return nd_devices_claims(address);
}

static uint16_t nds_read(void *ctx, uint32_t address)
{
    uint32_t was;
    uint16_t data;
    nd_device *d = dev_at(address, NULL);

    (void)ctx;
    if (d == NULL)
        return 0;
    was  = nd_dev_lock(NULL);
    data = d->vt->read(d, address);
    nd_dev_unlock(NULL, was);
    wake_if_work(address);
    return data;
}

static void nds_write(void *ctx, uint32_t address, uint16_t data)
{
    uint32_t was;
    nd_device *d = dev_at(address, NULL);

    (void)ctx;
    if (d == NULL)
        return;
    was = nd_dev_lock(NULL);
    d->vt->write(d, address, data);
    nd_dev_unlock(NULL, was);
    wake_disc();
}

static uint16_t nds_ident(void *ctx, uint16_t level)
{
    uint32_t was;
    uint16_t code = 0;
    int      i;

    (void)ctx;
    was = nd_dev_lock(NULL);
    for (i = 0; i < g_dev_count && code == 0; i++)   /* first (nearest) answerer wins */
        code = g_devs[i].dev->vt->ident(g_devs[i].dev, level);
    nd_dev_unlock(NULL, was);
    return code;
}

/* What the devices want asserted right now (bit N = level N). After an IDENT
 * the device that answered has already cleared its own bit, so a level stays
 * set here exactly as long as ANOTHER device is still pending on it. */
static uint16_t nds_int_bits(void *ctx)
{
    (void)ctx;
    return nd_devices_int_bits();
}

/* Take the DMA word that is done and start the next one, or the first one of a
 * new request. The end of a request is the disc side's to tell its controller:
 * it is woken, once. */
static void nds_dma_word(void *ctx)
{
#if NDM_ENABLE_FAT
    static bool told;
    uint32_t    was;
    bool        ended;

    if (nd_dma_engine_idle(&g_dma_engine) && !told)
        return;
    was   = nd_dev_lock(NULL);
    ended = nd_dma_engine_word(&g_dma_engine);
    nd_dev_unlock(NULL, was);
    if (ended && !told)
        wake_disc();
    told = ended;
#endif
    (void)ctx;
}

void nd_devices_bus_step(void)
{
    nds_dma_word(NULL);
}

/* Every device to its power-on state. A disc command under way ends by itself on
 * the disc side, moves no more words and shows nowhere (the cores' reset). */
static void nds_master_clear(void *ctx)
{
    int i;

    (void)ctx;
    for (i = 0; i < g_dev_count; i++)
    {
        const uint32_t was = nd_dev_lock(NULL);

        g_devs[i].dev->vt->reset(g_devs[i].dev);
        nd_dev_unlock(NULL, was);
    }
}

/* Without memory of our own the three memory entries stay NULL: the PIO backend
 * then does not look at memory cycles at all. */
static const nd_bus_slave_dev g_slave_dev = {
    .claims       = nds_claims,
    .read         = nds_read,
    .write        = nds_write,
    .ident        = nds_ident,
    .int_bits     = nds_int_bits,
    .dma_word     = nds_dma_word,
    .master_clear = nds_master_clear
};

#if NDM_ENABLE_MEMCARD
/* Memory cycles on the ND bus to our own RAM. The switches do not change while
 * the bus runs, so the address is compared without the lock. Only the RAM's own
 * lock, one word long: such a cycle never waits for a controller's work. */
static bool nds_mem_claims(void *ctx, uint32_t address)
{
    (void)ctx;
    return nd_memcard_claims_mem(&g_memcard, address);
}

/* BPERR~ is not wired on board revision 1: the error code goes out on BD16-21 as
 * on a real card, and nobody is told to look at it. */
static uint32_t nds_mem_read(void *ctx, uint32_t address)
{
    nd_memcard_read_result r;
    uint32_t               was;

    (void)ctx;
    was = nd_ram_lock();
    r   = nd_memcard_mem_read(&g_memcard, address);
    nd_ram_unlock(was);
    return ((uint32_t)r.code << 16) | r.data;
}

static void nds_mem_write(void *ctx, uint32_t address, uint16_t data)
{
    uint32_t was;

    (void)ctx;
    was = nd_ram_lock();
    nd_memcard_mem_write(&g_memcard, address, data);
    nd_ram_unlock(was);
}

static const nd_bus_slave_dev g_slave_dev_mem = {
    .claims       = nds_claims,
    .read         = nds_read,
    .write        = nds_write,
    .ident        = nds_ident,
    .int_bits     = nds_int_bits,
    .dma_word     = nds_dma_word,
    .master_clear = nds_master_clear,
    .mem_claims   = nds_mem_claims,
    .mem_read     = nds_mem_read,
    .mem_write    = nds_mem_write
};
#endif

const nd_bus_slave_dev *nd_devices_bus_slave_dev(void)
{
#if NDM_ENABLE_MEMCARD
    if (g_memcard_used)
        return &g_slave_dev_mem;
#endif
    return &g_slave_dev;
}

/* The pieces of a round after the devices, counted from g_dev_count. */
enum
{
    STEP_PAPER = 0,                             /* line-printer byte backend    */
    STEP_TERM,                                  /* one terminal's rx/tx byte op */
    STEP_FLOPPY = STEP_TERM + NDM_TERM_LINES,
                                                /* one controller's storage     */
    STEP_SMD = STEP_FLOPPY + NDM_FLOPPY_MAX,
    STEP_WD = STEP_SMD + NDM_SMD_MAX,
    STEP_SCSI = STEP_WD + NDM_WD_MAX,
    STEP_HDLC = STEP_SCSI + NDM_SCSI_MAX,       /* one channel's frames, carrier */
    STEP_COUNT = STEP_HDLC + NDM_HDLC_MAX
};

#if NDM_ENABLE_FAT
/* @return true if a request finished: its device's completion code has run (a
 * floppy decodes its whole command there), and that is enough for one piece. */
static bool dma_step(void)
{
    if (nd_dma_engine_idle(&g_dma_engine))
        return false;
    /* Only an abandoned storage op (nd_core1_bridge_storage_abandon) holds the
     * DMA back. A master clear abandons none any more: each core waits for its
     * own op, so its buffer is not used twice. */
    if (!nd_core1_bridge_storage_settled())
        return false;
    DEV_STAGE(1300);
    /* ONE step per pass of the bus loop. On the real pins a DMA word is a bus
     * cycle, and its result only comes in with the backend's poll - once per
     * pass, not in here: draining the engine in a loop would spin on a word that
     * cannot complete, and keep the bus (IOX answers included) waiting.
     * With the memory in SRAM (nd_ndmem) a word is done at once, but a loop over
     * a whole sector still kept the bus waiting: 311 us for 256 words, measured
     * on the rev1 board 2026-12-28. The ND-100 waits 8. */
    return nd_dma_engine_work(&g_dma_engine);   /* the bus words: nds_dma_word() */
}
#endif

/* Work that waits for nobody: words of our own memory, a request that has ended
 * and is not told yet, a controller in the middle of its steps. */
bool nd_devices_work_left(void)
{
    int i;

#if NDM_ENABLE_FAT
    if (!nd_core1_bridge_storage_settled())
        return false;                           /* held after a master clear */
    if (nd_dma_engine_has_work(&g_dma_engine))
        return true;
#endif
    for (i = 0; i < g_dev_count; i++)
        if (dev_has_work(i))
            return true;
    return false;
}

/* Core 0 has finished an SD access (set in the interrupt it rings on core 1). */
static volatile bool g_storage_ready;

void nd_devices_storage_ready(void)
{
    g_storage_ready = true;
}

/* ONE piece of the round, so that the bus loop looks at the bus after every
 * piece. The ND-100 waits 8 us for an answer, and that takes two or three looks:
 * with the whole round between two looks (13 us measured on the rev1 board,
 * 2026-12-28) no answer could be in time. */
bool nd_devices_tick_step(void)
{
    int i;

#if NDM_ENABLE_FAT
    /* Core 0 has answered: the command goes on now, not when the round comes to
     * its queue. */
    if (g_storage_ready)
    {
        g_storage_ready = false;        /* before the look: a later answer rings again */
        DEV_STAGE(1400);
        for (i = 0; i < g_floppy_n; i++)
            nd_storage_queue_tick(&g_floppy_q[i]);
        for (i = 0; i < g_smd_n; i++)
            nd_storage_queue_tick(&g_smd_q[i]);
        for (i = 0; i < g_wd_n; i++)
            nd_storage_queue_tick(&g_wd_q[i]);
        for (i = 0; i < g_scsi_n; i++)
            nd_storage_queue_tick(&g_scsi_q[i]);
        return false;
    }

    /* Every pass, not once a round: a word a round would be slow. */
    if (dma_step())
        return false;
#endif
    if (g_step < g_dev_count)
    {
        nd_device *d = g_devs[g_step].dev;
        /* Task #4 fine markers: 1000+i is set BEFORE the lib tick call, 1050+i
         * right AFTER it returns. If the heartbeat freezes with g_dev_stage
         * showing 1000+i, core 1 is stuck INSIDE device i's tick(); if it shows
         * 1050+i it already returned and the stall is later (next device or the
         * backend drains below). This splits the coarse "stage 30" hang into the
         * exact call. */
        DEV_STAGE(1000 + g_step);
        (void)d->vt->tick(d);          /* returns int bits; submits any TX */
        DEV_STAGE(1050 + g_step);
        g_step++;
        return false;
    }

    i = g_step - g_dev_count;
    if (i == STEP_PAPER)
    {
        DEV_STAGE(1100);
        nd_char_queue_tick(&g_paper_q);
    }
    else if (i < STEP_FLOPPY)
    {
        DEV_STAGE(1200);
        if (g_term_tw[i - STEP_TERM] >= 0)
            nd_char_queue_tick(&g_term_q[i - STEP_TERM]);
    }
#if NDM_ENABLE_FAT
    else if (i >= STEP_HDLC)
    {
        DEV_STAGE(1500);
        if (i - STEP_HDLC < g_hdlc_n)
            nd_hdlc_backend_tick((uint8_t)(i - STEP_HDLC), &g_hdlc[i - STEP_HDLC]);
    }
    /* STORAGE is ASYNC across cores (the bridge marshals to core 0), so it does
     * NOT complete same-tick - advance it ONE step a round (an answer from core 0
     * is taken at once, above). The floppy phase
     * machine (FETCH_CB -> STORAGE_READ -> DMA_TO_MEM -> WRITEBACK) chains via
     * completion callbacks. Held like the DMA after a master clear. */
    else if (nd_core1_bridge_storage_settled())
    {
        DEV_STAGE(1400);
        if (i < STEP_SMD)
        {
            if (i - STEP_FLOPPY < g_floppy_n)
                nd_storage_queue_tick(&g_floppy_q[i - STEP_FLOPPY]);
        }
        else if (i < STEP_WD)
        {
            if (i - STEP_SMD < g_smd_n)
                nd_storage_queue_tick(&g_smd_q[i - STEP_SMD]);
        }
        else if (i < STEP_SCSI)
        {
            if (i - STEP_WD < g_wd_n)
                nd_storage_queue_tick(&g_wd_q[i - STEP_WD]);
        }
        else if (i - STEP_SCSI < g_scsi_n)
            nd_storage_queue_tick(&g_scsi_q[i - STEP_SCSI]);
    }
#endif
    if (i + 1 < STEP_COUNT)
    {
        g_step++;
        return false;
    }
    g_step = 0;
    DEV_STAGE(1999);
    return true;
}

void nd_devices_tick(void)
{
    do
        nd_devices_bus_step();
    while (!nd_devices_tick_step());
}

/* BMCL~: see nd_master_clear.h. Two halves:
 *   1. nds_master_clear(), bus side: every device's own master clear. With the
 *      PIO engine that is in the interrupt, at any point of the disc side's work;
 *      requests in the queues stay there and end by themselves, unseen, so no
 *      buffer is ever free while core 0 or a DMA word still uses it.
 *   2. nd_devices_after_clear(), disc side: characters nobody takes. A byte held
 *      back for a network client that has not caught up can wait for ever.
 * Nothing is re-created and no pointer changes, so the corruption guard's
 * invariants (device and vtable pointers, the DMA engine's hal) still hold. */
void nd_devices_after_clear(void)
{
    int i;

    nd_mcl_abort_char(&g_paper_q);
    for (i = 0; i < NDM_TERM_LINES; i++)
        if (g_term_tw[i] >= 0)
            nd_mcl_abort_char(&g_term_q[i]);
}

void nd_devices_reset_all(void)
{
    nds_master_clear(NULL);
}

/* Both halves, where one thread does everything. */
void nd_devices_master_clear(void)
{
    nds_master_clear(NULL);
    nd_devices_after_clear();
}

uint16_t nd_devices_int_bits(void)
{
    uint16_t bits = 0;
    uint32_t was;
    int i;

    /* Locked: a controller may take a line back and raise it again in one go,
     * and the bus must not see the moment between. */
    was = nd_dev_lock(NULL);
    for (i = 0; i < g_dev_count; i++)
        bits |= g_devs[i].dev->interrupt_bits;
    nd_dev_unlock(NULL, was);
    return bits;
}

nd_scsi_drive_kind nd_devices_scsi_kind_of(const char *image)
{
    const size_t n = (image == NULL) ? 0u : strlen(image);

    if (n == 0u)
        return ND_SCSI_DRIVE_NONE;
    if (n > 4u && image[n - 4u] == '.' && (image[n - 3u] | 0x20) == 't' &&
        (image[n - 2u] | 0x20) == 'a' && (image[n - 1u] | 0x20) == 'p')
        return ND_SCSI_DRIVE_TAPE;
    return ND_SCSI_DRIVE_DISC;
}

nd_scsi_drive_kind nd_devices_scsi_drive(uint8_t thumbwheel, uint8_t id)
{
#if NDM_ENABLE_FAT
    int i;

    for (i = 0; i < g_scsi_disc_n; i++)
        if (g_scsi_disc_tw[i] == thumbwheel && g_scsi_disc[i].target.id == id)
            return ND_SCSI_DRIVE_DISC;
    for (i = 0; i < g_scsi_tape_n; i++)
        if (g_scsi_tape_tw[i] == thumbwheel && g_scsi_tape[i].target.id == id)
            return ND_SCSI_DRIVE_TAPE;
#endif
    (void)thumbwheel; (void)id;
    return ND_SCSI_DRIVE_NONE;
}

void nd_devices_scsi_image(uint8_t thumbwheel, uint8_t id, const char *image)
{
#if NDM_ENABLE_FAT
    const nd_scsi_drive_kind drive = nd_devices_scsi_drive(thumbwheel, id);
    int i;

    if (drive == ND_SCSI_DRIVE_NONE)
        return;
    if (image != NULL && nd_devices_scsi_kind_of(image) != drive)
        g_scsi_wrong_image |= (uint8_t)(1u << id);
    else
        g_scsi_wrong_image &= (uint8_t)~(1u << id);
    for (i = 0; i < g_scsi_tape_n; i++)
        if (g_scsi_tape_tw[i] == thumbwheel && g_scsi_tape[i].target.id == id)
            nd_scsi_tape_swapped(&g_scsi_tape[i]);
#endif
    (void)thumbwheel; (void)id; (void)image;
}

void nd_devices_new_diskette(uint8_t thumbwheel, uint8_t unit)
{
#if NDM_ENABLE_FAT
    int i;

    for (i = 0; i < g_floppy_n; i++)
        if (g_floppy_tw[i] == thumbwheel)
            nd_floppy_dma_new_diskette(&g_floppy[i], unit);
#else
    (void)thumbwheel; (void)unit;
#endif
}
