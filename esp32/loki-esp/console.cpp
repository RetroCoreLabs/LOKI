/**************************************************************************
** LOKI ESP32 - USB serial console. See console.h.                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <string.h>
#include <stdlib.h>

#include "console.h"
#include "users.h"
#include "net.h"
#include "wifi_join.h"
#include "link_spi.h"
#include "ndm_hdlc_route.h"
#include "fw_update.h"

static loki_settings       *s_set;
static const ndm_esp_link  *s_link;
static bool                 s_spi_ok;
static char                 s_line[160];
static unsigned             s_len;

static void prompt(void) { Serial.print("loki-esp> "); }

void console_begin(loki_settings *s, const ndm_esp_link *link, bool spi_ok)
{
    s_set = s;
    s_link = link;
    s_spi_ok = spi_ok;
    Serial.println();
    Serial.println("LOKI ESP32 - HELP lists the commands");
    if (!spi_ok)
        Serial.println("SPI slave did not start: no link to the RP2350");
    prompt();
}

/* Split a line into at most 6 words, in place. A word in double quotes may
 * hold spaces ("my network"). */
static int words(char *l, char **w)
{
    int n = 0;
    while (n < 6)
    {
        char end = ' ';
        while (*l == ' ')
            l++;
        if (*l == '\0')
            break;
        if (*l == '"')
        {
            end = '"';
            l++;
        }
        w[n++] = l;
        while (*l != '\0' && *l != end)
            l++;
        if (*l != '\0')
            *l++ = '\0';
    }
    return n;
}

static bool is(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

static void stored(void)
{
    Serial.println(settings_save(s_set) ? "stored; used after RESTART" : "NVS did not take it");
}

static void status(void)
{
    static char buf[512];
    net_status(buf, sizeof(buf));
    Serial.print(buf);
    Serial.printf("link %s  peer \"%s\"  exchanges %lu  bad frames %lu  RP2350 restarts %lu\r\n",
                  s_link->up ? "up" : "down", s_link->peer_build,
                  (unsigned long)link_spi_count(), (unsigned long)s_link->frames_bad,
                  (unsigned long)s_link->peer_resets);
    fw_status(buf, sizeof(buf));
    Serial.print(buf);
    Serial.printf("last password check %lu ms\r\n", (unsigned long)users_last_hash_ms());
}

static void hdlc(char **w, int n)
{
    unsigned ch;
    loki_hdlc_setting *h;
    if (n < 3 || (ch = (unsigned)atoi(w[1])) >= LOKI_HDLC_CHANNELS)
    {
        Serial.printf("HDLC <0..%u> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE\r\n",
                      LOKI_HDLC_CHANNELS - 1u);
        return;
    }
    h = &s_set->hdlc[ch];
    if (is(w[2], "OFF"))
        h->mode = NDM_HDLC_ROUTE_OFF;
    else if (is(w[2], "LISTEN") && n >= 4)
    {
        h->mode = NDM_HDLC_ROUTE_TCP_SERVER;
        h->port = (uint16_t)atoi(w[3]);
    }
    else if (is(w[2], "DIAL") && n >= 5)
    {
        h->mode = NDM_HDLC_ROUTE_TCP_CLIENT;
        strncpy(h->host, w[3], sizeof(h->host) - 1u);
        h->port = (uint16_t)atoi(w[4]);
    }
    else if (is(w[2], "ESCAPE") && n >= 4)
        h->escape_ctrl = is(w[3], "ALL");
    else
    {
        Serial.println("not understood");
        return;
    }
    stored();
}

static void user(char **w, int n)
{
    const char *why = "";
    int rc;
    if (n >= 4 && is(w[1], "ADD"))
        rc = users_add(w[2], w[3], n >= 5 && is(w[4], "ADMIN"), &why);
    else if (n >= 3 && is(w[1], "DEL"))
        rc = users_delete(w[2], &why);
    else if (n >= 4 && is(w[1], "PASSWORD"))
        rc = users_set_password(w[2], w[3], &why);
    else
    {
        Serial.println("USER ADD <name> <password> [ADMIN] | USER DEL <name> | USER PASSWORD <name> <password>");
        return;
    }
    Serial.println(rc == 0 ? "done" : why);
}

static void run(char *l)
{
    char *w[6];
    int n = words(l, w);
    unsigned i;
    if (n == 0)
        return;
    if (is(w[0], "STATUS"))
        status();
    else if (is(w[0], "WIFI") && n >= 2)
    {
        Serial.println(wifi_try(w[1], (n >= 3) ? w[2] : "")
                           ? "trying it; stored once it has joined"
                           : "busy, or the name or password is too long");
    }
    else if (is(w[0], "HOSTNAME") && n >= 2)
    {
        strncpy(s_set->hostname, w[1], sizeof(s_set->hostname) - 1u);
        stored();
    }
    else if (is(w[0], "HDLC"))
        hdlc(w, n);
    else if (is(w[0], "USERS"))
        for (i = 0u; i < users_count(); i++)
        {
            const AuthUser *u = users_at(i);
            Serial.printf("%-20s %s%s\r\n", u->name, u->level == AUTH_LEVEL_ADMIN ? "admin" : "user",
                          u->must_change ? "  (must change password)" : "");
        }
    else if (is(w[0], "USER"))
        user(w, n);
    else if (is(w[0], "RESTART"))
    {
        Serial.println("restarting");
        Serial.flush();
        ESP.restart();
    }
    else
        Serial.println("STATUS | WIFI <ssid> <password> (\"...\" around spaces) | HOSTNAME <name> | HDLC ... | USERS | USER ... | RESTART");
}

void console_poll(void)
{
    while (Serial.available() > 0)
    {
        int c = Serial.read();
        if (c == '\r' || c == '\n')
        {
            Serial.println();
            s_line[s_len] = '\0';
            run(s_line);
            memset(s_line, 0, sizeof(s_line));        /* passwords do not linger */
            s_len = 0u;
            prompt();
        }
        else if ((c == 8 || c == 127) && s_len > 0u)
        {
            s_len--;
            Serial.print("\b \b");
        }
        else if (c >= 32 && c < 127 && s_len < sizeof(s_line) - 1u)
        {
            s_line[s_len++] = (char)c;
            Serial.write((uint8_t)c);
        }
    }
}
