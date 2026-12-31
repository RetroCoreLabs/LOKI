/**************************************************************************
** SFTP SERVER. See ndm_sftp.h.                                           **
**                                                                        **
** Requests are answered one at a time, in the order they came. A program **
** sends many READs or WRITEs ahead; they wait in the SSH connection.     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "ndm_sftp.h"

enum { P_LENGTH = 0, P_BODY, P_READY, P_DATA, P_WRITTEN };      /* the request */
enum { K_NONE = 0, K_READ, K_WRITE, K_FOLDER };
enum
{
    JOB_NONE = 0,
    JOB_STAT, JOB_REMOVE_LOOK, JOB_RMDIR_LOOK, JOB_PLAIN,
    JOB_OPEN, JOB_OPENDIR, JOB_CLOSE, JOB_READDIR,
    JOB_JUMP_CLOSE, JOB_JUMP_OPEN,
    JOB_ORPHAN                          /* its user is gone: let it end */
};

enum
{
    FXP_INIT = 1, FXP_VERSION = 2, FXP_OPEN = 3, FXP_CLOSE = 4, FXP_READ = 5, FXP_WRITE = 6,
    FXP_LSTAT = 7, FXP_FSTAT = 8, FXP_SETSTAT = 9, FXP_FSETSTAT = 10, FXP_OPENDIR = 11,
    FXP_READDIR = 12, FXP_REMOVE = 13, FXP_MKDIR = 14, FXP_RMDIR = 15, FXP_REALPATH = 16,
    FXP_STAT = 17, FXP_RENAME = 18,
    FXP_STATUS = 101, FXP_HANDLE = 102, FXP_DATA = 103, FXP_NAME = 104, FXP_ATTRS = 105
};
enum { FX_OK = 0, FX_EOF = 1, FX_NO_SUCH_FILE = 2, FX_DENIED = 3, FX_FAILURE = 4, FX_BAD_MESSAGE = 5, FX_UNSUPPORTED = 8 };
enum { FXF_READ = 1, FXF_WRITE = 2, FXF_APPEND = 4, FXF_CREAT = 8, FXF_TRUNC = 16, FXF_EXCL = 32 };

#define ATTR_SIZE  1u
#define ATTR_PERM  4u
#define ATTR_TIME  8u
#define ATTR_LEN  24u                   /* flags, size, rights, two times            */
#define WRITE_HDR 25u                   /* type, id, handle (4 + 4), offset, length  */
#define NAME_MAX_LEN (4u + 255u + 4u + NDM_FILE_LS_MAX + ATTR_LEN)

/* ---- putting an answer together ---------------------------------------------- */

static uint32_t rd32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void put32(ndm_sftp *f, uint32_t v)
{
    wr32(&f->out[f->out_len], v);
    f->out_len = (uint16_t)(f->out_len + 4u);
}

static void put_text(ndm_sftp *f, const char *s)
{
    size_t n = strlen(s);

    put32(f, (uint32_t)n);
    memcpy(&f->out[f->out_len], s, n);
    f->out_len = (uint16_t)(f->out_len + n);
}

static uint32_t id_of(const ndm_sftp *f) { return rd32(&f->in[1]); }

/* The length goes in last, by answer(). */
static void begin(ndm_sftp *f, uint8_t type)
{
    f->out_off = 0u;
    f->out_len = 4u;
    f->out[f->out_len++] = type;
    put32(f, id_of(f));
}

/* The request is answered: the next one may come in. */
static void answer(ndm_sftp *f, uint32_t data)
{
    wr32(f->out, f->out_len - 4u + data);
    f->data_left = data;
    f->job       = JOB_NONE;
    f->phase     = P_LENGTH;
    f->in_len    = 0u;
    f->in_want   = 4u;
}

static void status(ndm_sftp *f, uint32_t code, const char *text)
{
    begin(f, FXP_STATUS);
    put32(f, code);
    put_text(f, text);
    put_text(f, "en");
    answer(f, 0u);
}

/* The result of something the card did. */
static void result(ndm_sftp *f, uint8_t st)
{
    if (st == 0u)
        status(f, FX_OK, "done");
    else
        status(f, (st == NDM_LINK_ERR_NOT_FOUND) ? FX_NO_SUCH_FILE
                  : (st == NDM_LINK_ERR_READ_ONLY || st == NDM_LINK_ERR_IN_USE) ? FX_DENIED : FX_FAILURE,
               ndm_file_why(st));
}

/* The card's date and time as seconds since 1970. LOKI has no time zone; its
 * clock is given as it is. */
static uint32_t unix_time(uint32_t t)
{
    uint32_t y = 1980u + (t >> 25), m = (t >> 21) & 15u, d = (t >> 16) & 31u, days;

    if (m < 1u || m > 12u || d < 1u)
        return 0u;
    if (m <= 2u)                                /* the year begins in March: the odd day is last */
    {
        y--;
        m += 12u;
    }
    days = 365u * y + y / 4u - y / 100u + y / 400u + (153u * (m - 3u) + 2u) / 5u + d - 1u - 719468u;
    return days * 86400u + ((t >> 11) & 31u) * 3600u + ((t >> 5) & 63u) * 60u + (t & 31u) * 2u;
}

static void put_attrs(ndm_sftp *f, uint8_t flags, uint32_t size, uint32_t time)
{
    uint32_t t = unix_time(time);

    put32(f, ATTR_SIZE | ATTR_PERM | ATTR_TIME);
    put32(f, 0u);
    put32(f, size);
    put32(f, (flags & NDM_FILE_IS_FOLDER) ? 0040755u
             : (flags & (NDM_FILE_IS_RO | NDM_FILE_IS_USED)) ? 0100444u : 0100644u);
    put32(f, t);
    put32(f, t);
}

/* ---- taking a request apart -------------------------------------------------- */

typedef struct { const uint8_t *p; uint32_t left; bool ok; } reader;

static uint32_t take32(reader *r)
{
    uint32_t v;

    if (r->left < 4u)
    {
        r->ok = false;
        return 0u;
    }
    v = rd32(r->p);
    r->p    += 4;
    r->left -= 4u;
    return v;
}

/* A name, made whole. @return false: it is not a name for the card. */
static bool take_path(reader *r, char *out)
{
    char     typed[NDM_FILE_PATH_MAX + 1u];
    uint32_t n = take32(r);

    if (!r->ok || n > r->left)
    {
        r->ok = false;
        return false;
    }
    r->left -= n;
    r->p    += n;
    if (n > NDM_FILE_PATH_MAX || memchr(r->p - n, 0, n) != NULL)
        return false;
    memcpy(typed, r->p - n, n);
    typed[n] = '\0';
    return ndm_file_path_make(out, "/", typed);
}

static bool take_handle(reader *r, const ndm_sftp *f)
{
    uint32_t n = take32(r);

    return r->ok && n == 4u && take32(r) == f->handle && r->ok && f->kind != K_NONE;
}

/* ---- requests ------------------------------------------------------------------ */

static void started(ndm_sftp *f, uint8_t job, bool ok)
{
    if (ok)
        f->job = job;
    else
        status(f, FX_FAILURE, "a file or folder is open already; one at a time");
}

static void open_file(ndm_sftp *f, uint32_t how)
{
    bool wr = (how & FXF_WRITE) != 0u;

    if (f->kind != K_NONE)
        started(f, JOB_NONE, false);
    else if (wr && (how & (FXF_READ | FXF_APPEND | FXF_EXCL | FXF_CREAT)) != FXF_CREAT)
        status(f, FX_UNSUPPORTED, "a file can only be replaced as a whole");
    else if (!wr && (how & FXF_READ) == 0u)
        status(f, FX_BAD_MESSAGE, "neither read nor write");
    else
    {
        f->kind = wr ? K_WRITE : K_READ;        /* for good once the card has it open */
        /* Without TRUNC the old file's end stays when less is written. scp opens
         * so and sets the size when all is written; see FXP_CLOSE. */
        f->cut  = (how & FXF_TRUNC) != 0u;
        started(f, JOB_OPEN, ndm_file_cli_open(f->file, wr ? NDM_FILE_WRITE : NDM_FILE_READ, 0u, f->path));
        if (f->job == JOB_NONE)
            f->kind = K_NONE;
    }
}

static void send_data(ndm_sftp *f)
{
    begin(f, FXP_DATA);
    put32(f, f->want);
    f->pos += f->want;
    answer(f, f->want);
}

static void read_file(ndm_sftp *f, uint32_t high, uint32_t low, uint32_t n)
{
    if (high != 0u || low >= f->size)
    {
        status(f, FX_EOF, "end of file");
        return;
    }
    /* All that is asked for and is there: programs ask ahead at fixed steps, and
     * less would make the next READ a jump. */
    f->want = (n < f->size - low) ? n : f->size - low;
    if (f->want > NDM_SFTP_READ_MAX)
        f->want = NDM_SFTP_READ_MAX;
    if (low == f->pos)
        send_data(f);
    else
    {
        f->pos = low;
        f->job = JOB_JUMP_CLOSE;
        ndm_file_cli_close(f->file, false);
    }
}

static void request(ndm_sftp *f)
{
    uint8_t  type = f->in[0];
    reader   r    = { &f->in[1], f->in_len - 1u, true };
    char     to[NDM_FILE_PATH_MAX + 1u];
    uint32_t a, b;
    bool     good;

    if (type == FXP_INIT)
    {
        f->greeted = true;
        f->out_off = 0u;
        f->out_len = 4u;
        f->out[f->out_len++] = FXP_VERSION;
        put32(f, 3u);
        answer(f, 0u);
        return;
    }
    if (!f->greeted || f->in_len < 5u)
    {
        f->closing = true;                      /* not SFTP */
        return;
    }
    (void)take32(&r);                           /* the id; id_of() has it */
    if (f->too_long)
    {
        status(f, FX_BAD_MESSAGE, "too long");
        return;
    }
    switch (type)
    {
    case FXP_OPEN:
        good = take_path(&r, f->path);
        a    = take32(&r);
        if (r.ok && good)
        {
            open_file(f, a);
            return;
        }
        break;
    case FXP_OPENDIR:
        good = take_path(&r, f->path);
        if (r.ok && good)
        {
            started(f, JOB_OPENDIR, f->kind == K_NONE && ndm_file_cli_open(f->file, NDM_FILE_LIST, 0u, f->path));
            return;
        }
        break;
    case FXP_STAT:
    case FXP_LSTAT:
        good = take_path(&r, f->path);
        if (r.ok && good)
        {
            started(f, JOB_STAT, f->kind == K_NONE && ndm_file_cli_stat(f->file, f->path));
            return;
        }
        break;
    case FXP_REMOVE:
    case FXP_RMDIR:
        good = take_path(&r, f->path);
        if (r.ok && good)
        {
            started(f, (type == FXP_REMOVE) ? JOB_REMOVE_LOOK : JOB_RMDIR_LOOK,
                    f->kind == K_NONE && ndm_file_cli_stat(f->file, f->path));
            return;
        }
        break;
    case FXP_MKDIR:
        good = take_path(&r, f->path);
        if (r.ok && good)
        {
            started(f, JOB_PLAIN, f->kind == K_NONE && ndm_file_cli_mkdir(f->file, f->path));
            return;
        }
        break;
    case FXP_RENAME:
        good = take_path(&r, f->path);
        good = take_path(&r, to) && good;
        if (r.ok && good)
        {
            started(f, JOB_PLAIN, f->kind == K_NONE && ndm_file_cli_rename(f->file, f->path, to));
            return;
        }
        break;
    case FXP_REALPATH:
        good = take_path(&r, f->path);
        if (r.ok && good)
        {
            begin(f, FXP_NAME);
            put32(f, 1u);
            put_text(f, f->path);
            put_text(f, f->path);
            put32(f, 0u);                       /* no attributes */
            answer(f, 0u);
            return;
        }
        break;
    case FXP_SETSTAT:
        good = take_path(&r, f->path);
        a    = take32(&r);
        if (r.ok && good)
        {
            if (a & ATTR_SIZE)
                status(f, FX_UNSUPPORTED, "the size cannot be set");
            else
                status(f, FX_OK, "not kept on this card");
            return;
        }
        break;
    case FXP_CLOSE:
        if (!take_handle(&r, f))
            break;
        if (f->kind == K_WRITE && !f->bad && !f->cut)
        {
            f->bad     = true;
            f->bad_why = "a file can only be replaced as a whole";
        }
        ndm_file_cli_close(f->file, f->kind == K_WRITE && !f->bad);
        f->job = JOB_CLOSE;
        return;
    case FXP_READ:
        good = take_handle(&r, f) && f->kind == K_READ;
        a    = take32(&r);
        b    = take32(&r);
        if (!good || !r.ok)
            break;
        read_file(f, a, b, take32(&r));
        return;
    case FXP_READDIR:
        if (!take_handle(&r, f) || f->kind != K_FOLDER)
            break;
        f->job = JOB_READDIR;
        return;
    case FXP_FSTAT:
        if (!take_handle(&r, f))
            break;
        begin(f, FXP_ATTRS);
        put_attrs(f, (f->kind == K_FOLDER) ? NDM_FILE_IS_FOLDER : 0u, (f->kind == K_WRITE) ? f->pos : f->size, f->time);
        answer(f, 0u);
        return;
    case FXP_FSETSTAT:
        if (!take_handle(&r, f))
            break;
        a = take32(&r);
        if (!r.ok)
            break;
        /* The size of what is written, said again at the end: that is what it is. */
        if ((a & ATTR_SIZE) != 0u && !(take32(&r) == 0u && take32(&r) == f->pos && r.ok && f->kind == K_WRITE))
            status(f, FX_UNSUPPORTED, "the size cannot be set");
        else
        {
            f->cut = f->cut || (a & ATTR_SIZE) != 0u;
            status(f, FX_OK, "not kept on this card");
        }
        return;
    default:
        status(f, FX_UNSUPPORTED, "not known here");
        return;
    }
    status(f, r.ok ? FX_FAILURE : FX_BAD_MESSAGE, r.ok ? "bad name, or not an open file" : "damaged request");
}

/* ---- coming in --------------------------------------------------------------------- */

/* All of `in` that was wanted is there. */
static void piece_in(ndm_sftp *f)
{
    if (f->phase == P_LENGTH)
    {
        f->left = rd32(f->in);
        if (f->left == 0u || f->left > NDM_SFTP_PACKET_MAX)
        {
            f->closing = true;                  /* not SFTP, or lost its place */
            return;
        }
        f->phase    = P_BODY;
        f->in_len   = 0u;
        f->in_want  = 1u;                       /* the type decides how much more */
        f->too_long = false;
        f->left    -= 1u;
        return;
    }
    if (f->in_len == 1u && f->left != 0u)
    {
        uint32_t more = (f->in[0] == FXP_WRITE) ? WRITE_HDR - 1u : NDM_SFTP_IN - 1u;

        if (more > f->left)
            more = f->left;
        f->in_want = (uint16_t)(f->in_want + more);
        f->left   -= more;
        return;
    }
    if (f->in[0] == FXP_WRITE && f->greeted)
    {
        reader r = { &f->in[5], (f->in_len >= 5u) ? f->in_len - 5u : 0u, true };

        if (f->in_len < 5u)
        {
            f->closing = true;
            return;
        }
        f->phase = P_DATA;                      /* the rest goes to the card as it comes */
        if (!take_handle(&r, f) || f->kind != K_WRITE)
            f->too_long = true;                 /* nowhere to put it */
        else if (take32(&r) != 0u || take32(&r) != f->pos || !r.ok || take32(&r) != f->left)
        {
            f->bad     = true;
            f->bad_why = "a file must be written from start to end";
        }
        return;
    }
    f->too_long = f->left != 0u;                /* a body longer than `in`: swallow it */
    f->phase    = f->too_long ? P_DATA : P_READY;
}

/* Data of a WRITE, or the end of a request that is too long. */
static size_t data_in(ndm_sftp *f, const uint8_t *in, size_t n)
{
    if (n > f->left)
        n = f->left;
    if (!f->too_long && !f->bad)
    {
        if (f->file->state == NDM_FC_ENDED)     /* the card gave up: full, for example */
        {
            f->bad     = true;
            f->bad_why = ndm_file_why(f->file->status);
        }
        else
        {
            n = ndm_file_cli_write(f->file, in, n);
            f->pos += (uint32_t)n;
        }
    }
    f->left -= (uint32_t)n;
    return n;
}

size_t ndm_sftp_input(ndm_sftp *f, const uint8_t *in, size_t n, uint32_t now)
{
    size_t i = 0u, k;

    if (!f->connected)
        return n;
    while (i < n && !f->closing && f->phase != P_READY && f->phase != P_WRITTEN)
    {
        f->seen = now;
        if (f->phase == P_DATA)
        {
            k = data_in(f, &in[i], n - i);
            if (k == 0u && f->left != 0u)
                break;                          /* the card is not ready for more */
            i += k;
        }
        else
        {
            k = (size_t)(f->in_want - f->in_len);
            if (k > n - i)
                k = n - i;
            memcpy(&f->in[f->in_len], &in[i], k);
            f->in_len = (uint16_t)(f->in_len + k);
            i += k;
            if (f->in_len == f->in_want)
                piece_in(f);
        }
        if (f->phase == P_DATA && f->left == 0u)
            f->phase = (f->in[0] == FXP_WRITE) ? P_WRITTEN : P_READY;
    }
    return f->closing ? n : i;
}

/* ---- going out ---------------------------------------------------------------------- */

size_t ndm_sftp_output(ndm_sftp *f, uint8_t *out, size_t cap, uint32_t now)
{
    size_t n = (size_t)(f->out_len - f->out_off), got;

    if (n > cap)
        n = cap;
    memcpy(out, &f->out[f->out_off], n);
    f->out_off = (uint16_t)(f->out_off + n);
    if (f->out_off == f->out_len)
        f->out_off = f->out_len = 0u;
    if (f->out_len == 0u && f->data_left != 0u && n < cap)
    {
        got = ndm_file_cli_read(f->file, &out[n], (cap - n < f->data_left) ? cap - n : f->data_left);
        f->data_left -= (uint32_t)got;
        n += got;
        /* The length was promised and the card stopped short: there is no way to
         * say so in the middle of an answer but to hang up. */
        if (got == 0u && f->file->state == NDM_FC_ENDED)
        {
            f->data_left = 0u;
            f->closing   = true;
        }
    }
    if (n != 0u)
        f->seen = now;
    return n;
}

/* ---- carrying on ----------------------------------------------------------------------- */

static void opened(ndm_sftp *f, uint8_t kind)
{
    const ndm_file_cli *c = f->file;

    if (c->state != NDM_FC_STREAM && c->state != NDM_FC_ENDED)
        return;
    f->kind = K_NONE;
    if (c->state == NDM_FC_ENDED && c->status != 0u)
    {
        result(f, c->status);
        return;
    }
    if (kind == K_READ && c->info.size == UINT32_MAX)
    {
        ndm_file_cli_close(f->file, false);
        f->job = JOB_ORPHAN;                    /* then nothing: see ndm_sftp_poll */
        return;
    }
    f->kind    = kind;
    f->handle += 1u;
    f->size    = c->info.size;
    f->time    = c->info.time;
    f->pos     = 0u;
    f->bad     = false;
    strcpy(f->open_path, f->path);
    begin(f, FXP_HANDLE);
    put32(f, 4u);
    put32(f, f->handle);
    answer(f, 0u);
}

/* As many entries as are here and fit. */
static void more_names(ndm_sftp *f)
{
    ndm_file_info e;
    char          line[NDM_FILE_LS_MAX];
    uint32_t      n     = 0u;
    bool          ended = f->file->state == NDM_FC_ENDED;   /* before looking for the last ones */

    begin(f, FXP_NAME);
    put32(f, 0u);
    while (f->out_len + NAME_MAX_LEN <= sizeof(f->out) && ndm_file_cli_entry(f->file, &e))
    {
        (void)ndm_file_ls_line(line, sizeof(line), &e);
        put_text(f, e.name);
        put_text(f, line);
        put_attrs(f, e.flags, e.size, e.time);
        n++;
    }
    if (n != 0u)
    {
        wr32(&f->out[9], n);
        answer(f, 0u);
        return;
    }
    f->out_len = 0u;                            /* nothing yet */
    if (!ended)
        return;
    if (f->file->status != 0u)
        result(f, f->file->status);
    else
        status(f, FX_EOF, "that was all");
}

static void job_poll(ndm_sftp *f)
{
    const ndm_file_cli *c      = f->file;
    bool                folder = (c->info.flags & NDM_FILE_IS_FOLDER) != 0u;
    uint8_t             job    = f->job, kind;

    if (job == JOB_OPEN || job == JOB_OPENDIR)
    {
        opened(f, (job == JOB_OPENDIR) ? K_FOLDER : f->kind);
        return;
    }
    if (job == JOB_READDIR)
    {
        more_names(f);
        return;
    }
    if (job == JOB_JUMP_OPEN && c->state == NDM_FC_STREAM)
    {
        send_data(f);
        return;
    }
    if (c->state != NDM_FC_ENDED)
        return;
    switch (job)
    {
    case JOB_STAT:
        if (c->status != 0u)
            result(f, c->status);
        else
        {
            begin(f, FXP_ATTRS);
            put_attrs(f, c->info.flags, c->info.size, c->info.time);
            answer(f, 0u);
        }
        break;
    case JOB_REMOVE_LOOK:
    case JOB_RMDIR_LOOK:
        if (c->status != 0u)
            result(f, c->status);
        else if (folder != (job == JOB_RMDIR_LOOK))
            status(f, FX_FAILURE, folder ? "that is a folder" : "that is not a folder");
        else
            started(f, JOB_PLAIN, ndm_file_cli_remove(f->file, f->path));
        break;
    case JOB_CLOSE:
        kind    = f->kind;
        f->kind = K_NONE;
        if (kind != K_WRITE)
            status(f, FX_OK, "closed");
        else if (f->bad)
            status(f, FX_FAILURE, f->bad_why);
        else
            result(f, c->status);
        break;
    case JOB_JUMP_CLOSE:
        f->job = JOB_JUMP_OPEN;
        (void)ndm_file_cli_open(f->file, NDM_FILE_READ, f->pos, f->open_path);
        break;
    case JOB_JUMP_OPEN:
        if (c->status == 0u)
            send_data(f);
        else
        {
            f->pos = UINT32_MAX;                /* nowhere: the next READ jumps again */
            result(f, c->status);
        }
        break;
    default:
        result(f, c->status);
        break;
    }
}

void ndm_sftp_poll(ndm_sftp *f, uint32_t now)
{
    if (f->job == JOB_ORPHAN)
    {
        if (f->file->state != NDM_FC_ENDED && f->file->state != NDM_FC_IDLE)
            return;
        f->job = JOB_NONE;
        if (f->connected)
            status(f, FX_FAILURE, "files of 4 GB or more cannot be read here");
        return;
    }
    if (!f->connected || f->closing)
        return;
    if (f->out_len == 0u && f->data_left == 0u)
    {
        if (f->job != JOB_NONE)
        {
            f->seen = now;
            job_poll(f);
        }
        else if (f->phase == P_READY)
            request(f);
        else if (f->phase == P_WRITTEN)
        {
            if (f->too_long)
                status(f, FX_FAILURE, "not an open file");
            else if (f->bad)
                status(f, FX_FAILURE, f->bad_why);
            else
                status(f, FX_OK, "written");
        }
    }
    if (now - f->seen >= NDM_SFTP_IDLE_MS)
        f->closing = true;
}

/* ---- the connection ----------------------------------------------------------------------- */

void ndm_sftp_init(ndm_sftp *f, ndm_file_cli *file)
{
    memset(f, 0, sizeof(*f));
    f->file    = file;
    f->in_want = 4u;
}

bool ndm_sftp_connect(ndm_sftp *f, uint32_t now)
{
    if (!ndm_sftp_idle(f))
        return false;
    ndm_sftp_init(f, f->file);
    f->connected = true;
    f->seen      = now;
    return true;
}

bool ndm_sftp_closing(const ndm_sftp *f) { return f->closing; }
bool ndm_sftp_idle(const ndm_sftp *f)    { return !f->connected && f->job == JOB_NONE; }

void ndm_sftp_hangup(ndm_sftp *f)
{
    if (!f->connected)
        return;
    f->connected = false;
    f->out_len   = 0u;
    f->data_left = 0u;
    if (f->job != JOB_NONE || f->kind != K_NONE)
    {
        ndm_file_cli_close(f->file, false);     /* half an upload is thrown away */
        f->job  = JOB_ORPHAN;
        f->kind = K_NONE;
    }
}
