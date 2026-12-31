/**************************************************************************
** LOKI ESP32 - the FTP server's sockets. See ftp.h.                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <WiFi.h>
#include <lwip/sockets.h>
#include <errno.h>

#include "ftp.h"
#include "users.h"
#include "ndm_ftp.h"

/* How often the data connection is served in one turn of the loop: telnet and
 * the HDLC lines get their turn in between. */
#define DATA_TURNS 4

/* A finished transfer: how long the PC may take over the last bytes. */
#define LAST_BYTES_MS 10000u

static WiFiServer    s_ctl_srv(NDM_FTP_PORT);
static WiFiServer    s_data_srv(NDM_FTP_DATA_PORT);
static WiFiClient    s_ctl, s_data;
static bool          s_ctl_up, s_data_up;
static bool          s_lent;             /* SFTP or a download has the file client */
static bool          s_finishing;        /* the transfer is over, its last bytes are not out yet */
static uint32_t      s_finish_at;
static ndm_file_cli  s_file;
static ndm_ftp       s_ftp;

typedef struct
{
    uint8_t b[1460];                    /* one TCP segment */
    size_t  off, len;
} buffer;

static buffer s_ctl_in, s_ctl_out, s_data_in, s_data_out;

void ftp_begin(ndm_esp_link *link)
{
    ndm_file_cli_init(&s_file);
    ndm_el_set_file(link, &s_file);
    ndm_ftp_init(&s_ftp, users_store(), &s_file);
    s_ctl_srv.begin();
    s_ctl_srv.setNoDelay(true);
    s_data_srv.begin();
}

ndm_file_cli *ftp_file_take(void)
{
    if (s_lent || s_ctl_up || (s_file.state != NDM_FC_IDLE && s_file.state != NDM_FC_ENDED))
        return NULL;
    s_lent = true;
    return &s_file;
}

void ftp_file_give_back(void) { s_lent = false; }

const char *ftp_status(void)
{
    static char text[24];

    if (!s_ctl_up)
        return "nobody";
    snprintf(text, sizeof(text), "%s", s_ctl.remoteIP().toString().c_str());
    return text;
}

/* Plain send/recv that never wait: WiFiClient::write waits for a slow reader. */
static bool would_wait(void) { return errno == EAGAIN || errno == EWOULDBLOCK; }

/* @return false: the connection broke. */
static bool put(WiFiClient &c, buffer *k)
{
    while (k->off < k->len)
    {
        int n = send(c.fd(), &k->b[k->off], k->len - k->off, MSG_DONTWAIT);
        if (n < 0)
            return would_wait();
        k->off += (size_t)n;
    }
    k->off = k->len = 0u;
    return true;
}

typedef enum { GOT_OK, GOT_END, GOT_BROKEN } got;

static got get(WiFiClient &c, buffer *k)
{
    int n;

    if (k->off < k->len)
        return GOT_OK;                  /* the last ones are not taken yet */
    k->off = k->len = 0u;
    n = recv(c.fd(), k->b, sizeof(k->b), MSG_DONTWAIT);
    if (n > 0)
        k->len = (size_t)n;
    return (n == 0) ? GOT_END : (n < 0 && !would_wait()) ? GOT_BROKEN : GOT_OK;
}

static void data_close(void)
{
    s_data.stop();
    s_data_up   = false;
    s_finishing = false;
    s_data_in.off = s_data_in.len = s_data_out.off = s_data_out.len = 0u;
}

static void data_poll(uint32_t now)
{
    /* While the last one is finishing, the next one waits its turn. */
    if (!s_finishing && s_data_srv.hasClient())
    {
        WiFiClient c = s_data_srv.accept();

        if (!s_data_up && s_ctl_up && ndm_ftp_data_wanted(&s_ftp) && c.remoteIP() == s_ctl.remoteIP())
        {
            s_data    = c;
            s_data_up = true;
            s_data.setNoDelay(true);
            ndm_ftp_data_opened(&s_ftp, now);
        }
        else
            c.stop();
    }
    if (!s_data_up)
        return;
    for (unsigned i = 0u; i < DATA_TURNS; i++)
    {
        got g = get(s_data, &s_data_in);

        if (s_data_in.off < s_data_in.len)
            s_data_in.off += ndm_ftp_data_in(&s_ftp, &s_data_in.b[s_data_in.off],
                                             s_data_in.len - s_data_in.off, now);
        else if (g != GOT_OK)
        {
            ndm_ftp_data_closed(&s_ftp, g == GOT_END);
            break;
        }
        if (s_data_out.len == 0u)
            s_data_out.len = ndm_ftp_data_out(&s_ftp, s_data_out.b, sizeof(s_data_out.b), now);
        if (!put(s_data, &s_data_out))
        {
            s_data_out.off = s_data_out.len = 0u;   /* nobody will ever take them */
            ndm_ftp_data_closed(&s_ftp, false);
            break;
        }
    }
}

void ftp_poll(uint32_t now)
{
    if (s_ctl_srv.hasClient())
    {
        WiFiClient c  = s_ctl_srv.accept();
        IPAddress  ip = c.localIP();
        uint8_t    a[4] = { ip[0], ip[1], ip[2], ip[3] };

        if (!s_lent && ndm_ftp_connect(&s_ftp, a, now))
        {
            s_ctl    = c;
            s_ctl_up = true;
            s_ctl.setNoDelay(true);
            s_ctl_in.off = s_ctl_in.len = s_ctl_out.off = s_ctl_out.len = 0u;
        }
        else
        {
            const char *busy = s_lent ? "421 The SD card is in use by SFTP or an update; try again soon\r\n"
                                      : "421 One connection at a time, and there is one\r\n";
            (void)send(c.fd(), busy, strlen(busy), MSG_DONTWAIT);
            c.stop();
        }
    }
    data_poll(now);
    if (s_ctl_up)
    {
        got  g     = get(s_ctl, &s_ctl_in);
        bool alive = g == GOT_OK;

        if (s_ctl_in.off < s_ctl_in.len)
            s_ctl_in.off += ndm_ftp_input(&s_ftp, &s_ctl_in.b[s_ctl_in.off], s_ctl_in.len - s_ctl_in.off, now);
        ndm_ftp_poll(&s_ftp, now);
        if (s_ctl_out.len == 0u)
            s_ctl_out.len = ndm_ftp_output(&s_ftp, s_ctl_out.b, sizeof(s_ctl_out.b), now);
        alive = put(s_ctl, &s_ctl_out) && alive;
        /* Nothing more can come in now, so `closing` stays with an empty output
         * once the last words (possibly held back a second) are out. */
        if (!alive || (ndm_ftp_closing(&s_ftp) && s_ctl_out.len == 0u && s_ftp.out_len == 0u))
        {
            s_ctl.stop();
            s_ctl_up = false;
            ndm_ftp_hangup(&s_ftp);
        }
    }
    else if (!s_lent)
        ndm_ftp_poll(&s_ftp, now);
    /* The last bytes are taken from the file and handed to put() above; close
     * only when the socket has them. */
    if (ndm_ftp_data_finish(&s_ftp) && s_data_up)
    {
        s_finishing = true;
        s_finish_at = now;
    }
    if (s_finishing && (s_data_out.len == 0u || !s_ctl_up || now - s_finish_at >= LAST_BYTES_MS))
        data_close();
}
