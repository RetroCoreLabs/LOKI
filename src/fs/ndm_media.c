/**************************************************************************
** MEDIA / IMAGE MANAGER - see ndm_media.h and                           **
** docs/STORAGE-AND-MEDIA.md (was MEDIA-MANAGER.md).                     **
**                                                                        **
** State is a [slot][unit] table, one slot per disc controller instance;  **
** each open image keeps a FatFs file object open (block IO is a seek +    **
** read, not an open per request) and holds one ndm_fs reference for its   **
** lifetime. The file objects (each with a 512-byte buffer) come from a    **
** fixed pool of NDM_MEDIA_OPEN_MAX, not one per unit: SRAM is short.      **
** Attach replaces atomically: the new file is opened FIRST, so a failed   **
** attach leaves the old image untouched.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>   /* strtol */

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "ff.h"
#include "ndm_fs.h"
#include "ndm_media.h"
#include "ndm_in_use.h"        /* where on the card a file is */
#include "ndm_media_parse.h"   /* pure config-line parser (host-tested) */
#include "ndm_blockcache.h"    /* PSRAM write-through block cache (GAP C) */

#define NDM_MEDIA_MAX_UNITS 7          /* max over all controllers (scsi 0-6) */
#define NDM_CFG_PATH        "/ndm.cfg"

/* One slot's identity + default-image recipe. */
typedef struct
{
    const char *name;      /* "floppy"                        */
    const char *folder;    /* "/floppy"                       */
    const char *prefix;    /* "FLOPPY"  (default file prefix) */
    const char *ext;       /* ".IMG"                          */
    uint8_t     units;     /* number of units                 */
    uint8_t     tw;        /* thumbwheel of this controller   */
} media_ctrl_desc;

/* Keep in lockstep with ndm_ctrl. Folders are lowercase; default filenames
 * follow Ronny's naming (floppy/smd/scsi upper + .IMG; wd lower + .img).
 * Units: what the NDDeviceCore controller can select. */
static const media_ctrl_desc CTRL[NDM_CTRL_COUNT] = {
    { "floppy", "/floppy", "FLOPPY", ".IMG", 4, 0 },
    { "smd",    "/smd",    "SMD",    ".IMG", 4, 0 },
    { "scsi",   "/scsi",   "SCSI",   ".IMG", 7, 0 },
    { "wd",     "/wd",     "wd",     ".img", 2, 0 },
    { "floppy", "/floppy", "FLOPPY", ".IMG", 4, 1 },
    { "smd",    "/smd",    "SMD",    ".IMG", 4, 1 },
    { "smd",    "/smd",    "SMD",    ".IMG", 4, 2 },
    { "smd",    "/smd",    "SMD",    ".IMG", 4, 3 },
    { "wd",     "/wd",     "wd",     ".img", 2, 1 },
    { "scsi",   "/scsi",   "SCSI",   ".IMG", 7, 1 },
    { "scsi",   "/scsi",   "SCSI",   ".IMG", 7, 2 },
    { "scsi",   "/scsi",   "SCSI",   ".IMG", 7, 3 },
};

/* The file object pool. */
static FIL  g_fil[NDM_MEDIA_OPEN_MAX];
static bool g_fil_used[NDM_MEDIA_OPEN_MAX];

static FIL *fil_take(void)
{
    int i;
    for (i = 0; i < NDM_MEDIA_OPEN_MAX; i++)
        if (!g_fil_used[i])
        {
            g_fil_used[i] = true;
            return &g_fil[i];
        }
    return NULL;
}

static void fil_give(FIL *f)
{
    int i;
    for (i = 0; i < NDM_MEDIA_OPEN_MAX; i++)
        if (f == &g_fil[i])
            g_fil_used[i] = false;
}

static ndm_media_change_fn g_change_hook = NULL;

static SemaphoreHandle_t g_media_lock = NULL;   /* made once at boot (heap) */

void ndm_media_lock(void)
{
    if (g_media_lock != NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        (void)xSemaphoreTakeRecursive(g_media_lock, portMAX_DELAY);
}

void ndm_media_unlock(void)
{
    if (g_media_lock != NULL && xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED)
        (void)xSemaphoreGiveRecursive(g_media_lock);
}

/* Per-unit state. The file object (from the pool) is kept open while attached. */
typedef struct
{
    char     name[NDM_NAME_MAX];   /* attached name (as given), "" if empty */
    FIL     *fil;
    bool     open;
    bool     ro;                   /* opened read-only                      */
    bool     active;               /* bound to a live controller (write-lock) */
    uint32_t size;
} media_unit;

static media_unit g_units[NDM_CTRL_COUNT][NDM_MEDIA_MAX_UNITS];

/* --- helpers ----------------------------------------------------------- */

static media_unit *unit_at(ndm_ctrl c, uint8_t u)
{
    if ((int)c < 0 || c >= NDM_CTRL_COUNT)
        return NULL;
    if (u >= CTRL[c].units)
        return NULL;
    return &g_units[c][u];
}

/* Resolve a folder-relative or absolute name into a full path. */
static void resolve_path(ndm_ctrl c, const char *filename, char *out, size_t n)
{
    if (filename[0] == '/')
        snprintf(out, n, "%s", filename);
    else
        snprintf(out, n, "%s/%s", CTRL[c].folder, filename);
}

/* Is the file kept at `at` (its first cluster) open in a drive other than this
 * one? By place, because a file has several names (see ndm_in_use.c); by name as
 * well, because an empty file has no place. */
static bool in_other_drive(ndm_ctrl c, uint8_t u, const char *path, uint32_t at, char *where, size_t n)
{
    char    other[96];
    int     i;
    uint8_t k;

    for (i = 0; i < NDM_CTRL_COUNT; i++)
        for (k = 0u; k < CTRL[i].units; k++)
        {
            const media_unit *m = &g_units[i][k];

            if (!m->open || (i == (int)c && k == u))
                continue;                     /* its own drive: opening it again is fine */
            resolve_path((ndm_ctrl)i, m->name, other, sizeof other);
            if ((at != 0u && m->fil->obj.sclust == at) || strcasecmp(other, path) == 0)
            {
                const bool scsi = strcmp(CTRL[i].name, "scsi") == 0;

                snprintf(where, n, "%s controller %u, %s %u",
                         (strcmp(CTRL[i].name, "wd") == 0) ? "winchester" : CTRL[i].name,
                         (unsigned)CTRL[i].tw, scsi ? "SCSI ID" : "drive", (unsigned)k);
                return true;
            }
        }
    return false;
}

bool ndm_media_elsewhere(ndm_ctrl ctrl, uint8_t unit, const char *filename, char *where, size_t n)
{
    char path[96];
    bool yes = false;

    if (unit_at(ctrl, unit) == NULL || filename == NULL || filename[0] == '\0')
        return false;
    resolve_path(ctrl, filename, path, sizeof path);
    ndm_media_lock();
    if (ndm_fs_mount() == FR_OK)
    {
        yes = in_other_drive(ctrl, unit, path, ndm_place_of(path), where, n);
        ndm_fs_unmount();
    }
    ndm_media_unlock();
    return yes;
}

/* Open (or replace) an image on a unit. persist controls the /ndm.cfg write
 * (off while loading the config, so we don't rewrite it per line). */
static bool media_open(ndm_ctrl c, uint8_t u, const char *filename, bool persist)
{
    media_unit *m = unit_at(c, u);
    char        path[96];
    FIL        *nf;
    FRESULT     fr;
    bool        ro = false;
    char        where[48];

    if (m == NULL || filename == NULL || filename[0] == '\0')
        return false;

    resolve_path(c, filename, path, sizeof path);

    nf = fil_take();
    if (nf == NULL)
    {
        printf("media: %d images already open (the most at once)\r\n", NDM_MEDIA_OPEN_MAX);
        return false;
    }
    if (ndm_fs_mount() != FR_OK)
    {
        fil_give(nf);
        return false;                         /* no card */
    }

    /* Open the NEW file first - old image stays intact if this fails. */
    fr = f_open(nf, path, FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        fr = f_open(nf, path, FA_READ);       /* fall back to read-only */
        ro = true;
    }
    if (fr != FR_OK)
    {
        fil_give(nf);
        ndm_fs_unmount();                     /* release the ref we took */
        return false;
    }

    if (in_other_drive(c, u, path, nf->obj.sclust, where, sizeof where))
    {
        printf("media: %s is already in %s; not put in a second drive\r\n", filename, where);
        f_close(nf);
        fil_give(nf);
        ndm_fs_unmount();
        return false;
    }

    if (m->open)                              /* drop the previous image */
    {
        f_close(m->fil);
        fil_give(m->fil);
        ndm_fs_unmount();                     /* release its ref         */
    }

    m->fil  = nf;
    m->open = true;
    m->ro   = ro;
    m->size = (uint32_t)f_size(m->fil);
    snprintf(m->name, sizeof m->name, "%s", filename);

    /* The media under this (ctrl,unit) just changed - drop any cached lines from
     * the previous image so a read can't return stale data. */
    ndm_bcache_invalidate((uint8_t)c, u);

    if (persist && g_change_hook != NULL)
        g_change_hook(c, u, m->name);
    return true;
}

void ndm_media_set_change_hook(ndm_media_change_fn fn)
{
    g_change_hook = fn;
}

bool ndm_media_attach_quiet(ndm_ctrl ctrl, uint8_t unit, const char *filename)
{
    bool ok;
    ndm_media_lock();
    ok = media_open(ctrl, unit, filename, false);
    ndm_media_unlock();
    return ok;
}

int ndm_media_slot(const char *kind, uint8_t tw)
{
    int i;
    if (kind != NULL && strcasecmp(kind, "winchester") == 0)
        kind = "wd";
    for (i = 0; i < NDM_CTRL_COUNT; i++)
        if (kind != NULL && strcasecmp(kind, CTRL[i].name) == 0 && CTRL[i].tw == tw)
            return i;
    return -1;
}

uint8_t ndm_media_ctrl_tw(ndm_ctrl ctrl)
{
    return ((int)ctrl >= 0 && ctrl < NDM_CTRL_COUNT) ? CTRL[ctrl].tw : 0u;
}

/* --- init -------------------------------------------------------------- */

void ndm_media_init(void)
{
    memset(g_units, 0, sizeof(g_units));
    memset(g_fil_used, 0, sizeof(g_fil_used));
    if (g_media_lock == NULL)
        g_media_lock = xSemaphoreCreateRecursiveMutex();
}

/* --- attachment / discovery -------------------------------------------- */

int ndm_media_list(ndm_ctrl ctrl, char names[][NDM_NAME_MAX], int max)
{
    DIR     dir;
    FILINFO fno;
    int     n = 0;

    if ((int)ctrl < 0 || ctrl >= NDM_CTRL_COUNT)
        return -1;
    if (ndm_fs_mount() != FR_OK)
        return -1;
    if (f_opendir(&dir, CTRL[ctrl].folder) != FR_OK)
    {
        ndm_fs_unmount();
        return -1;                            /* no such folder */
    }

    for (;;)
    {
        const char *dot;

        /* FatFs does not clear the name at the end of the folder: without this
         * the last name comes back for ever (see dos_dir() in src/app/dos.c). */
        fno.fname[0] = '\0';
        if (f_readdir(&dir, &fno) != FR_OK || fno.fname[0] == '\0')
            break;
        if (fno.fattrib & AM_DIR)
            continue;
        dot = strrchr(fno.fname, '.');
        if (dot != NULL && strcasecmp(dot, ".img") == 0)
        {
            if (n < max)
                snprintf(names[n], NDM_NAME_MAX, "%s", fno.fname);
            n++;
        }
    }

    f_closedir(&dir);
    ndm_fs_unmount();
    return n;
}

bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename)
{
    bool ok;
    ndm_media_lock();
    ok = media_open(ctrl, unit, filename, true);
    ndm_media_unlock();
    return ok;
}

static bool media_eject(ndm_ctrl ctrl, uint8_t unit);

bool ndm_media_eject(ndm_ctrl ctrl, uint8_t unit)
{
    bool ok;
    ndm_media_lock();
    ok = media_eject(ctrl, unit);
    ndm_media_unlock();
    return ok;
}

static bool media_eject(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    if (m == NULL || !m->open)
        return false;
    f_close(m->fil);
    fil_give(m->fil);
    m->fil    = NULL;
    m->open   = false;
    m->ro     = false;
    m->active = false;
    m->size   = 0;
    m->name[0] = '\0';
    ndm_bcache_invalidate((uint8_t)ctrl, unit);   /* drop the ejected image's lines */
    ndm_fs_unmount();                         /* release this image's ref */
    if (g_change_hook != NULL)
        g_change_hook(ctrl, unit, NULL);
    return true;
}

const char *ndm_media_attached(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open) ? m->name : NULL;
}

/* --- block IO ---------------------------------------------------------- */

bool ndm_media_read(ndm_ctrl ctrl, uint8_t unit, uint32_t pos,
                    uint8_t *buf, uint32_t len)
{
    media_unit *m;
    UINT br = 0;
    bool ok = false;

    ndm_media_lock();                         /* seek + read as one */
    m = unit_at(ctrl, unit);
    if (m != NULL && m->open && buf != NULL &&
        f_lseek(m->fil, pos) == FR_OK &&
        f_read(m->fil, buf, len, &br) == FR_OK)
        ok = (br == len);
    ndm_media_unlock();
    return ok;
}

bool ndm_media_write(ndm_ctrl ctrl, uint8_t unit, uint32_t pos,
                     const uint8_t *buf, uint32_t len)
{
    media_unit *m;
    UINT bw = 0;
    bool ok = false;

    ndm_media_lock();                         /* seek + write as one */
    m = unit_at(ctrl, unit);
    /* Refuse when read-only OR live: a bus-bound unit is being served to a
     * running OS whose cache we must not undercut (see ndm_media.h). */
    if (m != NULL && m->open && !m->ro && !m->active && buf != NULL &&
        f_lseek(m->fil, pos) == FR_OK &&
        f_write(m->fil, buf, len, &bw) == FR_OK)
    {
        f_sync(m->fil);                       /* flush - writes are rare */
        ok = (bw == len);
    }
    ndm_media_unlock();
    return ok;
}

uint32_t ndm_media_size(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open) ? m->size : 0;
}

/* --- PSRAM block-cache backing ----------------------------------------- *
 * The cache sits BETWEEN the storage bridge and these functions: the bridge
 * calls ndm_bcache_read/write, which serve from PSRAM and fall through to these
 * adapters on a miss / for the write-through. The `ctrl` arrives as a uint8_t
 * (the cache is media-type-agnostic); we cast it back to ndm_ctrl. */
static bool bcache_be_read(void *ctx, uint8_t c, uint8_t u,
                           uint32_t pos, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    return ndm_media_read((ndm_ctrl)c, u, pos, buf, len);
}
static bool bcache_be_write(void *ctx, uint8_t c, uint8_t u,
                            uint32_t pos, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    return ndm_media_write((ndm_ctrl)c, u, pos, buf, len);
}
static uint32_t bcache_be_size(void *ctx, uint8_t c, uint8_t u)
{
    (void)ctx;
    return ndm_media_size((ndm_ctrl)c, u);
}

/* Wire the block cache to this media layer. Call once at boot (after the FAT
 * layer is up). Safe with no PSRAM (the cache disables to pass-through) and no
 * card (the backing simply reports absent units). */
void ndm_media_cache_arm(void)
{
    static const ndm_bcache_backing be = {
        bcache_be_read, bcache_be_write, bcache_be_size, NULL
    };
    ndm_bcache_init(&be);
}

bool ndm_media_present(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open);
}

bool ndm_media_readonly(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open && m->ro);
}

void ndm_media_info(ndm_ctrl ctrl, uint8_t unit,
                    uint32_t *size, bool *readonly, bool *present)
{
    const media_unit *m  = unit_at(ctrl, unit);
    const bool        in = (m != NULL && m->open);

    if (size != NULL)
        *size = in ? m->size : 0u;
    if (readonly != NULL)
        *readonly = in && m->ro;
    if (present != NULL)
        *present = in;
}

/* --- live / write lock -------------------------------------------------- */

void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active)
{
    media_unit *m = unit_at(ctrl, unit);
    if (m != NULL)
        m->active = active;
}

bool ndm_media_active(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open && m->active);
}

bool ndm_media_writable(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    return (m != NULL && m->open && !m->ro && !m->active);
}

/* --- config ------------------------------------------------------------ */

/* Map a controller name (case-insensitive) to its thumbwheel-0 slot, or -1.
 * The old /ndm.cfg knows only one controller of each kind. */
static int ctrl_from_name(const char *name)
{
    return ndm_media_slot(name, 0u);
}

/* Parse one "ctrl.unit = filename" line (in place; skips blanks and #). */
static void parse_cfg_line(char *line)
{
    /* Pure parse (whitespace/split/EOL) is host-tested in ndm_media_parse.c;
     * only the controller-table lookup + unit range check + open stay here. */
    ndm_cfg_line p = ndm_media_parse_cfg_line(line);
    int c;

    if (!p.valid)
        return;
    c = ctrl_from_name(p.ctrl_name);
    if (c < 0)
        return;
    if (p.unit < 0 || p.unit >= CTRL[c].units)
        return;

    media_open((ndm_ctrl)c, (uint8_t)p.unit, p.value, false);
}

/* Fill still-empty units from their default image, if that file exists.
 * Thumbwheel-0 slots only: the default names carry no thumbwheel. */
void ndm_media_apply_defaults(void)
{
    int c;
    uint8_t u;
    for (c = 0; c < NDM_CTRL_COUNT; c++)
    {
        if (CTRL[c].tw != 0u)
            continue;
        for (u = 0; u < CTRL[c].units; u++)
        {
            media_unit *m = &g_units[c][u];
            char name[NDM_NAME_MAX], path[96];
            FILINFO fno;
            if (m->open)
                continue;
            snprintf(name, sizeof name, "%s%u%s", CTRL[c].prefix, (unsigned)u, CTRL[c].ext);
            snprintf(path, sizeof path, "%s/%s", CTRL[c].folder, name);
            if (f_stat(path, &fno) == FR_OK)
                media_open((ndm_ctrl)c, u, name, false);
        }
    }
}

void ndm_media_config_load(void)
{
    FIL  f;
    char line[128];

    if (ndm_fs_mount() != FR_OK)
        return;                               /* no card - all units empty */

    if (f_open(&f, NDM_CFG_PATH, FA_READ) == FR_OK)
    {
        while (f_gets(line, sizeof line, &f) != NULL)
            parse_cfg_line(line);
        f_close(&f);
    }
    ndm_media_apply_defaults();               /* fill units the cfg left empty */

    ndm_fs_unmount();
}

void ndm_media_config_save(void)
{
    FIL f;
    int c;
    uint8_t u;

    if (ndm_fs_mount() != FR_OK)
        return;

    if (f_open(&f, NDM_CFG_PATH, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        f_puts("# NDModulE media config - controller.unit = image filename\r\n", &f);
        for (c = 0; c < NDM_CTRL_COUNT; c++)
            for (u = 0; u < CTRL[c].units && CTRL[c].tw == 0u; u++)
                if (g_units[c][u].open)
                    f_printf(&f, "%s.%u = %s\r\n",
                             CTRL[c].name, (unsigned)u, g_units[c][u].name);
        f_close(&f);
    }

    ndm_fs_unmount();
}

/* --- descriptor introspection ------------------------------------------ */

const char *ndm_media_ctrl_name(ndm_ctrl ctrl)
{
    return ((int)ctrl >= 0 && ctrl < NDM_CTRL_COUNT) ? CTRL[ctrl].name : "?";
}

const char *ndm_media_ctrl_folder(ndm_ctrl ctrl)
{
    return ((int)ctrl >= 0 && ctrl < NDM_CTRL_COUNT) ? CTRL[ctrl].folder : "?";
}

uint8_t ndm_media_ctrl_units(ndm_ctrl ctrl)
{
    return ((int)ctrl >= 0 && ctrl < NDM_CTRL_COUNT) ? CTRL[ctrl].units : 0;
}
