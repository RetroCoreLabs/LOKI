/**************************************************************************
** IS THIS FILE IN USE? See ndm_in_use.h.                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "ff.h"

#include "ndm_in_use.h"
#include "ndm_media.h"
#include "ndm_dbglog.h"

#define LOG_FILE  "/log.txt"            /* ndm_dbglog.c */
#define PATH_ROOM 256u

/* The buffers are static (task stacks are small) and shared by the tasks that
 * ask, so every function here holds the media lock, which may be taken twice. */

/* A file has more names than its own (the short one, "LONGNA~1.IMG"; other
 * capitals; a dot at the end), and f_stat() answers with the name it was asked
 * for, so names cannot tell whether two are the same file; the place can. */
uint32_t ndm_place_of(const char *path)
{
    static union { FIL file; DIR dir; } u;
    uint32_t at = 0u;

    ndm_media_lock();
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
    ndm_media_unlock();
    return at;
}

bool ndm_place_inside(const char *path, uint32_t at)
{
    static char part[PATH_ROOM];
    size_t      n;
    bool        yes = false;

    if (at == 0u)
        return false;
    ndm_media_lock();
    for (n = 1u; n < sizeof(part) && !yes; n++)
        if (path[n] == '/' || path[n] == '\0')
        {
            memcpy(part, path, n);
            part[n] = '\0';
            yes = ndm_place_of(part) == at;
            if (path[n] == '\0')
                break;
        }
    ndm_media_unlock();
    return yes;
}

/* By name: `path` is `dir`, or inside it. Finds an empty file too, which has no
 * place on the card. */
static bool name_in(const char *path, const char *dir)
{
    size_t n = strlen(dir);

    return strncasecmp(path, dir, n) == 0 && (path[n] == '\0' || path[n] == '/');
}

/* `path` from the top, for name_in(). */
static const char *from_top(const char *path)
{
    static char full[PATH_ROOM];
    static char cwd[PATH_ROOM / 2u];

    if (path[0] == '/' || f_getcwd(cwd, sizeof(cwd)) != FR_OK)
        return path;
    snprintf(full, sizeof(full), "%s%s%s", cwd, (cwd[0] == '/' && cwd[1] == '\0') ? "" : "/", path);
    return full;
}

/* "/a/./b/../c" -> "/a/c", in place; "\\" counts as "/", as in FatFs. */
static void tidy(char *path)
{
    const char *in  = path;
    char       *out = path;
    size_t      n;

    while (*in != '\0')
    {
        while (*in == '/' || *in == '\\')
            in++;
        n = strcspn(in, "/\\");
        if (n == 2u && in[0] == '.' && in[1] == '.')
        {
            while (out > path && *--out != '/')
                ;
        }
        else if (n > 0u && !(n == 1u && in[0] == '.'))
        {
            *out++ = '/';
            memmove(out, in, n);
            out += n;
        }
        in += n;
    }
    if (out == path)
        *out++ = '/';
    *out = '\0';
}

bool ndm_into_itself(const char *from, const char *to)
{
    static char whole[PATH_ROOM];
    uint32_t    at;
    bool        yes = false;

    ndm_media_lock();
    at = ndm_place_of(from);
    if (at != 0u && ndm_place_of(to) != at)         /* the same: only other capitals */
    {
        if (to[0] == '0' && to[1] == ':')           /* the card's own name in FatFs */
            to += 2;
        snprintf(whole, sizeof(whole), "%s", from_top(to));
        tidy(whole);
        yes = ndm_place_inside(whole, at);
    }
    ndm_media_unlock();
    return yes;
}

bool ndm_image_in_use(const char *path, bool surely, bool *writable, char *where, size_t wn)
{
    static char full[PATH_ROOM];
    const char *top;
    uint32_t    at;
    bool        used = false;
    int         c;
    uint8_t     u;

    if (writable != NULL)
        *writable = false;
    ndm_media_lock();
    at  = surely ? ndm_place_of(path) : 0u;
    top = from_top(path);
    for (c = 0; c < (int)NDM_CTRL_COUNT; c++)
        for (u = 0u; u < ndm_media_ctrl_units((ndm_ctrl)c); u++)
        {
            const char *name = ndm_media_attached((ndm_ctrl)c, u);

            if (name == NULL)
                continue;
            snprintf(full, sizeof(full), "%s%s%s", (name[0] == '/') ? "" : ndm_media_ctrl_folder((ndm_ctrl)c),
                     (name[0] == '/') ? "" : "/", name);
            if (name_in(full, top) || ndm_place_inside(full, at))
            {
                if (!used && where != NULL)
                    snprintf(where, wn, "%s%u", ndm_media_ctrl_name((ndm_ctrl)c), (unsigned)u);
                used = true;
                if (writable != NULL && !ndm_media_readonly((ndm_ctrl)c, u))
                    *writable = true;
            }
        }
    ndm_media_unlock();
    return used;
}

bool ndm_log_in_use(const char *path)
{
    bool yes;

    if (!ndm_dbglog_active())
        return false;
    ndm_media_lock();
    yes = strcasecmp(from_top(path), LOG_FILE) == 0 || ndm_place_inside(LOG_FILE, ndm_place_of(path));
    ndm_media_unlock();
    return yes;
}
