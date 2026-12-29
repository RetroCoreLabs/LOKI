/**************************************************************************
** CORE-1 <-> CORE-0 BRIDGE - see nd_core1_bridge.h.                      **
**                                                                        **
** The block buffer a storage request points at lives in the device's     **
** SRAM (nd_floppy_dma.block_buf). Ownership is handed core1->core0 by the  **
** request ring and back by the controller's own reply mailbox. Memory      **
** ordering comes from __dmb() barriers, NOT a spinlock: the request ring   **
** is the lock-free nd_spsc; for the reply core 0 issues a release barrier  **
** (its buffer writes land BEFORE it publishes the reply id) and core 1's   **
** poll() issues the matching acquire barrier (it sees the id BEFORE it     **
** reads the buffer), so core 0 filling the buffer happens-before core 1    **
** reads it on poll(). Each controller has its own slot, so one controller's**
** op in flight never holds back another's start.                          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "hardware/sync.h"     /* __dmb() - the reply mailbox barriers */

#include "nd_spsc.h"           /* lock-free cross-core ring (NOT pico queue_t) */

#if NDM_ENABLE_FAT
#include "ndm_media.h"
#include "ndm_blockcache.h"    /* PSRAM write-through cache in front of the media */
#endif
#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"           /* iolog: emit NDM_MSG_IO_OP per resolved block op */
#endif
#include "nd_core1_bridge.h"

/* iolog on/off flag. Written by the console task (nd_core1_bridge_iolog_enable),
 * read by the core-0 bridge service task. A plain bool is fine: it is a hint, a
 * torn read merely logs/skips one op, never corrupts anything. */
static bool g_iolog_on = false;

void nd_core1_bridge_iolog_enable(bool on) { g_iolog_on = on; }
bool nd_core1_bridge_iolog_enabled(void)   { return g_iolog_on; }

/* Monotonic count of storage block ops completed by the bridge (core 0). Bumped
 * on EVERY op regardless of iolog - it is the always-on "disk activity" signal
 * the LED machine (ndm_led.c) watches. A single aligned 32-bit load is atomic on
 * the M33; wrap is harmless (the reader only compares for CHANGE, not value). */
static volatile uint32_t g_stor_op_count = 0;

uint32_t nd_core1_bridge_io_count(void) { return g_stor_op_count; }

#define ND_BRIDGE_CHAR_DEPTH  64  /* printed bytes buffered before drop (pow2) */

/* Printed byte (core 1 PRODUCER -> core 0 CONSUMER). */
typedef struct
{
    uint8_t dev_type;
    uint8_t unit;
    uint8_t byte;
} bridge_char;

static bridge_char g_char_out_buf[ND_BRIDGE_CHAR_DEPTH];
static nd_spsc     g_char_out;
static bool        g_inited = false;

/* Who tells the other core (nd_core1_bridge_signals). NULL: nobody, each side
 * finds the other's work at its next look. */
static void (*g_wake_core0)(void) = NULL;
static void (*g_ring_core1)(void) = NULL;

void nd_core1_bridge_signals(void (*wake_core0)(void), void (*ring_core1)(void))
{
    g_wake_core0 = wake_core0;
    g_ring_core1 = ring_core1;
}

#if NDM_ENABLE_FAT
/* One request slot per media slot (= per disc controller), so a controller
 * with an op in flight never stops another from starting one. The request
 * ring holds one op per controller at most; the SD card itself is still
 * read by core 0 one op at a time, in the order the ops came in. */
#define ND_BRIDGE_STOR_DEPTH  16   /* >= NDM_CTRL_COUNT; power of two */

/* Storage request (core 1 PRODUCER -> core 0 CONSUMER). buffer is the device's
 * SRAM block buf. */
typedef struct
{
    uint32_t id;
    uint8_t  op;        /* nd_storage_op */
    uint8_t  unit;
    uint8_t  ctrl;      /* ndm_ctrl - which controller's media slot */
    uint32_t position;  /* byte position (uint32 is fine, images < 4 GiB) */
    uint8_t *buffer;
    uint32_t byte_count;
} bridge_stor_req;

static bridge_stor_req g_stor_req_buf[ND_BRIDGE_STOR_DEPTH];
static nd_spsc         g_stor_req;

bool nd_core1_bridge_storage_waiting(void)
{
#if NDM_ENABLE_FAT
    return nd_spsc_level(&g_stor_req) != 0u;
#else
    return false;
#endif
}

/* Per-controller state.
 *   pending  core 1 only: id of the op in flight, 0 = idle.
 *   orphan   core 1 only: an op its queue gave up at master clear; the slot
 *            stays taken until core 0's reply for it has come, because core 0
 *            may still be reading or writing the device's buffer.
 *   rsp_id / rsp_ok  the reply mailbox, core 0 PRODUCER -> core 1 CONSUMER:
 *            core 0 writes rsp_ok, a barrier, then rsp_id; core 1 reads
 *            rsp_id, a barrier, then rsp_ok and the buffer. Aligned 32-bit
 *            stores are single-copy atomic on the M33 (nd_spsc.h). */
typedef struct
{
    uint32_t          pending;
    uint32_t          orphan;
    volatile uint32_t rsp_id;
    volatile uint32_t rsp_ok;
} bridge_slot;

static bridge_slot g_slot[NDM_CTRL_COUNT];
static uint32_t    g_next_id = 1;   /* core 1 only */
static bool        g_orphans = false;   /* core 1 only: some slot may have an orphan */

static bool slot_replied(const bridge_slot *s, uint32_t id)
{
    if (s->rsp_id != id)
        return false;
    __dmb();                        /* acquire: reply id before buffer/ok */
    return true;
}

/* Take an abandoned op's reply if it has come. */
static void stor_reap_orphan(bridge_slot *s)
{
    if (s->orphan == 0u || !slot_replied(s, s->orphan))
        return;
    s->orphan  = 0u;
    s->pending = 0u;
}

static bridge_slot *slot_of(void *ctx)
{
    return &g_slot[(uintptr_t)ctx];
}

static bool stor_start(void *ctx, nd_storage_request *req)
{
    bridge_slot    *s = slot_of(ctx);
    bridge_stor_req m;

    stor_reap_orphan(s);
    if (s->pending != 0u)
        return false;               /* this controller's op still in flight */

    m.id         = g_next_id;
    m.op         = (uint8_t)req->op;
    m.unit       = req->unit;
    m.ctrl       = (uint8_t)(uintptr_t)ctx;
    m.position   = (uint32_t)req->position;
    m.buffer     = req->buffer;
    m.byte_count = req->byte_count;
    if (!nd_spsc_try_add(&g_stor_req, &m))  /* core 1 PRODUCER */
        return false;               /* request ring full - the queue retries */

    s->pending = g_next_id;
    if (++g_next_id == 0u)
        g_next_id = 1u;
    if (g_wake_core0 != NULL)
        g_wake_core0();
    return true;
}

static bool stor_poll(void *ctx, nd_storage_request *req)
{
    bridge_slot *s = slot_of(ctx);
    bool ok;

    if (s->pending == 0u || s->orphan != 0u)
        return false;               /* nothing of this queue's in flight */
    if (!slot_replied(s, s->pending))
        return false;               /* core 0 not done yet */

    ok = (s->rsp_ok != 0u);
    req->error  = !ok;
    req->result = ok ? (int32_t)req->byte_count : 0;
    req->done   = true;
    s->pending  = 0u;
    return true;
}

static bool stor_busy(void *ctx)
{
    bridge_slot *s = slot_of(ctx);
    stor_reap_orphan(s);
    return s->pending != 0u;
}

void nd_core1_bridge_storage_abandon(void)
{
    int i;
    for (i = 0; i < (int)NDM_CTRL_COUNT; i++)
        if (g_slot[i].pending != 0u)
        {
            g_slot[i].orphan = g_slot[i].pending;
            g_orphans = true;
        }
}

bool nd_core1_bridge_storage_settled(void)
{
    int  i;
    bool settled = true;

    /* Asked at every disc step of the bus loop, and nearly always there was no
     * master clear: do not walk the slots for that. */
    if (!g_orphans)
        return true;
    for (i = 0; i < (int)NDM_CTRL_COUNT; i++)
    {
        stor_reap_orphan(&g_slot[i]);
        if (g_slot[i].orphan != 0u)
            settled = false;
    }
    g_orphans = !settled;
    return settled;
}

/* SRAM-only table lookups (no SD I/O) - safe to run on core 1. Routes by the
 * dev's ctx (= its ndm_ctrl), so the info query (size/attached/read-only) hits
 * the RIGHT controller's media - unlike a request, info() has no media field. */
static bool stor_info(void *ctx, uint8_t unit,
                      uint64_t *out_size, bool *out_ro, bool *out_attached)
{
    ndm_ctrl ctrl = (ndm_ctrl)(uintptr_t)ctx;
    uint32_t size;

    ndm_media_info(ctrl, unit, &size, out_ro, out_attached);
    if (out_size)
        *out_size = size;
    return true;
}

/* One nd_storage_dev per media slot. The callbacks are shared; only the ctx
 * differs - it carries the ndm_ctrl so stor_start stamps the request, the
 * reply lands in that slot's mailbox, and stor_info routes the query. Built
 * lazily on first request. */
static nd_storage_dev g_stor_devs[NDM_CTRL_COUNT];
static bool           g_stor_devs_built = false;

const nd_storage_dev *nd_core1_bridge_storage_dev(uint8_t ctrl)
{
    if (ctrl >= NDM_CTRL_COUNT)
        return NULL;

    if (!g_stor_devs_built)
    {
        int i;
        for (i = 0; i < (int)NDM_CTRL_COUNT; i++)
        {
            g_stor_devs[i].start = stor_start;
            g_stor_devs[i].poll  = stor_poll;
            g_stor_devs[i].busy  = stor_busy;
            g_stor_devs[i].info  = stor_info;
            g_stor_devs[i].ctx   = (void *)(uintptr_t)i;   /* ndm_ctrl in ctx */
        }
        g_stor_devs_built = true;
    }
    return &g_stor_devs[ctrl];
}

#endif /* NDM_ENABLE_FAT */

#if NDM_ENABLE_FAT && NDM_ENABLE_DEBUG
/* --- iolog helpers (core 0) -------------------------------------------- *
 * Turn a controller's BYTE position into a sector (LBA) for the log. The bridge
 * only ever sees byte positions (block size is "the driver's business" per
 * nd_storage.h), so we reconstruct the sector size here, per controller, from
 * the SAME rules the drivers use - cited so the two never drift:
 *   - SMD  : every SMD sector is 1024 bytes (nd_smd.c: ND_SMD_SECTOR_BYTES).
 *   - FLOPPY: 512 vs 1024 B/sector is chosen purely from the image size, exactly
 *             like nd_floppy_dma.c read_format_bits() (>= 1261568 B -> 1024, the
 *             5.25" 1.2 MB DS/DD geometry; else the 8" 512 B/sector geometry).
 *   - SCSI : the disc's blocks are 1024 bytes (nd_scsi_disc.h).
 *   - WD   : every Winchester sector is 1024 bytes (nd_winchester.h). */
static uint32_t iolog_sector_bytes(ndm_ctrl ctrl, uint8_t unit)
{
    if (ctrl == NDM_CTRL_SMD || ctrl == NDM_CTRL_SCSI || ctrl == NDM_CTRL_SCSI_TW1 ||
        ctrl == NDM_CTRL_SCSI_TW2 || ctrl == NDM_CTRL_SCSI_TW3 ||
        ctrl == NDM_CTRL_WD || ctrl == NDM_CTRL_WD_TW1)
        return 1024u;
    if (ctrl == NDM_CTRL_FLOPPY)
        return (ndm_media_size(ctrl, unit) >= 1261568u) ? 1024u : 512u;
    return 512u;
}

/* Map a storage controller id onto the debug logger's device class (for the
 * "SMD /0" tag + per-device colour). Floppy, SMD, SCSI and Winchester have a class. */
static uint8_t iolog_dev_class(ndm_ctrl ctrl)
{
    switch (ctrl)
    {
    case NDM_CTRL_FLOPPY: return (uint8_t)NDM_DEV_FLOPPY;
    case NDM_CTRL_SMD:    return (uint8_t)NDM_DEV_SMD;
    case NDM_CTRL_WD:
    case NDM_CTRL_WD_TW1: return (uint8_t)NDM_DEV_WINCHESTER;
    case NDM_CTRL_SCSI:
    case NDM_CTRL_SCSI_TW1:
    case NDM_CTRL_SCSI_TW2:
    case NDM_CTRL_SCSI_TW3: return (uint8_t)NDM_DEV_SCSI;
    default:              return (uint8_t)NDM_DEV_BUS;
    }
}

/* Emit ONE resolved block op to the debug pipe (consumer formats + writes it to
 * /log.txt). Called on core 0, which is where ndm_dbg_emit routes through the
 * multi-producer queue_t spinlock - safe from this task. See the IO_OP packing
 * contract in ndm_dbg.h (LBA in bits 11-31, word count in bits 0-10). */
static void iolog_emit(const bridge_stor_req *sm, bool ok)
{
    ndm_ctrl ctrl  = (ndm_ctrl)sm->ctrl;
    uint32_t sb    = iolog_sector_bytes(ctrl, sm->unit);
    uint32_t lba   = (sb != 0u) ? (sm->position / sb) : 0u;
    uint32_t words = sm->byte_count >> 1;   /* bytes -> ND 16-bit words */
    uint8_t  flags = (uint8_t)((sm->op == ND_STORAGE_WRITE_BLOCK ? NDM_F_WRITE : 0u) |
                               (ok ? 0u : NDM_F_ERROR));
    uint32_t payload = ((lba & 0x1FFFFFu) << 11) | (words & 0x7FFu);

    ndm_dbg_emit(NDM_MSG_IO_OP, iolog_dev_class(ctrl), sm->unit, flags, payload);
}
#endif /* NDM_ENABLE_FAT && NDM_ENABLE_DEBUG */

/* --- public ------------------------------------------------------------- */

void nd_core1_bridge_init(void)
{
    if (g_inited)
        return;
    nd_spsc_init(&g_char_out, g_char_out_buf, sizeof(bridge_char), ND_BRIDGE_CHAR_DEPTH);
#if NDM_ENABLE_FAT
    nd_spsc_init(&g_stor_req, g_stor_req_buf, sizeof(bridge_stor_req), ND_BRIDGE_STOR_DEPTH);
#endif
    g_inited = true;
}

void nd_core1_bridge_char_out(uint8_t dev_type, uint8_t unit, uint8_t byte)
{
    bridge_char c;
    c.dev_type = dev_type;
    c.unit     = unit;
    c.byte     = byte;
    (void)nd_spsc_try_add(&g_char_out, &c);   /* core 1 PRODUCER; drop if full */
}

void nd_core1_bridge_service(void)
{
    bridge_char c;

#if NDM_ENABLE_FAT
    /* Storage: do the actual SD I/O on core 0, into core 1's SRAM buffer. */
    {
        bridge_stor_req sm;
        while (nd_spsc_try_remove(&g_stor_req, &sm))   /* core 0 CONSUMER */
        {
            bool ok;
            /* Go through the PSRAM block cache, not straight to the media: a
             * resident page serves without touching the SD, and writes are
             * write-through so durability is unchanged. Same (ctrl,unit,pos,len)
             * contract as ndm_media_read/write. */
            /* Under the media lock: an image swap (console task) cannot come
             * between this read and the cache keeping its data. */
            ndm_media_lock();
            if (sm.op == ND_STORAGE_READ_BLOCK)
                ok = ndm_bcache_read (sm.ctrl, sm.unit, sm.position,
                                      sm.buffer, sm.byte_count);
            else
                ok = ndm_bcache_write(sm.ctrl, sm.unit, sm.position,
                                      sm.buffer, sm.byte_count);
            ndm_media_unlock();

            g_stor_op_count++;   /* always-on disk-activity tick (LED machine) */

#if NDM_ENABLE_DEBUG
            /* iolog: one row per resolved block op (controller, unit, R/W, LBA,
             * count). Emitted here - the single funnel every controller's SD I/O
             * crosses - so it costs the core-1 8 us bus deadline nothing. */
            if (g_iolog_on)
                iolog_emit(&sm, ok);
#endif
            /* Reply into the controller's mailbox: result, release barrier
             * (the buffer and the result land first), then the id. */
            if (sm.ctrl < (uint8_t)NDM_CTRL_COUNT)
            {
                g_slot[sm.ctrl].rsp_ok = ok ? 1u : 0u;
                __dmb();
                g_slot[sm.ctrl].rsp_id = sm.id;
                __dmb();                /* the answer before the ring */
                if (g_ring_core1 != NULL)
                    g_ring_core1();
            }
        }
    }
#endif

    /* Character output: printf on core 0. */
    while (nd_spsc_try_remove(&g_char_out, &c))   /* core 0 CONSUMER */
        printf("[LP] print '%c' (0%03o)\r\n",
               (c.byte >= 32 && c.byte < 127) ? (char)c.byte : '.',
               (unsigned)c.byte);
}
