/**************************************************************************
** LOKI ESP32 - the settings commands. See cfg_run.h.                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "cfg_run.h"
#include "users.h"
#include "sftp.h"
#include "net.h"
#include "link_spi.h"
#include "fw_update.h"
#include "ndm_hdlc_route.h"

#define RESTART_WAIT_MS 2000u    /* the longest wait for the RP2350 to have the answer */

static loki_settings      *s_set;
static const ndm_esp_link *s_link;
static ndm_espcfg_srv         s_srv;
static bool                s_restart;
static uint32_t            s_restart_at;

static bool is(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

static bool say(char *out, unsigned cap, bool done, const char *text)
{
    snprintf(out, cap, "%s\r\n", text);
    return done;
}

static bool stored(char *out, unsigned cap)
{
    if (!settings_save(s_set))
        return say(out, cap, false, "the settings store did not take it");
    return say(out, cap, true, "stored; used after a restart of the ESP32");
}

static void status(char *out, unsigned cap)
{
    unsigned n;

    net_status(out, cap);
    n = (unsigned)strlen(out);
    snprintf(out + n, cap - n, "link %s  peer \"%s\"  exchanges %lu  bad frames %lu  RP2350 restarts %lu\r\n",
             s_link->up ? "up" : "down", s_link->peer_build, (unsigned long)link_spi_count(),
             (unsigned long)s_link->frames_bad, (unsigned long)s_link->peer_resets);
    n = (unsigned)strlen(out);
    fw_status(out + n, cap - n);
    n = (unsigned)strlen(out);
    snprintf(out + n, cap - n,
             "last password check %lu ms\r\nmemory free %lu KB, least so far %lu KB  ssh stack spare %u bytes\r\n",
             (unsigned long)users_last_hash_ms(), (unsigned long)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024u),
             (unsigned long)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024u), sftp_stack_spare());
}

/* RFC 1123: letters, digits and hyphens, none of these first or last. */
static bool good_hostname(const char *h)
{
    size_t n = strlen(h), i;

    if (n == 0u || n >= sizeof(s_set->hostname) || h[0] == '-' || h[n - 1u] == '-')
        return false;
    for (i = 0u; i < n; i++)
        if (!isalnum((unsigned char)h[i]) && h[i] != '-')
            return false;
    return true;
}

/* @return the port, 0 = not one. */
static uint16_t port_of(const char *w)
{
    char *end;
    long  p = strtol(w, &end, 10);

    return (*w != '\0' && *end == '\0' && p >= 1 && p <= 65535) ? (uint16_t)p : 0u;
}

static bool hdlc(unsigned n, char **w, char *out, unsigned cap)
{
    char              *end;
    long               ch;
    uint16_t           port;
    loki_hdlc_setting *h;
    unsigned           i;

    if (n < 3u)
        return say(out, cap, false, "HDLC <0..3> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE");
    ch = strtol(w[1], &end, 10);
    if (*end != '\0' || ch < 0 || ch >= (long)LOKI_HDLC_CHANNELS)
        return say(out, cap, false, "HDLC lines are 0 to 3");
    h = &s_set->hdlc[ch];
    if (is(w[2], "OFF") && n == 3u)
    {
        h->mode = NDM_HDLC_ROUTE_OFF;
    }
    else if (is(w[2], "LISTEN") && n == 4u)
    {
        port = port_of(w[3]);
        if (port == 0u)
            return say(out, cap, false, "a port is a number from 1 to 65535");
        if (port == 21u || port == 22u || port == 23u || port == 2121u)
            return say(out, cap, false, "ports 21, 22, 23 and 2121 are taken by FTP, SFTP and telnet");
        for (i = 0u; i < LOKI_HDLC_CHANNELS; i++)
            if (i != (unsigned)ch && s_set->hdlc[i].mode == NDM_HDLC_ROUTE_TCP_SERVER && s_set->hdlc[i].port == port)
                return say(out, cap, false, "another HDLC line listens on that port");
        h->mode = NDM_HDLC_ROUTE_TCP_SERVER;
        h->port = port;
    }
    else if (is(w[2], "DIAL") && n == 5u)
    {
        port = port_of(w[4]);
        if (port == 0u)
            return say(out, cap, false, "a port is a number from 1 to 65535");
        if (w[3][0] == '\0' || strlen(w[3]) >= sizeof(h->host))
            return say(out, cap, false, "the address to dial is empty, or longer than 63 characters");
        h->mode = NDM_HDLC_ROUTE_TCP_CLIENT;
        h->port = port;
        strcpy(h->host, w[3]);
    }
    else if (is(w[2], "ESCAPE") && n == 4u && (is(w[3], "ALL") || is(w[3], "NONE")))
    {
        h->escape_ctrl = is(w[3], "ALL");
    }
    else
    {
        return say(out, cap, false, "HDLC <0..3> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE");
    }
    return stored(out, cap);
}

static void users(char *out, unsigned cap)
{
    unsigned i, n = 0u;

    out[0] = '\0';
    for (i = 0u; i < users_count() && n < cap; i++)
    {
        const AuthUser *u = users_at(i);

        n += (unsigned)snprintf(out + n, cap - n, "%-20s %s%s\r\n", u->name,
                                u->level == AUTH_LEVEL_ADMIN ? "admin" : "user",
                                u->must_change ? "  (must change password)" : "");
    }
}

static bool user(unsigned n, char **w, char *out, unsigned cap)
{
    const char *why = "";
    int         rc;

    if ((n == 4u || (n == 5u && is(w[4], "ADMIN"))) && is(w[1], "ADD"))
        rc = users_add(w[2], w[3], n == 5u, &why);
    else if (n == 3u && is(w[1], "DEL"))
        rc = users_delete(w[2], &why);
    else if (n == 4u && is(w[1], "PASSWORD"))
        rc = users_set_password(w[2], w[3], &why);
    else
        return say(out, cap, false,
                   "USER ADD <name> <password> [ADMIN] | USER DEL <name> | USER PASSWORD <name> <password>");
    return say(out, cap, rc == 0, rc == 0 ? "done" : why);
}

bool cfg_run(unsigned n, char **w, char *out, unsigned cap)
{
    if (is(w[0], "STATUS") && n == 1u)
    {
        status(out, cap);
        return true;
    }
    if (is(w[0], "HOSTNAME") && n == 2u)
    {
        if (!good_hostname(w[1]))
            return say(out, cap, false, "a host name is 1 to 32 letters, digits and hyphens, no hyphen first or last");
        strcpy(s_set->hostname, w[1]);
        return stored(out, cap);
    }
    if (is(w[0], "HDLC"))
        return hdlc(n, w, out, cap);
    if (is(w[0], "USERS") && n == 1u)
    {
        users(out, cap);
        return true;
    }
    if (is(w[0], "USER") && n >= 2u)
        return user(n, w, out, cap);
    if (is(w[0], "RESTART") && n == 1u)
    {
        s_restart    = true;
        s_restart_at = millis();
        return say(out, cap, true, "restarting");
    }
    return say(out, cap, false,
               "STATUS | HOSTNAME <name> | HDLC ... | USERS | USER ... | RESTART");
}

static bool from_link(void *ctx, unsigned n, char **w, char *out, unsigned cap)
{
    (void)ctx;
    return cfg_run(n, w, out, cap);
}

void cfg_begin(loki_settings *s, ndm_esp_link *l)
{
    s_set  = s;
    s_link = l;
    ndm_espcfg_srv_init(&s_srv, from_link, NULL);
    ndm_el_set_cfg(l, &s_srv);
}

void cfg_poll(const ndm_esp_link *l)
{
    ndm_espcfg_srv_poll(&s_srv);
    if (s_restart && (ndm_el_cfg_told(l) || millis() - s_restart_at > RESTART_WAIT_MS))
    {
        Serial.flush();
        ESP.restart();
    }
}
