/**************************************************************************
** For the FTP and the SFTP test: an SD card in memory behind the RP2350  **
** end of the FILE_* messages, and the link between the two boards with   **
** damaged frames. Each test is one source file, so all of it is static.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef SD_LINK_H
#define SD_LINK_H

#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_esp_link.h"

/* ---- a card in memory ------------------------------------------------------- */
#define FILES 60
#define BIG   300000u

typedef struct { char path[260]; bool folder, used; uint8_t *data; uint32_t len; } cfile;

static cfile    C[FILES];
static uint8_t  g_part[BIG + 100u];
static uint32_t g_part_len, g_pos, g_card_room;
static cfile   *g_open;
static int      g_next, g_mode, g_opens, g_closes, g_turns, g_card_ops, g_locked, g_ops_without_turn;
static char     g_wpath[260];
static bool     g_turn, g_read_error;

static cfile *find(const char *p)
{
    int i;
    for (i = 0; i < FILES; i++)
        if (C[i].path[0] != '\0' && ndm_file_path_same(C[i].path, p))
            return &C[i];
    return NULL;
}
static cfile *put_file(const char *p, bool folder, const void *data, uint32_t len)
{
    int    i;
    cfile *f = find(p);
    for (i = 0; f == NULL && i < FILES; i++)
        if (C[i].path[0] == '\0')
            f = &C[i];
    free(f->data);
    memset(f, 0, sizeof(*f));
    strcpy(f->path, p);
    f->folder = folder;
    f->data   = malloc(len + 1u);
    f->len    = len;
    if (len != 0u)
        memcpy(f->data, data, len);
    return f;
}
static bool in_folder(const char *path, const char *dir)
{
    size_t n = strlen(dir);
    if (n == 1u)
        n = 0u;
    return strncmp(path, dir, n) == 0 && path[n] == '/' && strchr(&path[n + 1u], '/') == NULL;
}
static void card_op(void)                               /* each needs a turn of its own */
{
    if (!g_turn)
        g_ops_without_turn++;
    g_turn = false;
    g_card_ops++;
    CHECK_EQ(g_locked, 0, "the card is not used while the link is held up");
}
static void o_lock(void *c)    { (void)c; g_locked++; }
static void o_unlock(void *c)  { (void)c; g_locked--; }
static void o_turn(void *c)    { (void)c; g_turn = true; g_turns++; }
static void o_changed(void *c) { (void)c; }
static void info(const cfile *f, ndm_file_info *i)
{
    i->flags = (uint8_t)((f->folder ? NDM_FILE_IS_FOLDER : 0u) | (f->used ? NDM_FILE_IS_USED : 0u));
    i->size  = f->len;
    i->time  = (46u << 25) | (12u << 21) | (28u << 16) | (13u << 11) | (5u << 5) | 4u;
}
static uint8_t o_stat(void *c, const char *p, ndm_file_info *i)
{
    cfile *f = find(p);
    (void)c;
    card_op();
    if (strcmp(p, "/") == 0)
        i->flags = NDM_FILE_IS_FOLDER;
    else if (f == NULL)
        return NDM_LINK_ERR_NOT_FOUND;
    else
        info(f, i);
    return 0u;
}
static uint8_t o_open(void *c, uint8_t mode, uint32_t start, const char *p, ndm_file_info *i)
{
    cfile *f = find(p);
    (void)c;
    card_op();
    if (mode == NDM_FILE_WRITE)
    {
        if (f != NULL && f->used)
            return NDM_LINK_ERR_IN_USE;
        strcpy(g_wpath, p);
        g_part_len = 0u;
    }
    else if (mode == NDM_FILE_LIST)
    {
        if (strcmp(p, "/") != 0 && (f == NULL || !f->folder))
            return NDM_LINK_ERR_NOT_FOUND;
        strcpy(g_wpath, p);
        g_next = 0;
    }
    else
    {
        if (f == NULL || f->folder)
            return NDM_LINK_ERR_NOT_FOUND;
        info(f, i);
        g_open = f;
        g_pos  = start;
    }
    g_mode = mode;
    g_opens++;
    return 0u;
}
static uint8_t o_read(void *c, uint8_t *to, uint32_t n, uint32_t *got)
{
    (void)c;
    card_op();
    CHECK(n <= NDM_FILE_CHUNK, "no more than one piece at a time");
    if (g_read_error && g_pos > 20000u)
        return NDM_LINK_ERR_FAILED;
    *got = (g_open->len - g_pos < n) ? g_open->len - g_pos : n;
    memcpy(to, &g_open->data[g_pos], *got);
    g_pos += *got;
    return 0u;
}
static uint8_t o_write(void *c, const uint8_t *from, uint32_t n)
{
    (void)c;
    card_op();
    CHECK(n <= NDM_FILE_CHUNK, "no more than one piece at a time");
    if (g_part_len + n > g_card_room)
        return NDM_LINK_ERR_FULL;
    memcpy(&g_part[g_part_len], from, n);
    g_part_len += n;
    return 0u;
}
static uint8_t o_next(void *c, ndm_file_info *e)
{
    (void)c;
    card_op();
    for (; g_next < FILES; g_next++)
        if (C[g_next].path[0] != '\0' && in_folder(C[g_next].path, g_wpath))
        {
            info(&C[g_next], e);
            strcpy(e->name, strrchr(C[g_next].path, '/') + 1);
            g_next++;
            break;
        }
    return 0u;
}
static uint8_t o_close(void *c, bool keep)
{
    (void)c;
    g_closes++;
    if (g_mode == NDM_FILE_WRITE && keep)
        (void)put_file(g_wpath, false, g_part, g_part_len);
    return 0u;
}
static uint8_t o_remove(void *c, const char *p)
{
    cfile *f = find(p);
    (void)c;
    card_op();
    if (f == NULL)
        return NDM_LINK_ERR_NOT_FOUND;
    if (f->used)
        return NDM_LINK_ERR_IN_USE;
    f->path[0] = '\0';
    return 0u;
}
static uint8_t o_rename(void *c, const char *a, const char *b)
{
    cfile *f = find(a);
    (void)c;
    card_op();
    if (f == NULL)
        return NDM_LINK_ERR_NOT_FOUND;
    if (find(b) != NULL)
        return NDM_LINK_ERR_EXISTS;
    strcpy(f->path, b);
    return 0u;
}
static uint8_t o_mkdir(void *c, const char *p)
{
    (void)c;
    card_op();
    if (find(p) != NULL)
        return NDM_LINK_ERR_EXISTS;
    (void)put_file(p, true, NULL, 0u);
    return 0u;
}
static const ndm_file_ops OPS = { o_lock, o_unlock, o_turn, o_changed, o_open, o_read, o_write,
                                  o_next, o_close, o_stat, o_remove, o_rename, o_mkdir };

/* ---- the two boards ----------------------------------------------------------- */
static ndm_link_arq     g_arq;
static ndm_link_payload g_out;
static bool             g_hello_due;
static ndm_file_srv     g_srv;
static ndm_esp_link     g_el;
static ndm_file_cli     g_cli;
static unsigned         g_damage;
static uint32_t         g_now = 1000u;

static void rp_boot(uint8_t session)
{
    ndm_link_arq_init(&g_arq, session);
    ndm_file_srv_init(&g_srv, &OPS, NULL);
    ndm_link_payload_clear(&g_out);
    g_hello_due = true;
}
static void damage(uint8_t *f)
{
    if (g_damage != 0u && (unsigned)rand() % g_damage == 0u)
        f[(unsigned)rand() % NDM_LINK_FRAME_SIZE] ^= 0x10u;
}
static void exchange(void)
{
    static uint8_t a[NDM_LINK_FRAME_SIZE], b[NDM_LINK_FRAME_SIZE];
    const uint8_t *pl;
    uint16_t len, off = 0u;
    ndm_link_msg m;
    unsigned r;

    if (ndm_link_arq_can_queue(&g_arq))
    {
        if (g_hello_due)
        {
            uint8_t h[6] = { NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION), 0u, NDM_LINK_ROLE_RP2350, 0u, 0u, 0u };
            g_hello_due = !ndm_link_msg_put(&g_out, NDM_LINK_MSG_HELLO, 0u, h, sizeof(h));
        }
        ndm_file_srv_fill(&g_srv, &g_out);
        if (g_out.len > 0u && ndm_link_arq_queue(&g_arq, g_out.buf, g_out.len))
            ndm_link_payload_clear(&g_out);
    }
    ndm_link_arq_prepare(&g_arq, a);
    ndm_el_prepare(&g_el, b);
    damage(a);
    damage(b);
    ndm_el_receive(&g_el, a);
    r = ndm_link_arq_receive(&g_arq, b, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
    {
        ndm_file_srv_peer_reset(&g_srv);
        ndm_link_payload_clear(&g_out);
        g_hello_due = true;
    }
    if (r & NDM_LINK_RX_DATA)
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_file_srv_handle(&g_srv, &m);
}

#endif /* SD_LINK_H */
