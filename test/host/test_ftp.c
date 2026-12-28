/**************************************************************************
** HOST TEST - FTP to the SD card: ndm_ftp.c (the server on the ESP32),   **
** ndm_file.c (both ends of the FILE_* messages) and ndm_esp_link.c, over **
** the real frame layer with damaged frames and restarts. The FTP program **
** and the card are played here. ndm_file_fat.c (the real card) and the   **
** sockets are not in this test.                                          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_ftp.h"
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

/* ---- users ------------------------------------------------------------------- */
static AuthUser g_users[3];
static int st_lookup(void *ctx, const char *name, AuthUser *out)
{
    int i;
    (void)ctx;
    for (i = 0; i < 3; i++)
        if (strcmp(g_users[i].name, name) == 0)
        {
            *out = g_users[i];
            return 0;
        }
    return -1;
}
static int rnd_fill(void *ctx, uint8_t *b, size_t n)
{
    static uint8_t x = 5u;
    (void)ctx;
    while (n-- > 0u)
        *b++ = x = (uint8_t)(x * 13u + 7u);
    return 0;
}
static const AuthUserStore g_store = { NULL, st_lookup, NULL, 50u };
static const AuthRandom    g_rnd   = { NULL, rnd_fill };

/* ---- the two boards ----------------------------------------------------------- */
static ndm_link_arq     g_arq;
static ndm_link_payload g_out;
static bool             g_hello_due;
static ndm_file_srv     g_srv;
static ndm_esp_link     g_el;
static ndm_file_cli     g_cli;
static ndm_ftp          g_ftp;
static unsigned         g_damage;
static uint32_t         g_now = 1000u;

/* ---- the FTP program ------------------------------------------------------------ */
static char     g_said[8192];                           /* what the server answered */
static size_t   g_said_len;
static char     g_todo[2048];                           /* what is still to be sent */
static bool     g_data_up, g_data_eof, g_eof_seen;      /* eof: we closed our side */
static uint8_t  g_got[BIG + 100u];
static uint32_t g_got_len;
static const uint8_t *g_send;
static uint32_t g_send_len, g_send_at;
static size_t   g_socket = 1460u;                       /* what a socket takes at a time */
static bool     g_gone;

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

/* One turn of everything, as ftp.cpp does it for the sockets. */
static void turn(void)
{
    uint8_t buf[1460];
    size_t  n;

    g_now++;
    exchange();
    if ((unsigned)rand() % 3u != 0u)                    /* the card's task comes when it comes */
        (void)ndm_file_srv_work(&g_srv);

    if (g_data_up)
    {
        if (g_send_at < g_send_len)
        {
            n = g_send_len - g_send_at;
            n = ndm_ftp_data_in(&g_ftp, &g_send[g_send_at], n > g_socket ? g_socket : n, g_now);
            g_send_at += (uint32_t)n;
        }
        else if (g_data_eof)
        {
            /* the S3's socket says "end" once, and an error when asked again */
            ndm_ftp_data_closed(&g_ftp, !g_eof_seen);
            g_eof_seen = true;
        }
        n = ndm_ftp_data_out(&g_ftp, buf, g_socket, g_now);
        CHECK(g_got_len + n <= sizeof(g_got), "no more data than there is");
        memcpy(&g_got[g_got_len], buf, n);
        g_got_len += (uint32_t)n;
    }
    n = strlen(g_todo);
    n = ndm_ftp_input(&g_ftp, (const uint8_t *)g_todo, n > 7u ? 7u : n, g_now);
    memmove(g_todo, &g_todo[n], strlen(&g_todo[n]) + 1u);
    ndm_ftp_poll(&g_ftp, g_now);
    n = ndm_ftp_output(&g_ftp, (uint8_t *)&g_said[g_said_len], sizeof(g_said) - 1u - g_said_len, g_now);
    g_said_len += n;
    g_said[g_said_len] = '\0';
    if (ndm_ftp_closing(&g_ftp) && g_ftp.out_len == 0u && !g_gone)
    {
        g_gone = true;
        ndm_ftp_hangup(&g_ftp);
    }
    if (ndm_ftp_data_finish(&g_ftp))
        g_data_up = false;
}
static void turns(int n) { while (n-- > 0) turn(); }

/* Send a line and wait for an answer that starts with `code`, or nothing left. */
static bool ask(const char *line, const char *code)
{
    int i;

    g_said_len = 0u;
    g_said[0]  = '\0';
    strcat(g_todo, line);
    strcat(g_todo, "\r\n");
    for (i = 0; i < 40000; i++)
    {
        const char *p = g_said;

        turn();
        while (p != NULL && *p != '\0')
        {
            if (strncmp(p, code, 3u) == 0 && p[3] == ' ' && strchr(p, '\n') != NULL)
                return true;
            p = strchr(p, '\n');
            if (p != NULL)
                p++;
        }
    }
    printf("  asked \"%s\", wanted %s, got: %s\n", line, code, g_said);
    return false;
}
static void data_connect(void)
{
    CHECK(ask("PASV", "227"), "PASV");
    CHECK(strstr(g_said, "(10,1,2,3,8,73)") != NULL, "our address, port 2121");
    CHECK(ndm_ftp_data_wanted(&g_ftp), "waits for the data connection");
    ndm_ftp_data_opened(&g_ftp, g_now);
    g_data_up  = true;
    g_data_eof = g_eof_seen = false;
    g_got_len  = 0u;
    g_send_len = g_send_at = 0u;
}
static bool upload(const char *line, const void *data, uint32_t len, const char *code)
{
    data_connect();
    g_send     = data;
    g_send_len = len;
    g_data_eof = true;
    return ask(line, code);
}
static bool download(const char *line, const char *code)
{
    data_connect();
    return ask(line, code);
}

static void hang_up(void)
{
    ndm_ftp_hangup(&g_ftp);
    (void)ndm_ftp_data_finish(&g_ftp);
    g_data_up = false;
    g_todo[0] = '\0';
    turns(200);
}
static bool dial(void)
{
    static const uint8_t ip[4] = { 10u, 1u, 2u, 3u };
    g_gone     = false;
    g_data_up  = false;
    g_todo[0]  = '\0';
    g_said_len = 0u;
    return ndm_ftp_connect(&g_ftp, ip, g_now);
}
static void login(void)
{
    CHECK(dial(), "connected");
    CHECK(ask("USER admin", "331"), "name");
    CHECK(ask("PASS adm", "230"), "password");
}
static void fresh(void)
{
    static uint8_t s = 1u;
    int i;

    for (i = 0; i < FILES; i++)
    {
        free(C[i].data);
        memset(&C[i], 0, sizeof(C[i]));
    }
    g_damage = 0u;
    g_card_room = BIG;
    g_read_error = false;
    g_opens = g_closes = 0;
    rp_boot(s++);
    ndm_el_init(&g_el, s++, "esp", NULL);
    ndm_file_cli_init(&g_cli);
    ndm_el_set_file(&g_el, &g_cli);
    ndm_ftp_init(&g_ftp, &g_store, &g_cli);
    turns(8);
}

/* ---- the tests ---------------------------------------------------------------------- */

static void test_login(void)
{
    uint32_t t;

    printf("login\n");
    fresh();
    CHECK(dial(), "connected");
    CHECK(!dial(), "a second one is refused");
    CHECK(ask("PWD", "530"), "nothing without a login");
    CHECK(ask("RETR /x", "530"), "no file without a login");
    CHECK(ask("PASV", "530"), "no data connection without a login");
    CHECK(!ndm_ftp_data_wanted(&g_ftp), "and none is taken");
    CHECK(ask("PASS adm", "503"), "a password without a name");
    CHECK(ask("USER ronny", "331") && ask("PASS pw1", "530"), "not for ordinary users");
    CHECK(strstr(g_said, "admin") != NULL, "and it says why");
    CHECK(ask("USER newone", "331") && ask("PASS new", "530"), "a first password is not enough");
    CHECK(strstr(g_said, "telnet") != NULL, "and it says why");
    CHECK(ask("PWD", "530"), "still not in");
    CHECK(ask("user admin", "331"), "small letters will do");
    t = g_now;
    CHECK(ask("PASS wrong", "530"), "wrong password");
    CHECK(g_now - t >= NDM_FTP_LOGIN_DELAY, "the answer to that is slow");
    CHECK(ask("PASS adm", "503"), "the name has to be given again");
    CHECK(ask("USER nobody", "331") && ask("PASS adm", "530"), "unknown name");
    CHECK(ask("USER admin", "331") && ask("PASS x", "530"), "third wrong one");
    turns(5);
    CHECK(g_gone, "that is the end of the connection");
    turns(5);
    login();
    CHECK(ask("QUIT", "221"), "bye");
    CHECK(g_gone, "closed");
}

static void test_folders(void)
{
    char big[400];

    printf("folders and names\n");
    fresh();
    put_file("/floppy", true, NULL, 0u);
    put_file("/floppy/A.IMG", false, "abc", 3u);
    put_file("/smd", true, NULL, 0u);
    put_file("/smd/SMD0.IMG", false, "disc", 4u)->used = true;
    login();
    CHECK(ask("SYST", "215") && ask("FEAT", "211") && ask("TYPE I", "200") && ask("NOOP", "200"), "small talk");
    CHECK(ask("PWD", "257") && strstr(g_said, "\"/\"") != NULL, "starts at the top");
    CHECK(ask("CWD floppy", "250"), "into a folder");
    CHECK(ask("PWD", "257") && strstr(g_said, "\"/floppy\"") != NULL, "is there");
    CHECK(ask("CWD A.IMG", "550"), "a file is not a folder");
    CHECK(ask("CWD nowhere", "550"), "no such folder");
    CHECK(ask("SIZE A.IMG", "213") && strstr(g_said, "213 3\r") != NULL, "size");
    CHECK(ask("SIZE ../floppy/./A.IMG", "213"), "a name with dots");
    CHECK(ask("SIZE /floppy", "550"), "a folder has no size");
    CHECK(ask("MDTM A.IMG", "213") && strstr(g_said, "20261228130508") != NULL, "time");
    CHECK(ask("CDUP", "250") && ask("CWD ../../..", "250"), "up, and no further than the top");
    CHECK(ask("PWD", "257") && strstr(g_said, "\"/\"") != NULL, "at the top");
    CHECK(ask("MKD new", "257") && find("/new") != NULL, "make a folder");
    CHECK(ask("MKD new", "550"), "not twice");
    CHECK(ask("RNFR floppy/A.IMG", "350") && ask("RNTO new/B.IMG", "250"), "move a file");
    CHECK(find("/new/B.IMG") != NULL && find("/floppy/A.IMG") == NULL, "moved");
    CHECK(ask("RNTO /c", "503"), "RNTO alone");
    CHECK(ask("RNFR new/B.IMG", "350") && ask("NOOP", "200"), "something in between");
    CHECK(ask("DELE new", "550"), "DELE is for files");
    CHECK(ask("RMD new/B.IMG", "550"), "RMD is for folders");
    CHECK(find("/new/B.IMG") != NULL, "still there");
    CHECK(ask("DELE smd/SMD0.IMG", "550") && strstr(g_said, "eject") != NULL, "an image in use stays");
    CHECK(ask("DELE new/B.IMG", "250") && ask("RMD new", "250") && find("/new") == NULL, "both gone");
    CHECK(ask("DELE", "501"), "which?");
    CHECK(ask("PORT 1,2,3,4,5,6", "502"), "passive only");
    CHECK(ask("BLAH", "502") && ask("TOOLONG x", "502"), "unknown words");
    CHECK(ask("SIZE a\\..\\b", "553"), "no backslash: the card's code takes it for /");
    memset(big, 'x', sizeof(big));
    big[250] = '\0';
    CHECK(ask(big, "502"), "a long word");
    memcpy(big, "SIZE ", 5u);
    CHECK(ask(big, "553"), "a name that is too long");
    big[250] = 'x';
    big[399] = '\0';
    CHECK(ask(big, "500"), "a line that is too long");
    CHECK(ask("\xff\xf4\xff\xf2NOOP", "200"), "telnet's interrupt before a command");
}

static void test_list(void)
{
    char name[280];
    int  i, lines = 0;

    printf("lists\n");
    fresh();
    put_file("/many", true, NULL, 0u);
    put_file("/empty", true, NULL, 0u);
    for (i = 0; i < 50; i++)                            /* more than the ring holds */
    {
        snprintf(name, sizeof(name), "/many/%02d-%0230d", i, 7);
        put_file(name, i % 10 == 9, "x", 1u);
    }
    login();
    CHECK(ask("LIST", "425"), "PASV first");
    g_socket = 100u;                                    /* a slow reader */
    CHECK(download("LIST -la many", "226"), "list");
    g_got[g_got_len] = '\0';
    for (i = 0; i < (int)g_got_len; i++)
        lines += g_got[i] == '\n';
    CHECK_EQ(lines, 50, "every entry");
    CHECK(strstr((char *)g_got, "-rw-r--r-- 1 loki loki          1 Dec 28  2026 00-000") != NULL, "a file's line");
    CHECK(strstr((char *)g_got, "drwxr-xr-x 1 loki loki          1 Dec 28  2026 09-000") != NULL, "a folder's line");
    CHECK(!g_data_up, "the data connection is closed after it");
    g_socket = 1460u;
    CHECK(ask("CWD many", "250") && download("NLST", "226"), "names only");
    CHECK_EQ(g_got_len, 50u * 235u, "50 names");
    CHECK(download("LIST /empty", "226"), "an empty folder");
    CHECK_EQ(g_got_len, 0u, "nothing in it");
    CHECK(download("LIST /nowhere", "550"), "no such folder");
    CHECK(!g_data_up, "closed too");
    CHECK_EQ(g_opens, g_closes, "every folder closed");
}

static void test_transfers(unsigned harm)
{
    static uint8_t data[BIG];
    static const uint32_t sizes[] = { 0u, 1u, 487u, 488u, 4095u, 4096u, 4097u, 8192u, 8193u, 100000u, BIG };
    uint32_t i;
    char     line[40];

    printf("files%s\n", harm ? ", with damaged frames" : "");
    fresh();
    login();
    g_damage = harm;
    for (i = 0u; i < BIG; i++)
        data[i] = (uint8_t)((unsigned)rand() >> 3);
    for (i = 0u; i < sizeof(sizes) / sizeof(sizes[0]); i++)
    {
        cfile *f;

        g_socket = (i & 1u) ? 333u : 1460u;
        CHECK(upload("STOR a.img", data, sizes[i], "226"), "up");
        f = find("/a.img");
        CHECK(f != NULL && f->len == sizes[i] && memcmp(f->data, data, sizes[i]) == 0, "the same on the card");
        CHECK(download("RETR a.img", "226"), "down");
        CHECK(g_got_len == sizes[i] && memcmp(g_got, data, sizes[i]) == 0, "the same back");
        CHECK(!g_data_up, "data connection closed");
    }
    for (i = 0u; i <= BIG; i += BIG / 3u + ((i == 0u) ? 1u : 0u))
    {
        snprintf(line, sizeof(line), "REST %lu", (unsigned long)i);
        data_connect();
        CHECK(ask(line, "350") && ask("RETR a.img", "226"), "continue a download");
        CHECK(g_got_len == BIG - i && memcmp(g_got, &data[i], BIG - i) == 0, "the rest");
    }
    data_connect();
    CHECK(ask("REST 5", "350") && ask("STOR a.img", "504"), "no continued uploads");
    CHECK_EQ(find("/a.img")->len, BIG, "the file is as it was");
    CHECK_EQ(g_opens, g_closes, "every file closed");
    CHECK_EQ(g_ops_without_turn, 0, "the discs were let first before every use of the card");
}

static void test_trouble(void)
{
    static uint8_t data[BIG];
    int i;

    printf("trouble\n");
    for (i = 0; i < (int)BIG; i++)
        data[i] = (uint8_t)(i * 7 + (i >> 9));
    fresh();
    put_file("/keep", false, "old", 3u);
    put_file("/big", false, data, BIG);
    put_file("/used", false, "x", 1u)->used = true;
    login();
    CHECK(download("RETR nothing", "550") && !g_data_up, "no such file");
    CHECK(upload("STOR used", data, 5000u, "550") && !g_data_up, "an image in use");
    g_card_room = 50000u;
    CHECK(upload("STOR keep", data, 90000u, "552"), "the card is full");
    CHECK(!g_data_up, "stopped at once");
    CHECK_EQ(find("/keep")->len, 3u, "the old file is still there");
    g_card_room = BIG;
    g_read_error = true;
    CHECK(download("RETR big", "451"), "a read error halfway is no \"done\"");
    g_read_error = false;

    data_connect();                                     /* stop a download */
    g_socket = 50u;
    strcat(g_todo, "RETR big\r\n");
    turns(300);
    CHECK(g_got_len > 0u && g_got_len < BIG, "on its way");
    CHECK(ask("ABOR", "226") && strstr(g_said, "426 ") != NULL, "stopped");
    CHECK(!g_data_up, "closed");
    g_socket = 1460u;
    CHECK(download("RETR big", "226") && g_got_len == BIG, "and it works again");

    data_connect();                                     /* the PC's side breaks */
    g_send = data;
    g_send_len = 40000u;
    strcat(g_todo, "STOR keep\r\n");
    turns(100);
    ndm_ftp_data_closed(&g_ftp, false);
    turns(300);
    CHECK(strstr(g_said, "426 ") != NULL, "a broken upload is said to be one");
    CHECK_EQ(find("/keep")->len, 3u, "and is not kept");

    data_connect();                                     /* the program goes away */
    g_send = data;
    g_send_len = 200000u;
    strcat(g_todo, "STOR keep\r\n");
    turns(60);
    hang_up();
    CHECK_EQ(find("/keep")->len, 3u, "half a file is not kept");
    login();
    CHECK(download("RETR keep", "226") && g_got_len == 3u, "the next one can work");

    data_connect();                                     /* LOKI restarts */
    strcat(g_todo, "RETR big\r\n");
    turns(100);
    rp_boot(200u);
    turns(3000);
    CHECK(strstr(g_said, "226 Done") == NULL && strstr(g_said, "451 LOKI restarted") != NULL, "not taken for the end");
    CHECK(ask("SIZE keep", "213"), "and it goes on after it");

    CHECK(ask("EPSV", "229") && strstr(g_said, "(|||2121|)") != NULL, "EPSV");
    CHECK(ask("RETR big", "425"), "no data connection comes");
    g_opens = g_closes = 0;
    data_connect();                                     /* a PC that stops reading */
    strcat(g_todo, "RETR big\r\n");
    turns(100);
    g_socket = 0u;
    turns((int)NDM_FTP_STALL_MS + 300);
    CHECK(strstr(g_said, "426 ") != NULL && !g_data_up, "given up");
    g_socket = 1460u;
    CHECK_EQ(g_opens, g_closes, "and the file closed");
    g_now += NDM_FTP_IDLE_MS;
    turns(10);
    CHECK(strstr(g_said, "421 ") != NULL && g_gone, "nobody there: closed");
}

static void test_names(void)
{
    printf("which name is which file\n");
    CHECK(ndm_file_path_same("/smd/smd0.img", "/SMD/SMD0.IMG"), "capitals do not matter");
    CHECK(!ndm_file_path_same("/smd/smd0.im", "/SMD/SMD0.IMG"), "shorter");
    CHECK(ndm_file_path_in("/smd/x", "/SMD") && ndm_file_path_in("/smd", "/smd"), "inside");
    CHECK(!ndm_file_path_in("/smd2/x", "/smd"), "a longer name is another folder");
}

int main(void)
{
    srand(7);
    CHECK_EQ(auth_user_make(&g_users[0], "ronny", "pw1", 50u, &g_rnd), 0, "user made");
    CHECK_EQ(auth_user_make(&g_users[1], "admin", "adm", 50u, &g_rnd), 0, "admin made");
    CHECK_EQ(auth_user_make(&g_users[2], "newone", "new", 50u, &g_rnd), 0, "new admin made");
    g_users[1].level = AUTH_LEVEL_ADMIN;
    g_users[2].level = AUTH_LEVEL_ADMIN;
    g_users[2].must_change = true;

    test_names();
    test_login();
    test_folders();
    test_list();
    test_transfers(0u);
    test_transfers(20u);
    test_trouble();
    TD_DONE();
}
