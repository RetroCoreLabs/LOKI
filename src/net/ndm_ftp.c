/**************************************************************************
** FTP SERVER. See ndm_ftp.h.                                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

#include "ndm_ftp.h"

enum
{
    JOB_NONE = 0,
    JOB_CWD, JOB_SIZE, JOB_MDTM, JOB_RNFR,      /* look at f->path             */
    JOB_DELE_LOOK, JOB_RMD_LOOK,                /* is it a file, a folder?     */
    JOB_REMOVE, JOB_RENAME, JOB_MKD,
    JOB_RETR, JOB_LIST, JOB_NLST, JOB_STOR,     /* these use the data connection */
    JOB_ORPHAN                                  /* its user is gone: let it end */
};

static bool is_transfer(uint8_t job) { return job >= JOB_RETR && job <= JOB_STOR; }

static void say(ndm_ftp *f, const char *fmt, ...)
{
    va_list ap;
    int     n;
    size_t  room = sizeof(f->out) - f->out_len;

    va_start(ap, fmt);
    n = vsnprintf(&f->out[f->out_len], room, fmt, ap);
    va_end(ap);
    /* A command is only taken when the answers before it are out, so this
     * always fits; cut, never overrun, if that were ever wrong. */
    if (n > 0)
        f->out_len = (uint16_t)(f->out_len + (((size_t)n < room - 2u) ? (size_t)n : room - 3u));
    f->out[f->out_len++] = '\r';
    f->out[f->out_len++] = '\n';
}

void ndm_ftp_init(ndm_ftp *f, const AuthUserStore *store, ndm_file_cli *file)
{
    memset(f, 0, sizeof(*f));
    f->store = store;
    f->file  = file;
}

bool ndm_ftp_connect(ndm_ftp *f, const uint8_t ip[4], uint32_t now)
{
    const AuthUserStore *store = f->store;
    ndm_file_cli        *file  = f->file;

    if (f->connected || f->job != JOB_NONE)
        return false;
    ndm_ftp_init(f, store, file);
    memcpy(f->ip, ip, 4u);
    f->connected = true;
    f->seen      = now;
    strcpy(f->cwd, "/");
    say(f, "220 LOKI SD card");
    return true;
}

bool ndm_ftp_closing(const ndm_ftp *f) { return f->closing; }

void ndm_ftp_hangup(ndm_ftp *f)
{
    f->connected   = false;
    f->passive     = false;
    f->data_finish = f->data_open;
    f->data_open   = false;
    if (f->job != JOB_NONE)
    {
        ndm_file_cli_close(f->file, false);     /* half an upload is thrown away */
        f->job = JOB_ORPHAN;
    }
}

/* ---- names -------------------------------------------------------------------- */

/* cwd + what was typed, without "." and ".."; into f->path. */
static bool make_path(ndm_ftp *f, const char *arg)
{
    char   full[2u * NDM_FILE_PATH_MAX + 2u];
    size_t len = 0u, i = 0u, n;

    if (strlen(arg) > NDM_FILE_PATH_MAX)
        return false;
    snprintf(full, sizeof(full), "%s/%s", (arg[0] == '/') ? "" : f->cwd, arg);
    f->path[0] = '\0';
    while (full[i] != '\0')
    {
        while (full[i] == '/')
            i++;
        for (n = 0u; full[i + n] != '\0' && full[i + n] != '/'; n++)
            if ((unsigned char)full[i + n] < 32u || full[i + n] == '\\')
                return false;                   /* the card's code takes \ for / */
        if (n == 2u && full[i] == '.' && full[i + 1u] == '.')
        {
            while (len > 0u && f->path[--len] != '/')
                ;
        }
        else if (n > 0u && !(n == 1u && full[i] == '.'))
        {
            if (len + 1u + n > NDM_FILE_PATH_MAX)
                return false;
            f->path[len++] = '/';
            memcpy(&f->path[len], &full[i], n);
            len += n;
        }
        f->path[len] = '\0';
        i += n;
    }
    if (len == 0u)
        strcpy(f->path, "/");
    return true;
}

static const char *why(uint8_t status)
{
    switch (status)
    {
    case NDM_LINK_ERR_BUSY:      return "the card is busy with something else, try again";
    case NDM_LINK_ERR_IN_USE:    return "in use by LOKI: eject the image first";
    case NDM_LINK_ERR_NOT_FOUND: return "not found";
    case NDM_LINK_ERR_READ_ONLY: return "write protected";
    case NDM_LINK_ERR_FULL:      return "the card is full";
    case NDM_LINK_ERR_EXISTS:    return "exists already, or the folder is not empty";
    case NDM_LINK_ERR_NO_CARD:   return "no SD card in LOKI";
    case NDM_LINK_ERR_BAD_DATA:  return "bad name";
    case NDM_FC_LINK_LOST:       return "LOKI restarted";
    default:                     return "the card gave an error";
    }
}

static int code_of(uint8_t status)
{
    if (status == NDM_LINK_ERR_BUSY || status == NDM_LINK_ERR_NO_CARD || status == NDM_FC_LINK_LOST)
        return 450;
    return (status == NDM_LINK_ERR_FULL) ? 552 : 550;
}

/* ---- commands -------------------------------------------------------------------- */

static void begin(ndm_ftp *f, uint8_t job, bool started, uint32_t now)
{
    if (!started)
    {
        say(f, "450 %s", why(NDM_LINK_ERR_BUSY));
        return;
    }
    f->job       = job;
    f->told      = false;
    f->aborted   = false;
    f->timed_out = false;
    f->moved_at  = now;
    f->text_len  = 0u;
    f->text_off  = 0u;
}

static void password(ndm_ftp *f, const char *arg, uint32_t now)
{
    AuthUser u;

    if (f->user[0] == '\0')
        say(f, "503 USER first");
    else if (!auth_user_verify_get(f->store, f->user, arg, &u))
    {
        f->user[0]   = '\0';
        f->hold      = true;                    /* a guesser waits, nobody else does */
        f->hold_from = now;
        say(f, "530 Wrong name or password");
        if (++f->tries >= NDM_FTP_LOGIN_TRIES)
            f->closing = true;
    }
    else if (u.must_change)
        say(f, "530 Log in with telnet once and choose a new password first");
    else if (u.level != AUTH_LEVEL_ADMIN)
        say(f, "530 The SD card is for admin users");
    else
    {
        f->logged_in = true;
        say(f, "230 Logged in");
    }
    memset(&u, 0, sizeof(u));
}

/* The commands that need a login and a name. @return false: not one of them. */
static bool name_command(ndm_ftp *f, const char *cmd, const char *arg, uint32_t now)
{
    static const struct { char name[5]; uint8_t job; } T[] = {
        { "CWD", JOB_CWD }, { "SIZE", JOB_SIZE }, { "MDTM", JOB_MDTM }, { "RNFR", JOB_RNFR },
        { "DELE", JOB_DELE_LOOK }, { "RMD", JOB_RMD_LOOK }, { "XRMD", JOB_RMD_LOOK },
        { "RNTO", JOB_RENAME }, { "MKD", JOB_MKD }, { "XMKD", JOB_MKD },
        { "RETR", JOB_RETR }, { "STOR", JOB_STOR }, { "LIST", JOB_LIST }, { "NLST", JOB_NLST } };
    uint32_t rest = f->rest;
    char     from[NDM_FILE_PATH_MAX + 1u];
    uint8_t  job  = JOB_NONE;
    unsigned i;

    for (i = 0u; i < sizeof(T) / sizeof(T[0]); i++)
        if (strcmp(cmd, T[i].name) == 0)
            job = T[i].job;
    if (job == JOB_NONE)
        return false;

    strcpy(from, f->from);
    f->from[0] = '\0';                          /* only the next command may use them */
    f->rest    = 0u;
    if (job == JOB_LIST || job == JOB_NLST)     /* "LIST -la": options for a Unix ls */
        while (arg[0] == '-')
        {
            while (*arg != '\0' && *arg != ' ')
                arg++;
            while (*arg == ' ')
                arg++;
        }
    else if (arg[0] == '\0')
    {
        say(f, "501 %s needs a name", cmd);
        return true;
    }
    if (!make_path(f, arg))
    {
        say(f, "553 %s", why(NDM_LINK_ERR_BAD_DATA));
        return true;
    }
    if (is_transfer(job) && !f->passive && !f->data_open)
    {
        say(f, "425 PASV or EPSV first");
        return true;
    }
    switch (job)
    {
    case JOB_RENAME:
        if (from[0] == '\0')
            say(f, "503 RNFR first");
        else
            begin(f, job, ndm_file_cli_rename(f->file, from, f->path), now);
        break;
    case JOB_MKD:
        begin(f, job, ndm_file_cli_mkdir(f->file, f->path), now);
        break;
    case JOB_RETR:
        begin(f, job, ndm_file_cli_open(f->file, NDM_FILE_READ, rest, f->path), now);
        break;
    case JOB_STOR:
        if (rest != 0u)                         /* the old file is not touched until the end */
            say(f, "504 An upload cannot be continued, send the whole file");
        else
            begin(f, job, ndm_file_cli_open(f->file, NDM_FILE_WRITE, 0u, f->path), now);
        break;
    case JOB_LIST:
    case JOB_NLST:
        begin(f, job, ndm_file_cli_open(f->file, NDM_FILE_LIST, 0u, f->path), now);
        break;
    default:
        begin(f, job, ndm_file_cli_stat(f->file, f->path), now);
        break;
    }
    return true;
}

static bool number(const char *s, uint32_t *out)
{
    uint32_t v = 0u;

    if (*s == '\0')
        return false;
    for (; *s != '\0'; s++)
    {
        if (*s < '0' || *s > '9' || v > (UINT32_MAX - 9u) / 10u)
            return false;
        v = v * 10u + (uint32_t)(*s - '0');
    }
    *out = v;
    return true;
}

static void passive(ndm_ftp *f)
{
    f->passive     = true;
    f->data_finish = f->data_open;              /* an unused one from before */
    f->data_open   = false;
    f->data_end    = false;
    f->data_failed = false;
}

static void command(ndm_ftp *f, uint32_t now)
{
    char  cmd[5] = "";
    char *arg = f->line;
    size_t n = 0u;

    while (*arg != '\0' && *arg != ' ')
    {
        if (n < 4u)
            cmd[n] = (char)((*arg >= 'a' && *arg <= 'z') ? *arg - 32 : *arg);
        n++;
        arg++;
    }
    if (n > 4u)
        cmd[0] = '\0';                          /* no command is that long */
    if (*arg == ' ')
        arg++;                                  /* one: a name may begin with one */

    if (strcmp(cmd, "QUIT") == 0)
    {
        say(f, "221 Bye");
        f->closing = true;
    }
    else if (strcmp(cmd, "USER") == 0)
    {
        f->logged_in = false;
        f->user[0]   = '\0';
        if (arg[0] == '\0' || strlen(arg) > AUTH_NAME_MAX)
            say(f, "501 Which user?");
        else
        {
            strcpy(f->user, arg);
            say(f, "331 Password?");
        }
    }
    else if (strcmp(cmd, "PASS") == 0)
        password(f, arg, now);
    else if (strcmp(cmd, "NOOP") == 0)
        say(f, "200 OK");
    else if (strcmp(cmd, "SYST") == 0)
        say(f, "215 UNIX Type: L8");
    else if (strcmp(cmd, "FEAT") == 0)
        say(f, "211-Also:\r\n EPSV\r\n MDTM\r\n PASV\r\n REST STREAM\r\n SIZE\r\n211 End");
    else if (cmd[0] == '\0' || strcmp(cmd, "AUTH") == 0)
        say(f, "502 Not known here");
    else if (!f->logged_in)
        say(f, "530 Log in first");
    else if (name_command(f, cmd, arg, now))
        ;
    else if (strcmp(cmd, "PWD") == 0 || strcmp(cmd, "XPWD") == 0)
        say(f, "257 \"%s\"", f->cwd);
    else if (strcmp(cmd, "CDUP") == 0 || strcmp(cmd, "XCUP") == 0)
    {
        (void)make_path(f, "..");
        strcpy(f->cwd, f->path);
        say(f, "250 %s", f->cwd);
    }
    else if (strcmp(cmd, "TYPE") == 0)
        say(f, (strchr("AaIiLl", arg[0]) != NULL && arg[0] != '\0') ? "200 Files go as they are" : "504 A or I");
    else if (strcmp(cmd, "MODE") == 0)
        say(f, (arg[0] == 'S' || arg[0] == 's') ? "200 OK" : "504 S only");
    else if (strcmp(cmd, "STRU") == 0)
        say(f, (arg[0] == 'F' || arg[0] == 'f') ? "200 OK" : "504 F only");
    else if (strcmp(cmd, "ALLO") == 0)
        say(f, "202 Not needed");
    else if (strcmp(cmd, "ABOR") == 0)
        say(f, "226 Nothing to stop");
    else if (strcmp(cmd, "REST") == 0)
    {
        if (number(arg, &f->rest))
            say(f, "350 From byte %lu", (unsigned long)f->rest);
        else
            say(f, "501 From which byte?");
    }
    else if (strcmp(cmd, "PASV") == 0)
    {
        passive(f);
        say(f, "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)", f->ip[0], f->ip[1], f->ip[2], f->ip[3],
            NDM_FTP_DATA_PORT >> 8, NDM_FTP_DATA_PORT & 0xFFu);
    }
    else if (strcmp(cmd, "EPSV") == 0)
    {
        if (arg[0] == '2')
            say(f, "522 Only IPv4 (1)");
        else
        {
            passive(f);
            say(f, "229 Entering Extended Passive Mode (|||%u|)", NDM_FTP_DATA_PORT);
        }
    }
    else if (strcmp(cmd, "PORT") == 0 || strcmp(cmd, "EPRT") == 0)
        say(f, "502 Set your FTP program to passive");
    else
        say(f, "502 Not known here");
}

size_t ndm_ftp_input(ndm_ftp *f, const uint8_t *in, size_t n, uint32_t now)
{
    size_t i;

    for (i = 0u; i < n && !f->line_ready && !f->closing && !f->hold; i++)
    {
        uint8_t b = in[i];

        /* Some programs put telnet's "interrupt" (two bytes from FF) before ABOR. */
        if (f->skip_next || b == 0xFFu)
        {
            f->skip_next = !f->skip_next;
            continue;
        }
        if (b == '\n')
        {
            f->line[f->line_len] = '\0';
            f->line_ready = true;
            f->seen = now;
        }
        else if (b != '\r' && b != 0u)
        {
            if (f->line_len < NDM_FTP_LINE)
                f->line[f->line_len++] = (char)b;
            else
                f->line_long = true;
        }
    }
    return i;
}

size_t ndm_ftp_output(ndm_ftp *f, uint8_t *out, size_t cap, uint32_t now)
{
    size_t n = f->out_len;

    if (f->hold && now - f->hold_from < NDM_FTP_LOGIN_DELAY)
        return 0u;
    f->hold = false;
    if (n > cap)
        n = cap;
    memcpy(out, f->out, n);
    memmove(f->out, &f->out[n], f->out_len - n);
    f->out_len = (uint16_t)(f->out_len - n);
    return n;
}

/* ---- carrying on --------------------------------------------------------------------- */

static void end_transfer(ndm_ftp *f)
{
    f->passive     = false;
    f->data_finish = f->data_open;
    f->data_open   = false;
    f->job         = JOB_NONE;
}

static void poll_transfer(ndm_ftp *f, uint32_t now)
{
    const ndm_file_cli *c    = f->file;
    bool                sends = f->job != JOB_STOR;

    if (!f->told && c->state == NDM_FC_ENDED && c->status != 0u)
    {
        say(f, "%d %s", code_of(c->status), why(c->status));    /* could not even open it */
        end_transfer(f);
        return;
    }
    if (!f->told && f->data_open && (c->state == NDM_FC_STREAM || c->state == NDM_FC_ENDED))
    {
        say(f, "150 Here it comes");
        f->told     = true;
        f->moved_at = now;
    }
    if (!f->aborted && now - f->moved_at >= (f->told ? NDM_FTP_STALL_MS : NDM_FTP_CONNECT_MS))
    {
        f->aborted   = true;
        f->timed_out = true;
        ndm_file_cli_close(f->file, false);
    }
    if (!f->aborted && f->data_end && (sends || f->data_failed))
    {
        f->aborted = true;                      /* nobody there to read it, or half a file */
        ndm_file_cli_close(f->file, false);
    }
    if (!f->aborted && f->told && !sends && f->data_end)
        ndm_file_cli_close(f->file, true);      /* all of it is in: keep the file */

    if (c->state != NDM_FC_ENDED)
        return;
    if (f->aborted)
        say(f, (f->timed_out && !f->told) ? "425 No data connection" : "426 Stopped");
    else if (c->status != 0u)
        say(f, "%d %s", (code_of(c->status) == 552) ? 552 : 451, why(c->status));
    else if (!f->told || (sends && (ndm_file_cli_waiting(c) != 0u || f->text_len != 0u)))
        return;                                 /* not all sent yet */
    else
        say(f, "226 Done");
    end_transfer(f);
}

static void done(ndm_ftp *f, uint32_t now)
{
    const ndm_file_info *i    = &f->file->info;
    uint8_t              job  = f->job;
    bool                 fold = (i->flags & NDM_FILE_IS_FOLDER) != 0u;

    f->job = JOB_NONE;
    if (f->file->status != 0u)
    {
        say(f, "%d %s", code_of(f->file->status), why(f->file->status));
        return;
    }
    switch (job)
    {
    case JOB_CWD:
        if (fold)
            strcpy(f->cwd, f->path);
        say(f, fold ? "250 %s" : "550 %s is not a folder", f->path);
        break;
    case JOB_SIZE:
        if (fold || i->size == UINT32_MAX)
            say(f, "550 No size for that");
        else
            say(f, "213 %lu", (unsigned long)i->size);
        break;
    case JOB_MDTM:
        if (fold || i->time == 0u)
            say(f, "550 No time for that");
        else
            say(f, "213 %04u%02u%02u%02u%02u%02u", 1980u + (unsigned)(i->time >> 25),
                (unsigned)(i->time >> 21) & 15u, (unsigned)(i->time >> 16) & 31u,
                (unsigned)(i->time >> 11) & 31u, (unsigned)(i->time >> 5) & 63u, (unsigned)(i->time & 31u) * 2u);
        break;
    case JOB_RNFR:
        strcpy(f->from, f->path);
        say(f, "350 To what?");
        break;
    case JOB_DELE_LOOK:
    case JOB_RMD_LOOK:
        if (fold != (job == JOB_RMD_LOOK))
            say(f, fold ? "550 That is a folder" : "550 That is not a folder");
        else
            begin(f, JOB_REMOVE, ndm_file_cli_remove(f->file, f->path), now);
        break;
    case JOB_MKD:
        say(f, "257 \"%s\" made", f->path);
        break;
    default:
        say(f, "250 Done");
        break;
    }
}

void ndm_ftp_poll(ndm_ftp *f, uint32_t now)
{
    if (f->job == JOB_ORPHAN)
    {
        if (f->file->state == NDM_FC_ENDED)
            f->job = JOB_NONE;
        return;
    }
    if (!f->connected || f->hold)
        return;

    if (f->line_ready && f->job != JOB_NONE)
    {
        /* Only "stop" can come in between; any other command waits. */
        if (is_transfer(f->job) && !f->aborted && (strcmp(f->line, "ABOR") == 0 || strcmp(f->line, "abor") == 0))
        {
            f->aborted = true;                  /* 426 now, then 226 for the ABOR itself */
            ndm_file_cli_close(f->file, false);
        }
    }
    else if (f->line_ready && f->out_len == 0u && !f->closing)
    {
        if (f->line_long)
            say(f, "500 Line too long");
        else
            command(f, now);
        memset(f->line, 0, sizeof(f->line));    /* may have been a password */
        f->line_len   = 0u;
        f->line_long  = false;
        f->line_ready = false;
    }

    if (is_transfer(f->job))
        poll_transfer(f, now);
    else if (f->job != JOB_NONE && f->file->state == NDM_FC_ENDED)
        done(f, now);

    if (f->job != JOB_NONE)
        f->seen = now;
    else if (!f->closing && now - f->seen >= NDM_FTP_IDLE_MS)
    {
        say(f, "421 Nothing to do for 30 minutes");
        f->closing = true;
    }
}

/* ---- the data connection ----------------------------------------------------------------- */

bool ndm_ftp_data_wanted(const ndm_ftp *f)
{
    return f->connected && f->logged_in && f->passive && !f->data_open && !f->data_end && !f->data_finish;
}

void ndm_ftp_data_opened(ndm_ftp *f, uint32_t now)
{
    f->data_open = true;
    f->moved_at  = now;
}

void ndm_ftp_data_closed(ndm_ftp *f, bool ok)
{
    if (!f->data_open || f->data_end)
        return;                                 /* what it said first counts: a socket that
                                                 * ended well gives an error when asked again */
    f->data_end    = true;
    f->data_failed = !ok;
}

size_t ndm_ftp_data_in(ndm_ftp *f, const uint8_t *in, size_t n, uint32_t now)
{
    if (f->job == JOB_NONE)
        return 0u;                              /* before STOR: let it wait */
    if (f->job != JOB_STOR || f->aborted || f->file->state == NDM_FC_ENDED)
        return n;                               /* nobody wants it */
    n = ndm_file_cli_write(f->file, in, n);
    if (n != 0u)
        f->moved_at = now;
    return n;
}

/* One entry of a folder as a line of text. @return false: not all of it is here
 * yet. The entry comes in one piece once its last byte is in (it is taken out
 * of the ring only then). */
static bool list_line(ndm_ftp *f)
{
    static const char MON[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    ndm_file_cli *c = f->file;
    uint8_t       h[NDM_FILE_ENTRY_HDR];
    char          name[256];
    uint32_t      size, time;
    unsigned      month;
    int           n;

    if (ndm_file_cli_waiting(c) < sizeof(h))
        return false;
    h[9] = c->ring[(c->tail + 9u) & (NDM_FILE_RING - 1u)];
    if (ndm_file_cli_waiting(c) < sizeof(h) + h[9])
        return false;
    (void)ndm_file_cli_read(c, h, sizeof(h));
    (void)ndm_file_cli_read(c, (uint8_t *)name, h[9]);
    name[h[9]] = '\0';
    size = (uint32_t)h[1] | ((uint32_t)h[2] << 8) | ((uint32_t)h[3] << 16) | ((uint32_t)h[4] << 24);
    time = (uint32_t)h[5] | ((uint32_t)h[6] << 8) | ((uint32_t)h[7] << 16) | ((uint32_t)h[8] << 24);
    if (f->job == JOB_NLST)
        n = snprintf(f->text, sizeof(f->text), "%s\r\n", name);
    else
    {
        month = (unsigned)(time >> 21) & 15u;
        n = snprintf(f->text, sizeof(f->text), "%s 1 loki loki %10lu %s %2u %5u %s\r\n",
                     (h[0] & NDM_FILE_IS_FOLDER) ? "drwxr-xr-x"
                     : (h[0] & (NDM_FILE_IS_RO | NDM_FILE_IS_USED)) ? "-r--r--r--" : "-rw-r--r--",
                     (unsigned long)size, MON[(month >= 1u && month <= 12u) ? month - 1u : 0u],
                     ((time >> 16) & 31u) ? (unsigned)(time >> 16) & 31u : 1u, 1980u + (unsigned)(time >> 25), name);
    }
    f->text_len = (uint16_t)n;
    f->text_off = 0u;
    return true;
}

size_t ndm_ftp_data_out(ndm_ftp *f, uint8_t *out, size_t cap, uint32_t now)
{
    size_t got = 0u, n;

    if (!f->told || f->aborted || !f->data_open)
        return 0u;
    if (f->job == JOB_RETR)
        got = ndm_file_cli_read(f->file, out, cap);
    else if (f->job == JOB_LIST || f->job == JOB_NLST)
        while (got < cap && (f->text_len != 0u || list_line(f)))
        {
            n = (size_t)(f->text_len - f->text_off);
            if (n > cap - got)
                n = cap - got;
            memcpy(&out[got], &f->text[f->text_off], n);
            got        += n;
            f->text_off = (uint16_t)(f->text_off + n);
            if (f->text_off == f->text_len)
                f->text_len = 0u;
        }
    if (got != 0u)
        f->moved_at = now;
    return got;
}

bool ndm_ftp_data_finish(ndm_ftp *f)
{
    bool now = f->data_finish;

    f->data_finish = false;
    return now;
}
