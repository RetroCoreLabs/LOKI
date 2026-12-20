/**************************************************************************
** LOKI ESP32 - settings kept in NVS. See settings.h.                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>

#include "settings.h"
#include "ndm_hdlc_route.h"

static void key(char *buf, size_t cap, unsigned ch, const char *what)
{
    snprintf(buf, cap, "h%u%s", ch, what);      /* NVS keys are at most 15 characters */
}

void settings_load(loki_settings *s)
{
    Preferences p;
    unsigned ch;
    memset(s, 0, sizeof(*s));
    strcpy(s->hostname, "loki-esp");
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
    {
        s->hdlc[ch].mode = NDM_HDLC_ROUTE_OFF;
        s->hdlc[ch].port = (uint16_t)(LOKI_HDLC_DEFAULT_PORT + ch);
    }
    if (!p.begin("loki", true))
        return;                                  /* nothing stored yet */
    p.getString("ssid", s->ssid, sizeof(s->ssid));
    p.getString("pass", s->pass, sizeof(s->pass));
    if (p.isKey("host"))
        p.getString("host", s->hostname, sizeof(s->hostname));
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
    {
        char k[16];
        key(k, sizeof(k), ch, "mode");
        s->hdlc[ch].mode = p.getUChar(k, s->hdlc[ch].mode);
        key(k, sizeof(k), ch, "port");
        s->hdlc[ch].port = p.getUShort(k, s->hdlc[ch].port);
        key(k, sizeof(k), ch, "host");
        if (p.isKey(k))
            p.getString(k, s->hdlc[ch].host, sizeof(s->hdlc[ch].host));
        key(k, sizeof(k), ch, "esc");
        s->hdlc[ch].escape_ctrl = p.getBool(k, false);
    }
    p.end();
}

bool settings_save(const loki_settings *s)
{
    Preferences p;
    unsigned ch;
    bool ok = true;
    if (!p.begin("loki", false))
        return false;
    ok = ok && p.putString("ssid", s->ssid) == strlen(s->ssid);
    ok = ok && p.putString("pass", s->pass) == strlen(s->pass);
    ok = ok && p.putString("host", s->hostname) == strlen(s->hostname);
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
    {
        char k[16];
        key(k, sizeof(k), ch, "mode");
        ok = ok && p.putUChar(k, s->hdlc[ch].mode) == 1u;
        key(k, sizeof(k), ch, "port");
        ok = ok && p.putUShort(k, s->hdlc[ch].port) == 2u;
        key(k, sizeof(k), ch, "host");
        ok = ok && p.putString(k, s->hdlc[ch].host) == strlen(s->hdlc[ch].host);
        key(k, sizeof(k), ch, "esc");
        ok = ok && p.putBool(k, s->hdlc[ch].escape_ctrl) == 1u;
    }
    p.end();
    return ok;
}
