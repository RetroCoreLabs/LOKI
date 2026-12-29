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
    bool     orphan;            /* abandoned by a master clear, still "on core 0" */
    nd_storage_request copy;    /* the op as started: an orphan still moves its bytes */
} host_store;

/* Polls an op takes from start to its reply. Tests raise it to keep an
 * abandoned op "on core 0" for a while (host_storage_set_latency). */
static int g_latency = 2;

void host_storage_set_latency(int polls)
{
    g_latency = (polls < 1) ? 1 : polls;
}

static host_store g_store[NDM_CTRL_COUNT];

/* An op started and not finished (abandoned ones included). */
bool host_storage_busy(void)
{
    unsigned i;
    for (i = 0u; i < (unsigned)NDM_CTRL_COUNT; i++)
        if (g_store[i].pending)
            return true;
    return false;
}

static uint8_t    g_floppy_image[HOST_IMAGE_BYTES];
static bool       g_floppy_loaded = false;
static nd_storage_dev g_sdev[NDM_CTRL_COUNT];

/* A test with every disc controller at work: unit 0 of the second floppy and of
 * the SMD, Winchester and SCSI controllers are there too, with the same first bytes on them. */
bool host_storage_all_units = false;
#define HOST_SMD_BYTES 37877760u        /* 5 heads, 18 sectors, 411 cylinders */
#define HOST_WD_BYTES  14155776u        /* 3 heads, 12 sectors, 384 cylinders */

/* And a tape at SCSI ID 4: blank, with room before the drive warns of the end. */
#define HOST_TAPE_UNIT  4u
#define HOST_TAPE_BYTES (256u * 1024u)
static uint8_t g_tape_image[HOST_TAPE_BYTES];

static bool is_tape(const host_store *s, uint8_t unit)
{
    return host_storage_all_units && s->ctrl == (uint8_t)NDM_CTRL_SCSI && unit == HOST_TAPE_UNIT;
}

static bool unit_attached(const host_store *s, uint8_t unit)
{
    if (is_tape(s, unit))
        return true;
    if (unit != 0u)
        return false;
    return s->ctrl == (uint8_t)NDM_CTRL_FLOPPY ||
           (host_storage_all_units && (s->ctrl == (uint8_t)NDM_CTRL_FLOPPY_TW1 ||
                                       s->ctrl == (uint8_t)NDM_CTRL_SMD ||
                                       s->ctrl == (uint8_t)NDM_CTRL_WD ||
                                       s->ctrl == (uint8_t)NDM_CTRL_SCSI));
}

static bool any_orphan(void);

static bool hs_start(void *ctx, nd_storage_request *req)
{
    host_store *s = (host_store *)ctx;
    if (s->pending || any_orphan())
        return false;           /* the bridge has ONE slot: an orphan holds it */
    s->pending = true;
    s->latency = g_latency;
    s->copy    = *req;
    return true;
}

/* Move the bytes of an op, as core 0 does - into or out of the buffer it
 * was started with, whoever owns that buffer now. */
static bool do_op(const host_store *s, const nd_storage_request *req)
{
    uint8_t *const image = is_tape(s, req->unit) ? g_tape_image : g_floppy_image;

    if (!unit_attached(s, req->unit) ||
        req->position + req->byte_count > (image == g_tape_image ? HOST_TAPE_BYTES : HOST_IMAGE_BYTES))
        return false;
    if (req->op == ND_STORAGE_READ_BLOCK)
        memcpy(req->buffer, image + req->position, req->byte_count);
    else
        memcpy(image + req->position, req->buffer, req->byte_count);
    return true;
}

/* Called when an op is about to be reported as done: a test keeps the disc side
 * busy there, for as long as it likes, and looks at the bus meanwhile. */
void (*host_storage_done_hook)(uint8_t ctrl) = NULL;

static bool hs_poll(void *ctx, nd_storage_request *req)
{
    host_store *s = (host_store *)ctx;
    if (!s->pending || s->orphan)
        return false;
    if (--s->latency > 0)
        return false;
    if (host_storage_done_hook != NULL)
        host_storage_done_hook(s->ctrl);
    s->pending = false;

    if (!do_op(s, req))
    {
        req->error  = true;
        req->result = -1;
        return true;
    }
    req->result = (int32_t)req->byte_count;
    return true;
}

static bool hs_busy(void *ctx)
{
    return ((host_store *)ctx)->pending;
}

/* ---- master clear: the abandoned op (nd_core1_bridge.h) ------------------ */
static bool any_orphan(void)
{
    unsigned i;
    for (i = 0u; i < (unsigned)NDM_CTRL_COUNT; i++)
        if (g_store[i].orphan)
            return true;
    return false;
}

void nd_core1_bridge_storage_abandon(void)
{
    unsigned i;
    for (i = 0u; i < (unsigned)NDM_CTRL_COUNT; i++)
        if (g_store[i].pending)
            g_store[i].orphan = true;
}

/* One call = one poll's worth of "core 0" time for an orphan. When it is
 * done its bytes have moved (into the old buffer) and the slot is free. */
bool nd_core1_bridge_storage_settled(void)
{
    unsigned i;
    bool settled = true;

    for (i = 0u; i < (unsigned)NDM_CTRL_COUNT; i++)
    {
        host_store *s = &g_store[i];

        if (!s->orphan)
            continue;
        if (--s->latency > 0)
        {
            settled = false;
            continue;
        }
        (void)do_op(s, &s->copy);
        s->orphan  = false;
        s->pending = false;
    }
    return settled;
}

/* Called when a controller asks about a unit: a test makes the command that
 * asks take time with it. */
void (*host_storage_info_hook)(uint8_t ctrl) = NULL;

static bool hs_info(void *ctx, uint8_t unit, uint64_t *sz, bool *ro, bool *att)
{
    host_store *s = (host_store *)ctx;
    const bool here = unit_attached(s, unit);
    if (host_storage_info_hook != NULL)
        host_storage_info_hook(s->ctrl);
    if (sz)  *sz  = !here ? 0u : (s->ctrl == (uint8_t)NDM_CTRL_SMD) ? HOST_SMD_BYTES :
                       (s->ctrl == (uint8_t)NDM_CTRL_WD) ? HOST_WD_BYTES :
                       is_tape(s, unit) ? HOST_TAPE_BYTES : HOST_IMAGE_BYTES;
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
        memset(g_tape_image, 0xFF, sizeof g_tape_image);
        g_floppy_loaded = true;
    }
    g_store[ctrl].ctrl    = ctrl;
    g_store[ctrl].pending = false;
    g_store[ctrl].orphan  = false;
    g_sdev[ctrl].start = hs_start;
    g_sdev[ctrl].poll  = hs_poll;
    g_sdev[ctrl].busy  = hs_busy;
    g_sdev[ctrl].info  = hs_info;
    g_sdev[ctrl].ctx   = &g_store[ctrl];
    return &g_sdev[ctrl];
}

/* nd_devices_init() asks the media layer which slot serves a controller.
 * The real table is in ndm_media.c (FatFs, not linked here); this answers the
 * same for every disc kind at every thumbwheel that table has, so a test can
 * tell "no slot" apart from "no room in the firmware". */
int ndm_media_slot(const char *kind, uint8_t tw)
{
    if (strcmp(kind, "floppy") == 0)
        return (tw == 0u) ? (int)NDM_CTRL_FLOPPY : (tw == 1u) ? (int)NDM_CTRL_FLOPPY_TW1 : -1;
    if (strcmp(kind, "smd") == 0)
        return (tw == 0u) ? (int)NDM_CTRL_SMD
             : (tw <= 3u) ? (int)NDM_CTRL_SMD_TW1 + (int)tw - 1 : -1;
    if (strcmp(kind, "wd") == 0)
        return (tw == 0u) ? (int)NDM_CTRL_WD : (tw == 1u) ? (int)NDM_CTRL_WD_TW1 : -1;
    if (strcmp(kind, "scsi") == 0)
        return (tw == 0u) ? (int)NDM_CTRL_SCSI
             : (tw <= 3u) ? (int)NDM_CTRL_SCSI_TW1 + (int)tw - 1 : -1;
    return -1;
}
