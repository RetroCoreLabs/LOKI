/**************************************************************************
** LOKI ESP32 - sockets. See net.h.                                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <WiFi.h>
#include <string.h>

#include "net.h"
#include "libhdlc/byte_frame.h"

/* A socket with what it read and what it still has to write. */
typedef struct
{
    WiFiClient c;
    uint8_t    in[256];
    uint16_t   in_off, in_len;
    uint8_t    out[512];
    uint16_t   out_off, out_len;
} sock;

static const loki_settings *s_set;
static ndm_term_server     *s_ts;
static ndm_hdlc_route      *s_routes;

static WiFiServer  s_telnet(23);
static sock        s_tsock[NDM_TS_SESSIONS];
static bool        s_tused[NDM_TS_SESSIONS];

static WiFiServer *s_hsrv[LOKI_HDLC_CHANNELS];
static sock        s_hsock[LOKI_HDLC_CHANNELS];
static bool        s_hup[LOKI_HDLC_CHANNELS];
static uint32_t    s_hdial_at[LOKI_HDLC_CHANNELS];

void net_begin(const loki_settings *s, ndm_term_server *ts, ndm_hdlc_route *routes)
{
    unsigned ch;
    s_set = s;
    s_ts = ts;
    s_routes = routes;
    WiFi.mode(WIFI_STA);
    WiFi.setHostname(s->hostname);
    if (s->ssid[0] != '\0')
        WiFi.begin(s->ssid, s->pass);           /* reconnects by itself */
    s_telnet.begin();
    s_telnet.setNoDelay(true);
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
        if (s->hdlc[ch].mode == NDM_HDLC_ROUTE_TCP_SERVER)
        {
            s_hsrv[ch] = new WiFiServer(s->hdlc[ch].port);
            s_hsrv[ch]->begin();
            s_hsrv[ch]->setNoDelay(true);
        }
}

/* Write what is waiting; never blocks for long. @return false when the
 * socket has gone. */
static bool flush_out(sock *k)
{
    while (k->out_off < k->out_len)
    {
        int n = k->c.write(&k->out[k->out_off], k->out_len - k->out_off);
        if (n <= 0)
            return k->c.connected();
        k->out_off = (uint16_t)(k->out_off + n);
    }
    k->out_off = 0u;
    k->out_len = 0u;
    return true;
}

/* Read more only when everything read before has been taken. */
static void fill_in(sock *k)
{
    int n;
    if (k->in_off < k->in_len)
        return;
    k->in_off = 0u;
    k->in_len = 0u;
    if (k->c.available() <= 0)
        return;
    n = k->c.read(k->in, sizeof(k->in));
    if (n > 0)
        k->in_len = (uint16_t)n;
}

/* ---- telnet --------------------------------------------------------------------- */

static void telnet_poll(uint32_t now)
{
    unsigned i;
    if (s_telnet.hasClient())
    {
        WiFiClient c = s_telnet.accept();
        int sid = ndm_ts_accept(s_ts, now);
        if (sid < 0)
        {
            c.print("LOKI: all sessions in use\r\n");
            c.stop();
        }
        else
        {
            sock *k = &s_tsock[sid];
            k->c = c;
            k->c.setNoDelay(true);
            k->in_off = k->in_len = k->out_off = k->out_len = 0u;
            s_tused[sid] = true;
        }
    }
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
    {
        sock *k = &s_tsock[i];
        if (!s_tused[i])
            continue;
        fill_in(k);
        if (k->in_off < k->in_len)
            k->in_off = (uint16_t)(k->in_off +
                                   ndm_ts_input(s_ts, (int)i, &k->in[k->in_off],
                                                k->in_len - k->in_off, now));
        if (k->out_len == 0u)
            k->out_len = (uint16_t)ndm_ts_output(s_ts, (int)i, k->out, sizeof(k->out));
        bool alive = flush_out(k) && k->c.connected();
        if (!alive || (ndm_ts_closing(s_ts, (int)i) && k->out_len == 0u))
        {
            k->c.stop();
            ndm_ts_hangup(s_ts, (int)i);
            s_tused[i] = false;
        }
    }
    ndm_ts_tick(s_ts, now);
}

/* ---- HDLC routes ------------------------------------------------------------------ */

static void route_poll(unsigned ch, uint32_t now)
{
    const loki_hdlc_setting *h = &s_set->hdlc[ch];
    ndm_hdlc_route *r = &s_routes[ch];
    sock *k = &s_hsock[ch];

    if (h->mode == NDM_HDLC_ROUTE_OFF)
        return;
    if (!s_hup[ch])
    {
        bool got = false;
        if (h->mode == NDM_HDLC_ROUTE_TCP_SERVER && s_hsrv[ch] != NULL && s_hsrv[ch]->hasClient())
        {
            k->c = s_hsrv[ch]->accept();
            got = true;
        }
        else if (h->mode == NDM_HDLC_ROUTE_TCP_CLIENT && WiFi.status() == WL_CONNECTED &&
                 (int32_t)(now - s_hdial_at[ch]) >= 0)
        {
            s_hdial_at[ch] = now + NET_DIAL_EVERY_MS;
            got = k->c.connect(h->host, h->port, NET_DIAL_TIMEOUT_MS) != 0;
        }
        if (!got)
            return;
        k->c.setNoDelay(true);
        k->in_off = k->in_len = k->out_off = k->out_len = 0u;
        s_hup[ch] = true;
        ndm_hr_set_state(r, true, h->mode);
    }
    else if (h->mode == NDM_HDLC_ROUTE_TCP_SERVER && s_hsrv[ch]->hasClient())
    {
        /* LAPB is point to point: one peer at a time. */
        WiFiClient extra = s_hsrv[ch]->accept();
        extra.stop();
    }

    fill_in(k);
    if (k->in_off < k->in_len)
        k->in_off = (uint16_t)(k->in_off + ndm_hr_tcp_in(r, &k->in[k->in_off], k->in_len - k->in_off));
    if (k->out_len == 0u)
        k->out_len = (uint16_t)ndm_hr_tcp_out(r, k->out, sizeof(k->out));
    if (!flush_out(k) || !k->c.connected())
    {
        k->c.stop();
        s_hup[ch] = false;
        ndm_hr_set_state(r, false, h->mode);
    }
}

void net_poll(uint32_t now_ms)
{
    unsigned ch;
    telnet_poll(now_ms);
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
        route_poll(ch, now_ms);
}

void net_status(char *buf, unsigned cap)
{
    unsigned i, sessions = 0u, n;
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
        if (s_tused[i])
            sessions++;
    n = (unsigned)snprintf(buf, cap, "wifi %s  ip %s  telnet sessions %u\r\n",
                           (WiFi.status() == WL_CONNECTED) ? "up" : "down",
                           WiFi.localIP().toString().c_str(), sessions);
    for (i = 0u; i < LOKI_HDLC_CHANNELS && n < cap; i++)
    {
        const ndm_hr_stats *st = &s_routes[i].stats;
        n += (unsigned)snprintf(buf + n, cap - n,
                                "hdlc %u: %s  frames in %lu out %lu  fcs errors %lu\r\n", i,
                                s_set->hdlc[i].mode == NDM_HDLC_ROUTE_OFF ? "off"
                                : s_hup[i]                                 ? "connected"
                                                                           : "waiting",
                                (unsigned long)st->frames_from_tcp,
                                (unsigned long)st->frames_to_tcp, (unsigned long)st->fcs_errors);
    }
}
