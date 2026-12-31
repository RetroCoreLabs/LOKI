/**************************************************************************
** HOST TEST - SFTP to the SD card: ndm_sftp.c on top of both ends of the **
** FILE_* messages, over the real frame layer. The SFTP program is played **
** here, asking ahead as the real ones do. SSH itself is not in it.       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "sd_link.h"
#include "ndm_sftp.h"

static ndm_sftp g_sftp;
static uint8_t  g_tx[BIG * 2u];                         /* requests still to be sent */
static uint32_t g_tx_len, g_tx_at;
static uint8_t  g_rx[BIG * 2u];                         /* answers */
static uint32_t g_rx_len, g_rx_at;
static uint32_t g_id;
static size_t   g_piece = 1460u;
static uint8_t  g_big[BIG];

/* ---- the program's requests --------------------------------------------------- */
static uint32_t g_len_at;

static void u8(uint8_t v) { g_tx[g_tx_len++] = v; }
static void u32(uint32_t v) { u8((uint8_t)(v >> 24)); u8((uint8_t)(v >> 16)); u8((uint8_t)(v >> 8)); u8((uint8_t)v); }
static void str(const char *s) { u32((uint32_t)strlen(s)); while (*s != '\0') u8((uint8_t)*s++); }
static uint32_t req(uint8_t type)
{
    g_len_at = g_tx_len;
    u32(0u);
    u8(type);
    u32(++g_id);
    return g_id;
}
static void done_req(void)
{
    uint32_t end = g_tx_len, n = end - g_len_at - 4u;
    g_tx_len = g_len_at;
    u32(n);
    g_tx_len = end;
}
static void path_req(uint8_t type, const char *p) { (void)req(type); str(p); done_req(); }
static void open_req(const char *p, uint32_t how) { (void)req(3u); str(p); u32(how); u32(0u); done_req(); }
static void handle_req(uint8_t type, uint32_t h) { (void)req(type); u32(4u); u32(h); done_req(); }
static void read_req(uint32_t h, uint32_t off, uint32_t n)
{
    (void)req(5u); u32(4u); u32(h); u32(0u); u32(off); u32(n); done_req();
}
static void write_req(uint32_t h, uint32_t off, const uint8_t *d, uint32_t n)
{
    (void)req(6u); u32(4u); u32(h); u32(0u); u32(off); u32(n);
    memcpy(&g_tx[g_tx_len], d, n);
    g_tx_len += n;
    done_req();
}

/* ---- turns -------------------------------------------------------------------- */
static void turn(void)
{
    size_t n;

    g_now++;
    exchange();
    if ((unsigned)rand() % 3u != 0u)
        (void)ndm_file_srv_work(&g_srv);
    n = g_tx_len - g_tx_at;
    g_tx_at += (uint32_t)ndm_sftp_input(&g_sftp, &g_tx[g_tx_at], n > g_piece ? g_piece : n, g_now);
    ndm_sftp_poll(&g_sftp, g_now);
    n = sizeof(g_rx) - g_rx_len;
    g_rx_len += (uint32_t)ndm_sftp_output(&g_sftp, &g_rx[g_rx_len], n > g_piece ? g_piece : n, g_now);
    if (g_tx_at == g_tx_len)
        g_tx_at = g_tx_len = 0u;
}

static uint32_t rd(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

/* The next answer: its type; body and length behind it. 0 = none came. */
static const uint8_t *g_body;
static uint32_t       g_body_len;
static uint8_t next(uint32_t id)
{
    int     i;
    uint8_t type;

    if (g_rx_at == g_rx_len)
        g_rx_at = g_rx_len = 0u;
    for (i = 0; i < 60000 && !ndm_sftp_closing(&g_sftp); i++)
    {
        uint32_t have = g_rx_len - g_rx_at;
        if (have >= 4u && have >= 4u + rd(&g_rx[g_rx_at]))
            break;
        turn();
    }
    if (g_rx_len - g_rx_at < 9u || g_rx_len - g_rx_at < 4u + rd(&g_rx[g_rx_at]))
        return 0u;                                      /* nothing, or not all of it */
    type       = g_rx[g_rx_at + 4u];
    g_body     = &g_rx[g_rx_at + 9u];
    g_body_len = rd(&g_rx[g_rx_at]) - 5u;
    CHECK_EQ(rd(&g_rx[g_rx_at + 5u]), id, "answers come in order, each to its request");
    g_rx_at += g_body_len + 9u;
    return type;
}
static uint32_t status_of(uint32_t id)                  /* 99: not a status */
{
    return (next(id) == 101u) ? rd(g_body) : 99u;
}
static uint32_t handle_of(uint32_t id)                  /* 0: refused */
{
    return (next(id) == 102u && rd(g_body) == 4u) ? rd(&g_body[4]) : 0u;
}

static void hello(void)
{
    static const uint8_t INIT[9] = { 0u, 0u, 0u, 5u, 1u, 0u, 0u, 0u, 3u };
    int i;

    CHECK(ndm_sftp_connect(&g_sftp, g_now), "connected");
    g_tx_len = g_tx_at = g_rx_len = g_rx_at = 0u;
    memcpy(g_tx, INIT, sizeof(INIT));
    g_tx_len = sizeof(INIT);
    for (i = 0; i < 20; i++)
        turn();
    CHECK(g_rx_len == 9u && g_rx[4] == 2u && rd(&g_rx[5]) == 3u, "version 3");
    g_rx_len = 0u;
}
static void fresh(void)
{
    static uint8_t session = 1u;
    int i;

    g_damage = 0u; g_read_error = false; g_card_room = sizeof(g_part); g_piece = 1460u;
    for (i = 0; i < FILES; i++)
        C[i].path[0] = '\0';
    rp_boot(session++);
    ndm_el_init(&g_el, session++, "esp", NULL);
    ndm_file_cli_init(&g_cli);
    ndm_el_set_file(&g_el, &g_cli);
    ndm_sftp_init(&g_sftp, &g_cli);
    for (i = 0; i < 20; i++)
        turn();
    hello();
}
static void bye(void)
{
    int i;
    ndm_sftp_hangup(&g_sftp);
    for (i = 0; i < 3000 && !ndm_sftp_idle(&g_sftp); i++)
        turn();
    CHECK(ndm_sftp_idle(&g_sftp), "the file is let go");
}

/* As OpenSSH: 64 requests of 32 KB ahead. @return bytes got, whole and right. */
static uint32_t get_all(const char *p, uint32_t len, uint32_t step)
{
    uint32_t h, off, first, n = 0u, k;

    open_req(p, 1u);
    h = handle_of(g_id);
    if (h == 0u)
        return 0u;
    first = g_id + 1u;
    for (off = 0u; off < len + step; off += step)
        read_req(h, off, step);
    for (k = first; k <= g_id; k++)
    {
        uint8_t t = next(k);
        if (t == 103u)
        {
            CHECK(rd(g_body) == g_body_len - 4u && memcmp(&g_body[4], &g_big[n], rd(g_body)) == 0, "the right bytes");
            n += rd(g_body);
        }
        else
            CHECK(t == 101u && rd(g_body) == 1u, "past the end: end of file");
    }
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 0u, "closed");
    return n;
}
static uint32_t put_all(const char *p, uint32_t len, uint32_t step, uint32_t *first_bad)
{
    uint32_t h, off, first, k;

    open_req(p, 2u | 8u | 16u);
    h = handle_of(g_id);
    if (h == 0u)
        return 99u;
    first = g_id + 1u;
    for (off = 0u; off < len; off += step)
        write_req(h, off, &g_big[off], (len - off < step) ? len - off : step);
    *first_bad = 0u;
    for (k = first; k <= g_id; k++)
        if (status_of(k) != 0u && *first_bad == 0u)
            *first_bad = k;
    handle_req(4u, h);
    return status_of(g_id);
}

int main(void)
{
    uint32_t i, h, h2, bad, n;
    cfile   *f;

    srand(4712);
    for (i = 0u; i < BIG; i++)
        g_big[i] = (uint8_t)(i * 31u + i / 251u);

    printf("1. folders\n");
    fresh();
    (void)put_file("/smd", true, NULL, 0u);
    for (i = 0u; i < 40u; i++)
    {
        char name[64];
        snprintf(name, sizeof(name), "/smd/a rather long name for a disc %02u.img", (unsigned)i);
        (void)put_file(name, false, g_big, i * 100u);
    }
    find("/smd/a rather long name for a disc 07.img")->used = true;
    path_req(16u, ".");
    CHECK(next(g_id) == 104u && rd(&g_body[4]) == 1u && g_body[8] == '/', "where am I: /");
    path_req(16u, "/smd/x/../.");
    CHECK(next(g_id) == 104u && rd(&g_body[4]) == 4u && memcmp(&g_body[8], "/smd", 4u) == 0, "a path made whole");
    path_req(17u, "/smd");
    CHECK(next(g_id) == 105u && rd(&g_body[12]) == 0040755u, "a folder");
    path_req(17u, "/smd/a rather long name for a disc 07.img");
    CHECK(next(g_id) == 105u && rd(&g_body[8]) == 700u && rd(&g_body[12]) == 0100444u, "size; in use: read only");
    /* 28 December 2026, 13:05:08 */
    CHECK_EQ(rd(&g_body[16]), 1798463108u, "its time");
    path_req(7u, "/nothing");
    CHECK_EQ(status_of(g_id), 2u, "no such file");
    path_req(11u, "/smd");
    h = handle_of(g_id);
    CHECK(h != 0u, "folder open");
    path_req(17u, "/smd");
    CHECK_EQ(status_of(g_id), 4u, "one thing at a time");
    for (n = 0u;;)
    {
        handle_req(12u, h);
        if (next(g_id) != 104u)
            break;
        CHECK(rd(g_body) != 0u, "never an empty list");
        n += rd(g_body);
    }
    CHECK(rd(g_body) == 1u, "end of the list");
    CHECK_EQ(n, 40u, "every file, once");
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 0u, "closed");
    handle_req(12u, h);
    CHECK_EQ(status_of(g_id), 4u, "an old handle is nothing");
    path_req(11u, "/nothing");
    CHECK_EQ(status_of(g_id), 2u, "no such folder");

    printf("2. down\n");
    (void)put_file("/big.img", false, g_big, BIG);
    (void)put_file("/none", false, g_big, 0u);
    CHECK_EQ(get_all("/big.img", BIG, 32768u), BIG, "all of it");
    CHECK_EQ(g_opens - g_closes, 0, "opened as often as closed");
    CHECK_EQ(get_all("/none", 0u, 32768u), 0u, "an empty file");
    g_piece = 7u;
    CHECK_EQ(get_all("/smd/a rather long name for a disc 39.img", 3900u, 1000u), 3900u, "in tiny pieces");
    g_piece = 1460u;
    open_req("/big.img", 1u);
    h = handle_of(g_id);
    handle_req(8u, h);
    CHECK(next(g_id) == 105u && rd(&g_body[8]) == BIG, "size of the open file");
    read_req(h, 200000u, 5000u);
    CHECK(next(g_id) == 103u && rd(g_body) == 5000u && memcmp(&g_body[4], &g_big[200000], 5000u) == 0, "a jump forward");
    read_req(h, 10u, 50u);
    CHECK(next(g_id) == 103u && rd(g_body) == 50u && memcmp(&g_body[4], &g_big[10], 50u) == 0, "and back");
    read_req(h, BIG - 10u, 500u);
    CHECK(next(g_id) == 103u && rd(g_body) == 10u, "the last ten");
    open_req("/none", 1u);
    CHECK_EQ(status_of(g_id), 4u, "a second file: refused");
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 0u, "closed");
    open_req("/smd", 1u);
    CHECK(status_of(g_id) != 0u, "a folder is not a file");

    printf("3. up\n");
    CHECK_EQ(put_all("/new.img", BIG, 32768u, &bad), 0u, "closed well");
    CHECK_EQ(bad, 0u, "every piece");
    f = find("/new.img");
    CHECK(f != NULL && f->len == BIG && memcmp(f->data, g_big, BIG) == 0, "all of it is there");
    CHECK_EQ(put_all("/new.img", 0u, 1u, &bad), 0u, "an empty file");
    CHECK(find("/new.img")->len == 0u, "in place of the old one");
    CHECK_EQ(put_all("/smd/a rather long name for a disc 07.img", 10u, 10u, &bad), 99u, "in use: refused");
    open_req("/x", 2u);
    CHECK_EQ(status_of(g_id), 8u, "changing a part of a file: not here");
    open_req("/x", 2u | 4u | 8u);
    CHECK_EQ(status_of(g_id), 8u, "nor adding to it");
    (void)put_file("/keep", false, g_big, 100u);
    open_req("/keep", 2u | 8u | 16u);
    h = handle_of(g_id);
    write_req(h, 0u, g_big, 10u);
    CHECK_EQ(status_of(g_id), 0u, "written");
    write_req(h, 20u, g_big, 10u);
    CHECK_EQ(status_of(g_id), 4u, "a hole");
    write_req(h, 10u, g_big, 10u);
    CHECK_EQ(status_of(g_id), 4u, "spoils it");
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 4u, "and close says so");
    CHECK_EQ(find("/keep")->len, 100u, "the old file is still there");
    /* scp: not "empty it first", but the size said when all is written */
    open_req("/keep", 2u | 8u);
    h = handle_of(g_id);
    write_req(h, 0u, g_big, 10u);
    CHECK_EQ(status_of(g_id), 0u, "written over the beginning");
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 4u, "the rest should have stayed: refused");
    CHECK_EQ(find("/keep")->len, 100u, "the old file is still there");
    open_req("/scp", 2u | 8u);
    h = handle_of(g_id);
    write_req(h, 0u, g_big, 10u);
    CHECK_EQ(status_of(g_id), 0u, "written");
    (void)req(10u); u32(4u); u32(h); u32(1u); u32(0u); u32(9u); done_req();
    CHECK_EQ(status_of(g_id), 8u, "another size than was written");
    (void)req(10u); u32(4u); u32(h); u32(1u); u32(0u); u32(10u); done_req();
    CHECK_EQ(status_of(g_id), 0u, "the size that was written");
    handle_req(4u, h);
    CHECK_EQ(status_of(g_id), 0u, "closed well");
    CHECK(find("/scp") != NULL && find("/scp")->len == 10u, "scp's file is there");
    g_card_room = 100000u;
    CHECK_EQ(put_all("/keep", BIG, 32768u, &bad), 4u, "the card is full");
    CHECK(bad != 0u, "said at the piece too");
    CHECK_EQ(find("/keep")->len, 100u, "the old file is still there");
    g_card_room = sizeof(g_part);
    write_req(1234u, 0u, g_big, 20000u);
    CHECK_EQ(status_of(g_id), 4u, "to no open file");
    path_req(17u, "/keep");
    CHECK_EQ(next(g_id), 105u, "and its data is not taken for a request");
    (void)req(9u); str("/keep"); u32(4u); u32(0644u); done_req();
    CHECK_EQ(status_of(g_id), 0u, "rights: accepted");
    (void)req(9u); str("/keep"); u32(1u); u32(0u); u32(5u); done_req();
    CHECK_EQ(status_of(g_id), 8u, "cutting it: not here");

    printf("4. names\n");
    path_req(14u, "/dir");
    CHECK_EQ(status_of(g_id), 0u, "made");
    path_req(13u, "/dir");
    CHECK_EQ(status_of(g_id), 4u, "a folder is not deleted as a file");
    path_req(15u, "/keep");
    CHECK_EQ(status_of(g_id), 4u, "nor a file as a folder");
    path_req(15u, "/dir");
    CHECK(status_of(g_id) == 0u && find("/dir") == NULL, "gone");
    (void)req(18u); str("/keep"); str("/kept"); done_req();
    CHECK(status_of(g_id) == 0u && find("/kept") != NULL, "renamed");
    (void)req(18u); str("/kept"); str("/none"); done_req();
    CHECK_EQ(status_of(g_id), 4u, "not over another file");
    path_req(13u, "/kept");
    CHECK(status_of(g_id) == 0u && find("/kept") == NULL, "deleted");
    path_req(13u, "a\\b");
    CHECK_EQ(status_of(g_id), 4u, "a name the card cannot have");
    path_req(200u, "/x");
    CHECK_EQ(status_of(g_id), 8u, "an extension");
    {
        static char longest[3000];
        memset(longest, 'x', sizeof(longest) - 1u);
        path_req(17u, longest);
        CHECK_EQ(status_of(g_id), 5u, "a request longer than there is room for");
        path_req(16u, "/");
        CHECK_EQ(next(g_id), 104u, "and the one after it is found");
        (void)req(17u); u32(50u); u8('/'); done_req();
        CHECK_EQ(status_of(g_id), 5u, "a name longer than its request");
    }

    printf("5. damaged frames\n");
    g_damage = 6u;
    CHECK_EQ(get_all("/big.img", BIG, 32768u), BIG, "down");
    CHECK_EQ(put_all("/up.img", BIG, 32768u, &bad), 0u, "up");
    CHECK(memcmp(find("/up.img")->data, g_big, BIG) == 0, "right");
    CHECK(g_el.frames_bad > 5u, "frames were damaged");
    g_damage = 0u;

    printf("6. ends\n");
    open_req("/up.img", 2u | 8u | 16u);
    h = handle_of(g_id);
    write_req(h, 0u, g_big, 5000u);
    (void)status_of(g_id);
    bye();
    CHECK_EQ(find("/up.img")->len, BIG, "hung up in an upload: the old file stays");
    CHECK_EQ(g_opens - g_closes, 0, "the card has nothing open");
    hello();
    open_req("/big.img", 1u);
    h2 = handle_of(g_id);
    CHECK(h2 != 0u, "the next one can work");
    g_read_error = true;
    read_req(h2, 0u, 100000u);
    CHECK_EQ(next(g_id), 0u, "the card fails in the middle: no whole answer");
    CHECK(ndm_sftp_closing(&g_sftp), "it hangs up rather than make bytes up");
    g_read_error = false;
    bye();
    hello();
    open_req("/big.img", 1u);
    h = handle_of(g_id);
    rp_boot(99u);
    read_req(h, 250000u, 100u);
    n = next(g_id);
    CHECK(n == 103u || n == 101u, "LOKI restarted: an answer all the same");
    bye();
    hello();
    memcpy(g_tx, "GET / HTTP/1.1\r\n\r\n", 18u);
    g_tx_len = 18u;
    for (i = 0u; i < 20u; i++)
        turn();
    CHECK(ndm_sftp_closing(&g_sftp), "not SFTP: hang up");
    bye();
    hello();
    g_now += NDM_SFTP_IDLE_MS;
    turn();
    CHECK(ndm_sftp_closing(&g_sftp), "30 minutes of nothing");
    bye();
    CHECK_EQ(g_ops_without_turn, 0, "the card is only used when the ND-100 does not need it");
    CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");

    TD_DONE();
}
