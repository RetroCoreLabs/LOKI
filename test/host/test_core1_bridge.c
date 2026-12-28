/**************************************************************************
** HOST TEST - the core-1 <-> core-0 storage bridge (nd_core1_bridge.c)    **
**                                                                        **
** Each disc controller (media slot) has its own request slot and reply   **
** mailbox:                                                                **
**   1. a controller with an op in flight does not stop another starting;  **
**   2. each reply reaches its own controller, with its own result;        **
**   3. one controller cannot start a second op before its first is done;  **
**   4. master clear: abandoned ops keep their slot (and the bridge stays  **
**      unsettled) until core 0 has answered them;                         **
**   5. an unknown slot gives no device.                                   **
** Core 0's side (nd_core1_bridge_service) runs here on the same thread,   **
** against a fake block cache that records every call.                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "nd_storage.h"
#include "nd_core1_bridge.h"
#include "ndm_media.h"
#include "ndm_blockcache.h"

/* ---- fake media layer + block cache (core 0's side) ---------------------- */

static int      g_calls;
static uint8_t  g_last_ctrl;
static bool     g_fail_ctrl[NDM_CTRL_COUNT];

static int g_lock_depth;
bool ndm_bcache_read(uint8_t ctrl, uint8_t unit, uint32_t pos, uint8_t *buf, uint32_t len)
{
    (void)unit;
    CHECK(g_lock_depth == 1, "cache read runs under the media lock");
    g_calls++;
    g_last_ctrl = ctrl;
    memset(buf, (int)(0x40u + ctrl), len);       /* the slot's own pattern */
    (void)pos;
    return !g_fail_ctrl[ctrl];
}

bool ndm_bcache_write(uint8_t ctrl, uint8_t unit, uint32_t pos, const uint8_t *buf, uint32_t len)
{
    (void)unit; (void)pos; (void)buf; (void)len;
    g_calls++;
    g_last_ctrl = ctrl;
    return !g_fail_ctrl[ctrl];
}

static int g_lock_max;
void ndm_media_lock(void)   { if (++g_lock_depth > g_lock_max) g_lock_max = g_lock_depth; }
void ndm_media_unlock(void) { g_lock_depth--; }

uint32_t ndm_media_size(ndm_ctrl c, uint8_t u)     { (void)c; (void)u; return 1u << 20; }
bool     ndm_media_readonly(ndm_ctrl c, uint8_t u) { (void)c; (void)u; return false; }
bool     ndm_media_present(ndm_ctrl c, uint8_t u)  { (void)c; (void)u; return true; }
void     ndm_media_info(ndm_ctrl c, uint8_t u, uint32_t *size, bool *ro, bool *present)
{
    (void)c; (void)u;
    if (size)    *size    = 1u << 20;
    if (ro)      *ro      = false;
    if (present) *present = true;
}

/* ---- helpers ---------------------------------------------------------------- */

static void make_read(nd_storage_request *r, uint8_t *buf)
{
    memset(r, 0, sizeof(*r));
    r->op         = ND_STORAGE_READ_BLOCK;
    r->unit       = 0u;
    r->position   = 0u;
    r->buffer     = buf;
    r->byte_count = 16u;
}

int main(void)
{
    const nd_storage_dev *fl  = NULL, *smd = NULL, *smd2 = NULL;
    nd_storage_request    ra, rb, rc;
    static uint8_t        ba[16], bb[16], bc[16];

    nd_core1_bridge_init();
    fl   = nd_core1_bridge_storage_dev((uint8_t)NDM_CTRL_FLOPPY);
    smd  = nd_core1_bridge_storage_dev((uint8_t)NDM_CTRL_SMD);
    smd2 = nd_core1_bridge_storage_dev((uint8_t)NDM_CTRL_SMD_TW1);

    printf("1. two controllers in flight at once\n");
    make_read(&ra, ba);
    make_read(&rb, bb);
    CHECK(fl->start(fl->ctx, &ra), "floppy starts");
    CHECK(smd->start(smd->ctx, &rb), "SMD starts while the floppy op is in flight");
    CHECK(fl->busy(fl->ctx) && smd->busy(smd->ctx), "both busy");
    CHECK(!smd2->busy(smd2->ctx), "the second SMD is idle");
    CHECK(!fl->poll(fl->ctx, &ra), "no reply before core 0 ran");

    printf("2. each reply to its own controller\n");
    g_fail_ctrl[NDM_CTRL_SMD] = true;
    nd_core1_bridge_service();
    CHECK_EQ(g_calls, 2, "core 0 did both ops");
    CHECK(g_lock_max == 1 && g_lock_depth == 0, "each op under the media lock, released");
    CHECK(smd->poll(smd->ctx, &rb), "SMD reply taken (out of order is fine)");
    CHECK(rb.done && rb.error, "SMD gets its own failure");
    CHECK(bb[0] == (uint8_t)(0x40u + NDM_CTRL_SMD), "SMD buffer from the SMD slot");
    CHECK(fl->poll(fl->ctx, &ra), "floppy reply taken");
    CHECK(ra.done && !ra.error, "floppy succeeded");
    CHECK_EQ(ra.result, 16, "floppy result is the byte count");
    CHECK(ba[0] == (uint8_t)(0x40u + NDM_CTRL_FLOPPY), "floppy buffer from the floppy slot");
    CHECK(!fl->busy(fl->ctx) && !smd->busy(smd->ctx), "both idle again");
    g_fail_ctrl[NDM_CTRL_SMD] = false;

    printf("3. one op per controller\n");
    make_read(&ra, ba);
    make_read(&rc, bc);
    CHECK(fl->start(fl->ctx, &ra), "floppy starts");
    CHECK(!fl->start(fl->ctx, &rc), "a second floppy op waits");
    nd_core1_bridge_service();
    CHECK(fl->poll(fl->ctx, &ra), "first done");
    CHECK(fl->start(fl->ctx, &rc), "now the second starts");
    nd_core1_bridge_service();
    CHECK(fl->poll(fl->ctx, &rc) && !rc.error, "second done");

    printf("4. master clear\n");
    make_read(&ra, ba);
    make_read(&rb, bb);
    CHECK(fl->start(fl->ctx, &ra), "floppy starts");
    CHECK(smd2->start(smd2->ctx, &rb), "second SMD starts");
    nd_core1_bridge_storage_abandon();
    CHECK(!nd_core1_bridge_storage_settled(), "not settled: core 0 still has the buffers");
    CHECK(fl->busy(fl->ctx), "abandoned floppy op keeps its slot");
    CHECK(!fl->start(fl->ctx, &rc), "no new floppy op before the reply");
    CHECK(!fl->poll(fl->ctx, &ra), "an abandoned op is never completed");
    nd_core1_bridge_service();
    CHECK(nd_core1_bridge_storage_settled(), "settled once core 0 answered");
    CHECK(!fl->busy(fl->ctx) && !smd2->busy(smd2->ctx), "slots free");
    make_read(&rc, bc);
    CHECK(smd2->start(smd2->ctx, &rc), "a new op starts after the clear");
    nd_core1_bridge_service();
    CHECK(smd2->poll(smd2->ctx, &rc) && !rc.error, "and completes");

    printf("5. unknown slot\n");
    CHECK(nd_core1_bridge_storage_dev((uint8_t)NDM_CTRL_COUNT) == NULL, "no device past the table");

    TD_DONE();
}
