/**************************************************************************
** LOKI ESP32 - the Wi-Fi network. See wifi_join.h.                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <WiFi.h>
#include <string.h>

#include "wifi_join.h"
#include "ping.h"
#include "fetch.h"

typedef enum
{
    TRY_NONE = 0,
    TRY_ASKED,          /* not looked at yet                                   */
    TRY_LEAVING,        /* until the radio has left the network it was on      */
    TRY_JOINING
} try_step;

typedef enum { SCAN_NONE = 0, SCAN_ASKED, SCAN_RUNNING } scan_step;

static loki_settings   *s_set;
static ndm_net_srv      s_srv;
static volatile uint8_t s_reason;       /* wifi_err_reason_t of the last disconnect */
static bool             s_begun;        /* a join has been started                  */
static ndm_wifi_retry   s_retry;
static const ndm_esp_link *s_link;

static try_step         s_try;
static bool             s_try_link;     /* asked for over the link, not here        */
static char             s_try_ssid[NDM_NET_SSID_MAX + 1u];
static char             s_try_pass[NDM_NET_PASS_MAX + 1u];
static uint32_t         s_try_until;

static scan_step        s_scan;
static uint32_t         s_scan_until;
static uint32_t         s_scan_next;

/* Driver's event task: only notes the reason. */
static void on_disconnect(arduino_event_id_t event, arduino_event_info_t info)
{
    (void)event;
    uint8_t why = info.wifi_sta_disconnected.reason;

    /* Our own WiFi.disconnect() reports "leaving": not why the join failed. */
    if (why != WIFI_REASON_ASSOC_LEAVE && why != WIFI_REASON_STA_LEAVING)
        s_reason = why;
}

static void join(const char *ssid, const char *pass)
{
    WiFi.begin(ssid, (pass[0] != '\0') ? pass : NULL);
    s_begun = true;
}

static bool up(void) { return s_begun && WiFi.status() == WL_CONNECTED; }

/* ---- what LOKI may ask for (ndm_net_ctl.h) ------------------------------- */

static void op_state(void *ctx, ndm_net_state *o)
{
    (void)ctx;
    strcpy(o->ssid, (s_try != TRY_NONE) ? s_try_ssid : s_set->ssid);
    if (o->ssid[0] == '\0')
        return;                                 /* NDM_NET_ST_OFF */
    o->state  = NDM_NET_ST_JOINING;
    o->reason = s_reason;
    if (s_try == TRY_NONE && up())
    {
        IPAddress ip = WiFi.localIP();

        o->state  = NDM_NET_ST_UP;
        o->reason = 0u;
        o->rssi   = (int8_t)WiFi.RSSI();
        for (int i = 0; i < 4; i++)
            o->ip[i] = ip[i];
    }
}

static bool op_scan(void *ctx)
{
    (void)ctx;
    if (s_try != TRY_NONE)
        return false;
    s_scan       = SCAN_ASKED;
    s_scan_until = millis() + WIFI_SCAN_MS;
    s_scan_next  = millis();
    return true;
}

static bool try_start(const char *ssid, const char *pass, bool from_link)
{
    if (s_try != TRY_NONE || s_scan != SCAN_NONE || ssid[0] == '\0' ||
        strlen(ssid) >= sizeof(s_try_ssid) || strlen(pass) >= sizeof(s_try_pass))
        return false;
    strcpy(s_try_ssid, ssid);
    strcpy(s_try_pass, pass);
    s_try_link = from_link;
    s_try      = TRY_ASKED;
    return true;
}

static bool op_join(void *ctx, const char *ssid, const char *pass)
{
    (void)ctx;
    return try_start(ssid, pass, true);
}

static bool op_forget(void *ctx)
{
    (void)ctx;
    if (s_try != TRY_NONE)
        return false;
    memset(s_set->ssid, 0, sizeof(s_set->ssid));
    memset(s_set->pass, 0, sizeof(s_set->pass));
    WiFi.disconnect(false, false);
    s_begun  = false;
    s_reason = 0u;
    return settings_save(s_set);
}

static bool op_ping(void *ctx, const char *host)
{
    (void)ctx;
    return ping_start(host);
}

static uint8_t op_fetch(void *ctx, const char *url, const char *file)
{
    (void)ctx;
    return (s_try == TRY_NONE && up()) ? fetch_start(url, file) : (uint8_t)NDM_NET_NOT_JOINED;
}

static void op_stop(void *ctx)
{
    (void)ctx;
    fetch_stop();
}

static const ndm_net_ops OPS = { op_state, op_scan, op_join, op_ping, op_forget, op_fetch, op_stop };

/* ---- a new network ------------------------------------------------------- */

static void try_end(uint8_t status, uint8_t reason)
{
    if (s_try_link)
        ndm_net_srv_end(&s_srv, status, reason);
    else if (status == NDM_NET_OK)
        Serial.println("\r\nWIFI: joined and stored");
    else if (status == NDM_NET_NOT_JOINED)
        Serial.printf("\r\nWIFI: not joined (reason %u); nothing was stored\r\n", reason);
    else
        Serial.println("\r\nWIFI: joined, but NVS did not take it");
    memset(s_try_pass, 0, sizeof(s_try_pass));
    s_try = TRY_NONE;
}

static void try_poll(uint32_t now)
{
    switch (s_try)
    {
    case TRY_ASKED:
        if (s_begun)
            WiFi.disconnect(false, false);
        s_begun     = false;
        s_try_until = now + WIFI_TRY_MS;
        ndm_wr_trying(&s_retry, now);
        s_try       = TRY_LEAVING;
        break;
    case TRY_LEAVING:
        /* "Joined" must mean the NEW network. */
        if (WiFi.status() == WL_CONNECTED && (int32_t)(now - s_try_until) < 0)
            break;
        s_reason = 0u;
        join(s_try_ssid, s_try_pass);
        s_try = TRY_JOINING;
        break;
    case TRY_JOINING:
        if (WiFi.status() == WL_CONNECTED)
        {
            strcpy(s_set->ssid, s_try_ssid);
            strcpy(s_set->pass, s_try_pass);
            ndm_wr_tried(&s_retry, now, true, true);
            try_end(settings_save(s_set) ? NDM_NET_OK : NDM_NET_FAILED, 0u);
        }
        else if ((int32_t)(now - s_try_until) >= 0)
        {
            uint8_t why = s_reason;              /* before leaving sets another */

            WiFi.disconnect(false, false);
            s_begun = false;                     /* the stored one is joined again */
            ndm_wr_tried(&s_retry, now, false, s_set->ssid[0] != '\0');
            try_end(NDM_NET_NOT_JOINED, why);
        }
        break;
    default:
        break;
    }
}

/* ---- the list of networks ------------------------------------------------ */

static void scan_end(uint8_t status)
{
    WiFi.scanDelete();
    s_scan = SCAN_NONE;
    ndm_net_srv_end(&s_srv, status, 0u);
}

static void scan_poll(uint32_t now)
{
    int n, i;

    if (s_scan == SCAN_ASKED && (int32_t)(now - s_scan_next) >= 0)
    {
        WiFi.scanDelete();                       /* or an old list comes back */
        if (WiFi.scanNetworks(true) != WIFI_SCAN_FAILED)
        {
            s_scan = SCAN_RUNNING;
        }
        else
        {
            /* The driver does not scan while it is joining: stop that; the
             * stored network is joined again when the scan is over. */
            if (!up())
            {
                WiFi.disconnect(false, false);
                s_begun = false;
            }
            s_scan_next = now + 250u;
        }
    }
    else if (s_scan == SCAN_RUNNING)
    {
        n = WiFi.scanComplete();
        if (n >= 0)
        {
            for (i = 0; i < n; i++)
                ndm_net_srv_found(&s_srv, WiFi.SSID(i).c_str(), WiFi.RSSI(i),
                                  WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
            scan_end(NDM_NET_OK);
            return;
        }
        if (n == WIFI_SCAN_FAILED)
        {
            scan_end(NDM_NET_FAILED);
            return;
        }
    }
    if ((int32_t)(now - s_scan_until) >= 0)
        scan_end(NDM_NET_FAILED);
}

/* ---- the light on the board ---------------------------------------------- */

/* Green, not bright. Written only when it changes: the write waits until the
 * light has it (some tens of microseconds). */
static void light_poll(uint32_t now)
{
    static int8_t shown = -1;
    int8_t        on    = ndm_wr_light(&s_retry, now, s_link->up) ? 1 : 0;

    if (on == shown)
        return;
    shown = on;
    rgbLedWrite(RGB_BUILTIN, 0, on ? 24 : 0, 0);
}

/* ---- public -------------------------------------------------------------- */

void wifi_begin(loki_settings *s, ndm_esp_link *l)
{
    s_set  = s;
    s_link = l;
    ndm_net_srv_init(&s_srv, &OPS, NULL);
    ndm_el_set_net(l, &s_srv);
    WiFi.persistent(false);                      /* settings.cpp keeps the network */
    WiFi.setHostname(s->hostname);
    WiFi.onEvent(on_disconnect, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(false);                /* wifi_poll() does it */
}

void wifi_poll(uint32_t now_ms)
{
    ping_poll(&s_srv, s_try == TRY_NONE && up());
    fetch_poll(&s_srv);
    light_poll(now_ms);
    if (s_try != TRY_NONE)
    {
        try_poll(now_ms);
        return;
    }
    if (s_scan != SCAN_NONE)
    {
        scan_poll(now_ms);
        return;
    }
    switch (ndm_wr_poll(&s_retry, now_ms, s_set->ssid[0] != '\0', up()))
    {
    case NDM_WR_START:
        join(s_set->ssid, s_set->pass);
        break;
    case NDM_WR_GIVE_UP:
        WiFi.disconnect(false, false);
        s_begun = false;
        break;
    default:
        break;
    }
}

bool wifi_try(const char *ssid, const char *pass) { return try_start(ssid, pass, false); }

void wifi_status(char *buf, unsigned cap)
{
    ndm_net_state st;

    memset(&st, 0, sizeof(st));
    op_state(NULL, &st);
    if (st.state == NDM_NET_ST_OFF)
        snprintf(buf, cap, "wifi: no network stored\r\n");
    else if (st.state == NDM_NET_ST_UP)
        snprintf(buf, cap, "wifi up  network \"%s\"  ip %u.%u.%u.%u  signal %d dBm\r\n", st.ssid,
                 st.ip[0], st.ip[1], st.ip[2], st.ip[3], st.rssi);
    else
        snprintf(buf, cap, "wifi joining \"%s\"  last reason %u\r\n", st.ssid, st.reason);
    {
        static const char *const LIGHT[] = { "on when LOKI and the S3 talk", "slow blink", "fast blink", "on" };
        size_t n = strlen(buf);

        snprintf(buf + n, cap - n, "light: %s\r\n", LIGHT[s_retry.state]);
    }
}
