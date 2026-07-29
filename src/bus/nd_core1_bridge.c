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
#endif
#include "nd_core1_bridge.h"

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

static bool stor_start(void *ctx, nd_storage_request *req)
{
    bridge_stor_req m;
    (void)ctx;
    if (g_pending_id != 0)
        return false;               /* one at a time */

    m.id         = g_next_id;
    m.op         = (uint8_t)req->op;
    m.unit       = req->unit;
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
    if (g_pending_id == 0)
        return false;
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
    return g_pending_id != 0;
}

/* SRAM-only table lookups (no SD I/O) - safe to run on core 1. */
static bool stor_info(void *ctx, uint8_t unit,
                      uint64_t *out_size, bool *out_ro, bool *out_attached)
{
    (void)ctx;
    if (out_size)     *out_size     = (uint64_t)ndm_media_size(NDM_CTRL_FLOPPY, unit);
    if (out_ro)       *out_ro       = ndm_media_readonly(NDM_CTRL_FLOPPY, unit);
    if (out_attached) *out_attached = ndm_media_present(NDM_CTRL_FLOPPY, unit);
    return true;
}

static const nd_storage_dev g_stor_dev = {
    stor_start, stor_poll, stor_busy, stor_info, NULL
};

const nd_storage_dev *nd_core1_bridge_storage_dev(void)
{
    return &g_stor_dev;
}
#endif /* NDM_ENABLE_FAT */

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
            if (sm.op == ND_STORAGE_READ_BLOCK)
                ok = ndm_media_read (NDM_CTRL_FLOPPY, sm.unit, sm.position,
                                     sm.buffer, sm.byte_count);
            else
                ok = ndm_media_write(NDM_CTRL_FLOPPY, sm.unit, sm.position,
                                     sm.buffer, sm.byte_count);
            r.id = sm.id;
            r.ok = ok ? 1u : 0u;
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
