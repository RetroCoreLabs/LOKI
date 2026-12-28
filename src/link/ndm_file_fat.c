/**************************************************************************
** FILES FOR THE ESP32 - the SD card end. See ndm_file_fat.h.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "ndm_file_fat.h"
#include "ndm_file.h"

#if NDM_ENABLE_FAT

#include "ndm_fs.h"
#include "ndm_media.h"
#include "ndm_dbglog.h"
#if NDM_ENABLE_BUSSIM
#include "nd_core1_bridge.h"
#endif

#define FILE_TASK_STACK  4096
#define FILE_TASK_PRIO   tskIDLE_PRIORITY   /* below the discs' service task */
#define FILE_CORE0_MASK  ((UBaseType_t)(1u << 0))
#define IDLE_WAIT_MS     50u

/* Stand back until the discs have been quiet this long. With discs that are
 * never quiet, one piece (4 KB) per TURN_MAX_MS still goes, between two disc
 * accesses, so that a transfer ends some day instead of being cut. */
#define QUIET_MS         20u
#define TURN_MAX_MS      500u

#define PART             ".part"
#define LOG_FILE         "/log.txt"         /* ndm_dbglog.c */

static ndm_file_srv      s_srv;
static SemaphoreHandle_t s_lock;
static TaskHandle_t      s_link;
static TaskHandle_t      s_task;

/* The one open file or folder; only the task below uses these. */
static FIL     s_file;
static DIR     s_dir;
static uint8_t s_mode;
static char    s_path[NDM_FILE_PATH_MAX + 1u];
static char    s_part[NDM_FILE_PATH_MAX + sizeof(PART)];
static FILINFO s_fi;

static void f_lock(void *c)    { (void)c; (void)xSemaphoreTake(s_lock, portMAX_DELAY); }
static void f_unlock(void *c)  { (void)c; (void)xSemaphoreGive(s_lock); }
static void f_changed(void *c) { (void)c; xTaskNotifyGive(s_link); }

static void f_wait_turn(void *c)
{
#if NDM_ENABLE_BUSSIM
    static uint32_t   last_count;       /* disc accesses seen, and when that changed */
    static TickType_t last_use;
    TickType_t        start = xTaskGetTickCount();

    for (;;)
    {
        TickType_t now  = xTaskGetTickCount();
        uint32_t   n    = nd_core1_bridge_io_count();
        bool       wait = nd_core1_bridge_storage_waiting();

        if (n != last_count || wait)
        {
            last_count = n;
            last_use   = now;
        }
        if (!wait && (now - last_use >= pdMS_TO_TICKS(QUIET_MS) || now - start >= pdMS_TO_TICKS(TURN_MAX_MS)))
            break;
        vTaskDelay(1);
    }
#endif
    (void)c;
}

static uint8_t code_of(FRESULT r)
{
    switch (r)
    {
    case FR_OK:              return 0u;
    case FR_NO_FILE:
    case FR_NO_PATH:         return NDM_LINK_ERR_NOT_FOUND;
    case FR_INVALID_NAME:    return NDM_LINK_ERR_BAD_DATA;
    case FR_EXIST:           return NDM_LINK_ERR_EXISTS;
    case FR_WRITE_PROTECTED: return NDM_LINK_ERR_READ_ONLY;
    case FR_NOT_READY:
    case FR_NO_FILESYSTEM:
    case FR_NOT_ENABLED:     return NDM_LINK_ERR_NO_CARD;
    case FR_TIMEOUT:
    case FR_LOCKED:          return NDM_LINK_ERR_BUSY;
    default:                 return NDM_LINK_ERR_FAILED;
    }
}

/* FatFs fills in s_fi.fname only when there is something to fill in: at the end
 * of a folder, and for a name that is 8.3 only, it leaves or uses what is there
 * (see dos_dir() in dos.c). So clear it before every call, always through these. */
static FRESULT stat_path(const char *path)
{
    s_fi.fname[0] = '\0';
    return f_stat(path, &s_fi);
}

static FRESULT next_entry(void)
{
    s_fi.fname[0] = '\0';
    return f_readdir(&s_dir, &s_fi);
}

/* Where the card keeps a file's or a folder's data: its first cluster. A file
 * has more names than its own (the short one, "LONGNA~1.IMG"; other capitals;
 * a dot at the end), and f_stat() answers with the name it was asked for, so
 * names cannot tell whether two are the same file; this can.
 * 0: not there, or an empty file. */
static uint32_t place_of(const char *path)
{
    static union { FIL file; DIR dir; } u;
    uint32_t at = 0u;

    if (f_opendir(&u.dir, path) == FR_OK)
    {
        at = u.dir.obj.sclust;
        (void)f_closedir(&u.dir);
    }
    else if (f_open(&u.file, path, FA_READ) == FR_OK)
    {
        at = u.file.obj.sclust;
        (void)f_close(&u.file);
    }
    return at;
}

/* Is `path` the thing kept at `at`, or inside it? */
static bool inside(const char *path, uint32_t at)
{
    static char part[NDM_NAME_MAX + NDM_FILE_PATH_MAX + 1u];
    size_t      n;

    if (at == 0u)
        return false;
    for (n = 1u; n < sizeof(part); n++)
        if (path[n] == '/' || path[n] == '\0')
        {
            memcpy(part, path, n);
            part[n] = '\0';
            if (place_of(part) == at)
                return true;
            if (path[n] == '\0')
                break;
        }
    return false;
}

/* Is an attached image this file, or inside this folder? `surely` also finds it
 * under its other names, which costs reads of the card. */
static bool in_use(const char *path, bool surely, bool *writable)
{
    static char full[2u * NDM_NAME_MAX + 32u];
    uint32_t    at   = surely ? place_of(path) : 0u;
    bool        used = false;
    int         c;
    uint8_t     u;

    *writable = false;
    ndm_media_lock();
    for (c = 0; c < (int)NDM_CTRL_COUNT; c++)
        for (u = 0u; u < ndm_media_ctrl_units((ndm_ctrl)c); u++)
        {
            const char *name = ndm_media_attached((ndm_ctrl)c, u);

            if (name == NULL)
                continue;
            snprintf(full, sizeof(full), "%s%s%s", (name[0] == '/') ? "" : ndm_media_ctrl_folder((ndm_ctrl)c),
                     (name[0] == '/') ? "" : "/", name);
            if (ndm_file_path_in(full, path) || inside(full, at))
            {
                used = true;
                if (!ndm_media_readonly((ndm_ctrl)c, u))
                    *writable = true;
            }
        }
    ndm_media_unlock();
    return used;
}

/* May this be written, renamed or deleted? */
static uint8_t may_change(const char *path)
{
    bool w;

    if (path[1] == '\0')
        return NDM_LINK_ERR_BAD_DATA;           /* the card itself */
    if (in_use(path, true, &w))
        return NDM_LINK_ERR_IN_USE;
    if (ndm_dbglog_active() && (ndm_file_path_same(path, LOG_FILE) || inside(LOG_FILE, place_of(path))))
        return NDM_LINK_ERR_IN_USE;
    return 0u;
}

static void info_of(const FILINFO *fi, ndm_file_info *info)
{
    info->flags = (uint8_t)(((fi->fattrib & AM_DIR) ? NDM_FILE_IS_FOLDER : 0u) |
                            ((fi->fattrib & AM_RDO) ? NDM_FILE_IS_RO : 0u));
    info->size  = (fi->fsize > (FSIZE_t)0xFFFFFFFFu) ? 0xFFFFFFFFu : (uint32_t)fi->fsize;
    info->time  = ((uint32_t)fi->fdate << 16) | fi->ftime;
}

/* ---- ndm_file_ops: every one with the card mounted for as long as it takes --- */

static uint8_t look(const char *path, ndm_file_info *info)
{
    uint8_t rc;
    bool    w;

    memset(info, 0, sizeof(*info));
    if (path[1] == '\0')
    {
        info->flags = NDM_FILE_IS_FOLDER;       /* f_stat does not know the root */
        return 0u;
    }
    rc = code_of(stat_path(path));
    if (rc == 0u)
    {
        info_of(&s_fi, info);
        if (!(info->flags & NDM_FILE_IS_FOLDER) && in_use(path, true, &w))
            info->flags |= NDM_FILE_IS_USED;
    }
    return rc;
}

static uint8_t open_it(uint8_t mode, uint32_t start, const char *path, ndm_file_info *info)
{
    uint8_t rc = look(path, info);
    bool    w;

    if (mode == NDM_FILE_WRITE)
    {
        if (rc == 0u && (info->flags & NDM_FILE_IS_FOLDER))
            return NDM_LINK_ERR_EXISTS;
        if (rc == 0u && (info->flags & NDM_FILE_IS_RO))
            return NDM_LINK_ERR_READ_ONLY;
        if (rc != 0u && rc != NDM_LINK_ERR_NOT_FOUND)
            return rc;
        if (start != 0u)
            return NDM_LINK_ERR_BAD_DATA;
        rc = may_change(path);
        if (rc != 0u)
            return rc;
        snprintf(s_part, sizeof(s_part), "%s" PART, path);
        rc = may_change(s_part);
        return (rc != 0u) ? rc : code_of(f_open(&s_file, s_part, FA_WRITE | FA_CREATE_ALWAYS));
    }
    if (rc != 0u)
        return rc;
    if (mode == NDM_FILE_LIST)
        return (info->flags & NDM_FILE_IS_FOLDER) ? code_of(f_opendir(&s_dir, path)) : NDM_LINK_ERR_NOT_FOUND;
    if (info->flags & NDM_FILE_IS_FOLDER)
        return NDM_LINK_ERR_NOT_FOUND;
    if (in_use(path, true, &w) && w)
        return NDM_LINK_ERR_IN_USE;
    if (start > info->size)
        return NDM_LINK_ERR_BAD_DATA;
    rc = code_of(f_open(&s_file, path, FA_READ));
    if (rc == 0u && start != 0u)
    {
        rc = code_of(f_lseek(&s_file, start));
        if (rc != 0u)
            (void)f_close(&s_file);
    }
    return rc;
}

static uint8_t f_open_op(void *c, uint8_t mode, uint32_t start, const char *path, ndm_file_info *info)
{
    uint8_t rc = code_of(ndm_fs_mount());

    (void)c;
    if (rc != 0u)
        return rc;
    rc = open_it(mode, start, path, info);
    if (rc != 0u)
    {
        ndm_fs_unmount();
        return rc;
    }
    s_mode = mode;                              /* mounted until it is closed */
    strcpy(s_path, path);
    return 0u;
}

static uint8_t f_read_op(void *c, uint8_t *to, uint32_t n, uint32_t *got)
{
    UINT    br = 0u;
    uint8_t rc = code_of(f_read(&s_file, to, (UINT)n, &br));

    (void)c;
    *got = br;
    return rc;
}

static uint8_t f_write_op(void *c, const uint8_t *from, uint32_t n)
{
    UINT    bw = 0u;
    uint8_t rc = code_of(f_write(&s_file, from, (UINT)n, &bw));

    (void)c;
    return (rc == 0u && bw != n) ? (uint8_t)NDM_LINK_ERR_FULL : rc;
}

static uint8_t f_next_op(void *c, ndm_file_info *e)
{
    uint8_t rc = code_of(next_entry());
    size_t  n;
    bool    w;
    static char full[NDM_FILE_PATH_MAX + 257u];

    (void)c;
    if (rc != 0u || s_fi.fname[0] == '\0')
        return rc;
    n = strlen(s_fi.fname);
    info_of(&s_fi, e);
    memcpy(e->name, s_fi.fname, n + 1u);
    snprintf(full, sizeof(full), "%s/%s", (s_path[1] == '\0') ? "" : s_path, e->name);
    if (!(e->flags & NDM_FILE_IS_FOLDER) && in_use(full, false, &w))
        e->flags |= NDM_FILE_IS_USED;
    return 0u;
}

static uint8_t f_close_op(void *c, bool keep)
{
    uint8_t rc;

    (void)c;
    if (s_mode == NDM_FILE_LIST)
        rc = code_of(f_closedir(&s_dir));
    else
        rc = code_of(f_close(&s_file));
    if (s_mode == NDM_FILE_WRITE)
    {
        if (keep && rc == 0u)
        {
            /* The console could attach an image under this name meanwhile; the
             * media lock keeps that out until the name has changed hands. */
            ndm_media_lock();
            rc = may_change(s_path);
            if (rc == 0u)
            {
                FRESULT r = f_unlink(s_path);

                if (r == FR_OK || r == FR_NO_FILE)
                    r = f_rename(s_part, s_path);
                rc = (r == FR_DENIED) ? (uint8_t)NDM_LINK_ERR_READ_ONLY : code_of(r);
            }
            ndm_media_unlock();
        }
        if (!keep || rc != 0u)
            (void)f_unlink(s_part);
    }
    ndm_fs_unmount();
    return rc;
}

static uint8_t f_stat_op(void *c, const char *path, ndm_file_info *info)
{
    uint8_t rc = code_of(ndm_fs_mount());

    (void)c;
    if (rc == 0u)
    {
        rc = look(path, info);
        ndm_fs_unmount();
    }
    return rc;
}

static uint8_t f_remove_op(void *c, const char *path)
{
    uint8_t rc = code_of(ndm_fs_mount());

    (void)c;
    if (rc != 0u)
        return rc;
    ndm_media_lock();
    rc = may_change(path);
    if (rc == 0u)
    {
        FRESULT r = stat_path(path);

        if (r == FR_OK)
            r = f_unlink(path);
        rc = (r != FR_DENIED) ? code_of(r)
             : (s_fi.fattrib & AM_DIR) ? (uint8_t)NDM_LINK_ERR_EXISTS : (uint8_t)NDM_LINK_ERR_READ_ONLY;
    }
    ndm_media_unlock();
    ndm_fs_unmount();
    return rc;
}

static uint8_t f_rename_op(void *c, const char *from, const char *to)
{
    uint8_t rc = code_of(ndm_fs_mount());

    (void)c;
    if (rc != 0u)
        return rc;
    ndm_media_lock();
    rc = may_change(from);
    if (rc == 0u)
        rc = may_change(to);
    if (rc == 0u && !ndm_file_path_same(to, from))
    {
        uint32_t at = place_of(from);

        if (place_of(to) != at && inside(to, at))
            rc = NDM_LINK_ERR_BAD_DATA;         /* a folder into itself: FatFs would do it */
    }
    if (rc == 0u)
        rc = code_of(f_rename(from, to));
    ndm_media_unlock();
    ndm_fs_unmount();
    return rc;
}

static uint8_t f_mkdir_op(void *c, const char *path)
{
    uint8_t rc = code_of(ndm_fs_mount());

    (void)c;
    if (rc != 0u)
        return rc;
    rc = (path[1] == '\0') ? (uint8_t)NDM_LINK_ERR_EXISTS : code_of(f_mkdir(path));
    ndm_fs_unmount();
    return rc;
}

static const ndm_file_ops OPS = {
    f_lock, f_unlock, f_wait_turn, f_changed, f_open_op, f_read_op, f_write_op,
    f_next_op, f_close_op, f_stat_op, f_remove_op, f_rename_op, f_mkdir_op
};

static void file_task(void *arg)
{
    (void)arg;
    for (;;)
        if (!ndm_file_srv_work(&s_srv))
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(IDLE_WAIT_MS));
}

void ndm_file_fat_start(SemaphoreHandle_t lock, TaskHandle_t link)
{
    s_lock = lock;
    s_link = link;
    ndm_file_srv_init(&s_srv, &OPS, NULL);
    xTaskCreateAffinitySet(file_task, "files", FILE_TASK_STACK / sizeof(StackType_t), NULL,
                           FILE_TASK_PRIO, FILE_CORE0_MASK, &s_task);
}

void ndm_file_fat_handle(const ndm_link_msg *m)
{
    (void)ndm_file_srv_handle(&s_srv, m);
    if (s_task != NULL)
        xTaskNotifyGive(s_task);
}

void ndm_file_fat_fill(ndm_link_payload *p)
{
    uint32_t tail = s_srv.tail;

    ndm_file_srv_fill(&s_srv, p);
    if (s_srv.tail != tail && s_task != NULL)
        xTaskNotifyGive(s_task);                /* room for the next piece */
}

void ndm_file_fat_peer_reset(void)
{
    ndm_file_srv_peer_reset(&s_srv);
}

#else /* a build without the SD card */

static uint8_t s_tag;
static bool    s_due;

void ndm_file_fat_start(SemaphoreHandle_t lock, TaskHandle_t link) { (void)lock; (void)link; }
void ndm_file_fat_peer_reset(void) { s_due = false; }

void ndm_file_fat_handle(const ndm_link_msg *m)
{
    if (m->type == NDM_LINK_MSG_FILE_OPEN || m->type >= NDM_LINK_MSG_FILE_STAT)
    {
        s_tag = m->tag;
        s_due = true;
    }
}

void ndm_file_fat_fill(ndm_link_payload *p)
{
    static const uint8_t code = NDM_LINK_ERR_NO_CARD;

    if (s_due && ndm_link_msg_put(p, NDM_LINK_MSG_FILE_RESULT, s_tag, &code, 1u))
        s_due = false;
}

#endif
