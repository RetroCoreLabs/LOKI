/**************************************************************************
** CORE-1 <-> CORE-0 BRIDGE - see nd_core1_bridge.h.                      **
**                                                                        **
** The block buffer a storage request points at lives in the device's     **
** SRAM (nd_floppy_dma.block_buf). Ownership is handed core1->core0 by the  **
** request ring and back by the reply ring. Memory ordering comes from the  **
** SPSC ring's __dmb() barriers (nd_spsc.h), NOT a spinlock - this bridge   **
** uses the lock-free nd_spsc, not a pico queue_t. On the reply ring core 0 **
** issues a release barrier (its buffer writes land BEFORE it publishes the **
** reply head) and core 1's poll() issues the matching acquire barrier      **
** (it observes the head BEFORE reading the buffer), so core 0 filling the  **
** buffer happens-before core 1 reads it on poll(). Exactly the nd_storage  **
** async contract, just with the two sides on different cores.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "pico/multicore.h"    /* tight_loop_contents() while spinning on a full ring */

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

#if NDM_ENABLE_FAT
#define ND_BRIDGE_STOR_DEPTH  4   /* only one op outstanding; power of two */

/* Storage request (core 1 PRODUCER -> core 0 CONSUMER). buffer is the device's
 * SRAM block buf. */
typedef struct
{
    uint32_t id;
    uint8_t  op;        /* nd_storage_op */
    uint8_t  unit;
    uint8_t  ctrl;      /* ndm_ctrl - which controller's media (floppy, smd, ...) */
    uint32_t position;  /* byte position (uint32 is fine, images < 4 GiB) */
    uint8_t *buffer;
    uint32_t byte_count;
} bridge_stor_req;

/* Storage reply (core 0 PRODUCER -> core 1 CONSUMER). */
typedef struct
{
    uint32_t id;
    uint8_t  ok;
} bridge_stor_rsp;

static bridge_stor_req g_stor_req_buf[ND_BRIDGE_STOR_DEPTH];
static bridge_stor_rsp g_stor_rsp_buf[ND_BRIDGE_STOR_DEPTH];
static nd_spsc         g_stor_req;
static nd_spsc         g_stor_rsp;

/* --- core-1 storage backend -------------------------------------------- *
 * g_pending_id and g_next_id are touched ONLY by core 1 (start/poll/busy are
 * all called from nd_storage_queue_tick, which runs in the core-1 loop). */
static uint32_t g_next_id    = 1;
static uint32_t g_pending_id = 0;   /* 0 = idle */

/* MASTER CLEAR (nd_master_clear.h). The op in flight was abandoned by its
 * queue: core 0 may still be reading or writing the device's buffer, and its
 * reply will still come. g_orphan_id holds its id; the slot stays taken
 * (g_pending_id) until that reply has been taken off the ring here, so no
 * new op can start - and the device layer holds its DMA - until core 0 has
 * let go of the buffer. Core 1 only, like g_pending_id. */
static uint32_t g_orphan_id = 0;    /* 0 = none */

/* Take the abandoned op's reply if it has come. Only one op is ever
 * outstanding, so the reply on the ring while an orphan exists is its own. */
static void stor_reap_orphan(void)
{
    bridge_stor_rsp r;

    if (g_orphan_id == 0)
        return;
    if (!nd_spsc_try_remove(&g_stor_rsp, &r))  /* core 1 CONSUMER */
        return;
    g_orphan_id  = 0;
    g_pending_id = 0;
}

static bool stor_start(void *ctx, nd_storage_request *req)
{
    bridge_stor_req m;
    stor_reap_orphan();
    if (g_pending_id != 0)
        return false;               /* one at a time (GLOBAL - serialises the SD
                                     * across ALL controllers' queues) */

    m.id         = g_next_id;
    m.op         = (uint8_t)req->op;
    m.unit       = req->unit;
    m.ctrl       = (uint8_t)(uintptr_t)ctx;   /* the dev's ndm_ctrl (see accessor) */
    m.position   = (uint32_t)req->position;
    m.buffer     = req->buffer;
    m.byte_count = req->byte_count;
    if (!nd_spsc_try_add(&g_stor_req, &m))  /* core 1 PRODUCER */
        return false;               /* request ring full - engine retries */

    g_pending_id = g_next_id;
    if (++g_next_id == 0)
        g_next_id = 1;
    return true;
}

static bool stor_poll(void *ctx, nd_storage_request *req)
{
    bridge_stor_rsp r;
    (void)ctx;
    if (g_pending_id == 0 || g_orphan_id != 0)
        return false;               /* nothing of this queue's in flight */
    if (!nd_spsc_try_remove(&g_stor_rsp, &r))  /* core 1 CONSUMER */
        return false;               /* core 0 not done yet */

    /* Only one op is ever outstanding, so r.id == g_pending_id by construction. */
    req->error  = (r.ok == 0);
    req->result = (r.ok != 0) ? (int32_t)req->byte_count : 0;
    req->done   = true;
    g_pending_id = 0;
    return true;
}

static bool stor_busy(void *ctx)
{
    (void)ctx;
    stor_reap_orphan();
    return g_pending_id != 0;
}

void nd_core1_bridge_storage_abandon(void)
{
    if (g_pending_id != 0)
        g_orphan_id = g_pending_id;
}

bool nd_core1_bridge_storage_settled(void)
{
    stor_reap_orphan();
    return g_orphan_id == 0;
}

/* SRAM-only table lookups (no SD I/O) - safe to run on core 1. Routes by the
 * dev's ctx (= its ndm_ctrl), so the info query (size/attached/read-only) hits
 * the RIGHT controller's media - unlike a request, info() has no media field. */
static bool stor_info(void *ctx, uint8_t unit,
                      uint64_t *out_size, bool *out_ro, bool *out_attached)
{
    ndm_ctrl ctrl = (ndm_ctrl)(uintptr_t)ctx;
    if (out_size)     *out_size     = (uint64_t)ndm_media_size(ctrl, unit);
    if (out_ro)       *out_ro       = ndm_media_readonly(ctrl, unit);
    if (out_attached) *out_attached = ndm_media_present(ctrl, unit);
    return true;
}

/* One nd_storage_dev per controller. The callbacks are shared; only the ctx
 * differs - it carries the ndm_ctrl so stor_start stamps the request and
 * stor_info routes the query. All devs share the ONE global in-flight slot
 * (g_pending_id), so the single SD/FatFs stack stays serialised no matter how
 * many controllers' queues feed it. Built lazily on first request. */
static nd_storage_dev g_stor_devs[NDM_CTRL_COUNT];
static bool           g_stor_devs_built = false;

const nd_storage_dev *nd_core1_bridge_storage_dev(uint8_t ctrl)
{
    if (ctrl >= NDM_CTRL_COUNT)
        ctrl = (uint8_t)NDM_CTRL_FLOPPY;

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
 *   - others (SCSI/WD, later): default 512 until wired + verified. */
static uint32_t iolog_sector_bytes(ndm_ctrl ctrl, uint8_t unit)
{
    if (ctrl == NDM_CTRL_SMD)
        return 1024u;
    if (ctrl == NDM_CTRL_FLOPPY)
        return (ndm_media_size(ctrl, unit) >= 1261568u) ? 1024u : 512u;
    return 512u;
}

/* Map a storage controller id onto the debug logger's device class (for the
 * "SMD /0" tag + per-device colour). Only floppy/SMD/SCSI have a class today. */
static uint8_t iolog_dev_class(ndm_ctrl ctrl)
{
    switch (ctrl)
    {
    case NDM_CTRL_FLOPPY: return (uint8_t)NDM_DEV_FLOPPY;
    case NDM_CTRL_SMD:    return (uint8_t)NDM_DEV_SMD;
    case NDM_CTRL_SCSI:   return (uint8_t)NDM_DEV_SCSI;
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
    nd_spsc_init(&g_stor_rsp, g_stor_rsp_buf, sizeof(bridge_stor_rsp), ND_BRIDGE_STOR_DEPTH);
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
            bridge_stor_rsp r;
            bool ok;
            /* Go through the PSRAM block cache, not straight to the media: a
             * resident page serves without touching the SD, and writes are
             * write-through so durability is unchanged. Same (ctrl,unit,pos,len)
             * contract as ndm_media_read/write. */
            if (sm.op == ND_STORAGE_READ_BLOCK)
                ok = ndm_bcache_read (sm.ctrl, sm.unit, sm.position,
                                      sm.buffer, sm.byte_count);
            else
                ok = ndm_bcache_write(sm.ctrl, sm.unit, sm.position,
                                      sm.buffer, sm.byte_count);
            r.id = sm.id;
            r.ok = ok ? 1u : 0u;

            g_stor_op_count++;   /* always-on disk-activity tick (LED machine) */

#if NDM_ENABLE_DEBUG
            /* iolog: one row per resolved block op (controller, unit, R/W, LBA,
             * count). Emitted here - the single funnel every controller's SD I/O
             * crosses - so it costs the core-1 8 us bus deadline nothing. */
            if (g_iolog_on)
                iolog_emit(&sm, ok);
#endif
            /* Reply MUST reach core 1. The ring holds ND_BRIDGE_STOR_DEPTH and
             * only one op is ever outstanding, so this spin effectively never
             * turns - but bound it and yield the bus while it does (core 0). */
            while (!nd_spsc_try_add(&g_stor_rsp, &r))   /* core 0 PRODUCER */
                tight_loop_contents();
        }
    }
#endif

    /* Character output: printf on core 0. */
    while (nd_spsc_try_remove(&g_char_out, &c))   /* core 0 CONSUMER */
        printf("[LP] print '%c' (0%03o)\r\n",
               (c.byte >= 32 && c.byte < 127) ? (char)c.byte : '.',
               (unsigned)c.byte);
}
