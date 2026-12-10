/**************************************************************************
** HOST TEST STUB - the storage half of nd_core1_bridge                  **
**                                                                       **
** On the RP2350, nd_core1_bridge_storage_dev(ctrl) hands each block      **
** controller a backend that marshals its block reads and writes to core  **
** 0 (FatFs on the SD card). On the host there is no core 0 and no card,  **
** so this file serves the same nd_storage_dev from a RAM image:          **
**                                                                       **
**   NDM_CTRL_FLOPPY unit 0 - the first 2048 bytes of the real bootable   **
**                            diskette (fixture_floppy_head.h), the rest  **
**                            of a 8 KB image zero                         **
**   every other controller / unit - no media attached                    **
**                                                                       **
** One request at a time, finished two polls after it starts, like the     **
** bridge's single core-0 worker. Used only by test_pio_devices.c; the     **
** char half of the bridge stays in host_stubs.c.                         **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "nd_storage.h"
#include "nd_core1_bridge.h"
#include "ndm_media.h"

#include "fixture_floppy_head.h"

#define HOST_IMAGE_BYTES 8192u

typedef struct
{
    uint8_t  ctrl;
    bool     pending;
    int      latency;
} host_store;

static uint8_t    g_floppy_image[HOST_IMAGE_BYTES];
static bool       g_floppy_loaded = false;
static host_store g_store[NDM_CTRL_COUNT];
static nd_storage_dev g_sdev[NDM_CTRL_COUNT];

static bool unit_attached(const host_store *s, uint8_t unit)
{
    return s->ctrl == (uint8_t)NDM_CTRL_FLOPPY && unit == 0u;
}

static bool hs_start(void *ctx, nd_storage_request *req)
{
    host_store *s = (host_store *)ctx;
    (void)req;
    if (s->pending)
        return false;
    s->pending = true;
    s->latency = 2;
    return true;
}

static bool hs_poll(void *ctx, nd_storage_request *req)
{
    host_store *s = (host_store *)ctx;
    if (!s->pending)
        return false;
    if (--s->latency > 0)
        return false;
    s->pending = false;

    if (!unit_attached(s, req->unit) ||
        req->position + req->byte_count > HOST_IMAGE_BYTES)
    {
        req->error  = true;
        req->result = -1;
        return true;
    }
    if (req->op == ND_STORAGE_READ_BLOCK)
        memcpy(req->buffer, g_floppy_image + req->position, req->byte_count);
    else
        memcpy(g_floppy_image + req->position, req->buffer, req->byte_count);
    req->result = (int32_t)req->byte_count;
    return true;
}

static bool hs_busy(void *ctx)
{
    return ((host_store *)ctx)->pending;
}

static bool hs_info(void *ctx, uint8_t unit, uint64_t *sz, bool *ro, bool *att)
{
    host_store *s = (host_store *)ctx;
    const bool here = unit_attached(s, unit);
    if (sz)  *sz  = here ? HOST_IMAGE_BYTES : 0u;
    if (ro)  *ro  = false;
    if (att) *att = here;
    return true;
}

const nd_storage_dev *nd_core1_bridge_storage_dev(uint8_t ctrl)
{
    if (ctrl >= (uint8_t)NDM_CTRL_COUNT)
        return NULL;
    if (!g_floppy_loaded)
    {
        memcpy(g_floppy_image, FLOPPY_IMG_HEAD, FLOPPY_IMG_HEAD_BYTES);
        g_floppy_loaded = true;
    }
    g_store[ctrl].ctrl    = ctrl;
    g_store[ctrl].pending = false;
    g_sdev[ctrl].start = hs_start;
    g_sdev[ctrl].poll  = hs_poll;
    g_sdev[ctrl].busy  = hs_busy;
    g_sdev[ctrl].info  = hs_info;
    g_sdev[ctrl].ctx   = &g_store[ctrl];
    return &g_sdev[ctrl];
}
