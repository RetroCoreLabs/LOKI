/**************************************************************************
** MEDIA / IMAGE MANAGER - see ndm_media.h and                           **
** docs/STORAGE-AND-MEDIA.md (was MEDIA-MANAGER.md).                                          **
**                                                                        **
** State is a [controller][unit] table; each open image keeps its FIL open **
** (block IO is a seek + read, not an open per request) and holds one       **
** ndm_fs reference for its lifetime. Attach replaces atomically: the new   **
** file is opened FIRST, so a failed attach leaves the old image untouched. **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>   /* strtol */

#include "ff.h"
#include "ndm_fs.h"
#include "ndm_media.h"
#include "ndm_media_parse.h"   /* pure config-line parser (host-tested) */
#include "ndm_blockcache.h"    /* PSRAM write-through block cache (GAP C) */

#define NDM_MEDIA_MAX_UNITS 7          /* max over all controllers (scsi 0-6) */
#define NDM_CFG_PATH        "/ndm.cfg"

/* One controller's identity + default-image recipe. */
typedef struct
{
    const char *name;      /* "floppy"                        */
    const char *folder;    /* "/floppy"                       */
    const char *prefix;    /* "FLOPPY"  (default file prefix) */
    const char *ext;       /* ".IMG"                          */
    uint8_t     units;     /* number of units                 */
} media_ctrl_desc;

/* Keep in lockstep with ndm_ctrl. Folders are lowercase; default filenames
 * follow Ronny's naming (floppy/smd/scsi upper + .IMG; wd lower + .img). */
static const media_ctrl_desc CTRL[NDM_CTRL_COUNT] = {
    { "floppy", "/floppy", "FLOPPY", ".IMG", 2 },
    { "smd",    "/smd",    "SMD",    ".IMG", 5 },
    { "scsi",   "/scsi",   "SCSI",   ".IMG", 7 },
    { "wd",     "/wd",     "wd",     ".img", 4 },
};

/* Per-unit state. FIL is kept open while attached. */
typedef struct
{
    char     name[NDM_NAME_MAX];   /* attached name (as given), "" if empty */
    FIL      fil;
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

/* Open (or replace) an image on a unit. persist controls the /ndm.cfg write
 * (off while loading the config, so we don't rewrite it per line). */
static bool media_open(ndm_ctrl c, uint8_t u, const char *filename, bool persist)
{
    media_unit *m = unit_at(c, u);
    char        path[96];
    FIL         nf;
    FRESULT     fr;
    bool        ro = false;

    if (m == NULL || filename == NULL || filename[0] == '\0')
        return false;

    resolve_path(c, filename, path, sizeof path);

    if (ndm_fs_mount() != FR_OK)
        return false;                         /* no card */

    /* Open the NEW file first - old image stays intact if this fails. */
    fr = f_open(&nf, path, FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        fr = f_open(&nf, path, FA_READ);      /* fall back to read-only */
        ro = true;
    }
    if (fr != FR_OK)
    {
        ndm_fs_unmount();                     /* release the ref we took */
        return false;
    }

    if (m->open)                              /* drop the previous image */
    {
        f_close(&m->fil);
        ndm_fs_unmount();                     /* release its ref         */
    }

    m->fil  = nf;                             /* FIL is self-contained; copy ok */
    m->open = true;
    m->ro   = ro;
    m->size = (uint32_t)f_size(&m->fil);
    snprintf(m->name, sizeof m->name, "%s", filename);

    /* The media under this (ctrl,unit) just changed - drop any cached lines from
     * the previous image so a read can't return stale data. */
    ndm_bcache_invalidate((uint8_t)c, u);

    if (persist)
        ndm_media_config_save();
    return true;
}

/* --- init -------------------------------------------------------------- */

void ndm_media_init(void)
{
    memset(g_units, 0, sizeof(g_units));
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

    while (f_readdir(&dir, &fno) == FR_OK && fno.fname[0] != '\0')
    {
        const char *dot;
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
    return media_open(ctrl, unit, filename, true);
}

bool ndm_media_eject(ndm_ctrl ctrl, uint8_t unit)
{
    media_unit *m = unit_at(ctrl, unit);
    if (m == NULL || !m->open)
        return false;
    f_close(&m->fil);
    m->open   = false;
    m->ro     = false;
    m->active = false;
    m->size   = 0;
    m->name[0] = '\0';
    ndm_bcache_invalidate((uint8_t)ctrl, unit);   /* drop the ejected image's lines */
    ndm_fs_unmount();                         /* release this image's ref */
    ndm_media_config_save();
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
    media_unit *m = unit_at(ctrl, unit);
    UINT br;
    if (m == NULL || !m->open || buf == NULL)
        return false;
    if (f_lseek(&m->fil, pos) != FR_OK)
        return false;
    if (f_read(&m->fil, buf, len, &br) != FR_OK)
        return false;
    return br == len;
}

bool ndm_media_write(ndm_ctrl ctrl, uint8_t unit, uint32_t pos,
                     const uint8_t *buf, uint32_t len)
{
    media_unit *m = unit_at(ctrl, unit);
    UINT bw;
    /* Refuse when read-only OR live: a bus-bound unit is being served to a
     * running OS whose cache we must not undercut (see ndm_media.h). */
    if (m == NULL || !m->open || m->ro || m->active || buf == NULL)
        return false;
    if (f_lseek(&m->fil, pos) != FR_OK)
        return false;
    if (f_write(&m->fil, buf, len, &bw) != FR_OK)
        return false;
    f_sync(&m->fil);                          /* flush - writes are rare */
    return bw == len;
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

/* Map a controller name (case-insensitive) to its enum, or -1. */
static int ctrl_from_name(const char *name)
{
    int i;
    for (i = 0; i < NDM_CTRL_COUNT; i++)
        if (strcasecmp(name, CTRL[i].name) == 0)
            return i;
    return -1;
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

/* Fill still-empty units from their default image, if that file exists. */
static void apply_defaults(void)
{
    int c;
    uint8_t u;
    for (c = 0; c < NDM_CTRL_COUNT; c++)
    {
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
    apply_defaults();                         /* fill units the cfg left empty */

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
            for (u = 0; u < CTRL[c].units; u++)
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
