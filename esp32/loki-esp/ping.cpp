/**************************************************************************
** LOKI ESP32 - ping. See ping.h.                                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <atomic>
#include <string.h>

#include "lwip/netdb.h"
#include "ping/ping_sock.h"

#include "ping.h"

#define PING_TIMEOUT_MS   1000u
#define LOOKUP_STACK      4096u

typedef enum
{
    PING_NONE = 0,
    PING_ASKED,
    PING_LOOKUP,        /* the look-up task runs                               */
    PING_FOUND,         /* it ended with an address ...                        */
    PING_NO_NAME,       /* ... or without                                      */
    PING_RUNNING,       /* esp_ping runs                                       */
    PING_ENDED
} ping_step;

/* Written by the look-up task and by esp_ping's task; each writes its data
 * first and the step or the count after it. */
static std::atomic<int>      s_step(PING_NONE);
static std::atomic<unsigned> s_n;               /* outcomes in s_out           */

static char              s_host[NDM_NET_HOST_MAX + 1u];
static struct in_addr    s_addr;
static esp_ping_handle_t s_hdl;
static struct { bool ok; uint32_t ms; } s_out[NDM_NET_PINGS];
static unsigned          s_given;               /* of them, handed on          */

static void lookup_task(void *arg)
{
    struct addrinfo  hint;
    struct addrinfo *res = NULL;
    int              step = PING_NO_NAME;

    (void)arg;
    memset(&hint, 0, sizeof(hint));
    hint.ai_family = AF_INET;
    if (getaddrinfo(s_host, NULL, &hint, &res) == 0 && res != NULL)
    {
        s_addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
        step   = PING_FOUND;
    }
    if (res != NULL)
        freeaddrinfo(res);
    s_step.store(step);
    vTaskDelete(NULL);
}

static void outcome(bool ok, uint32_t ms)
{
    unsigned n = s_n.load();

    if (n >= NDM_NET_PINGS)
        return;
    s_out[n].ok = ok;
    s_out[n].ms = ms;
    s_n.store(n + 1u);
}

static void on_answer(esp_ping_handle_t h, void *arg)
{
    uint32_t ms = 0u;

    (void)arg;
    esp_ping_get_profile(h, ESP_PING_PROF_TIMEGAP, &ms, sizeof(ms));
    outcome(true, ms);
}

static void on_timeout(esp_ping_handle_t h, void *arg)
{
    (void)h;
    (void)arg;
    outcome(false, 0u);
}

static void on_end(esp_ping_handle_t h, void *arg)
{
    (void)h;
    (void)arg;
    s_step.store(PING_ENDED);
}

static bool session_start(void)
{
    esp_ping_config_t    cfg = ESP_PING_DEFAULT_CONFIG();
    esp_ping_callbacks_t cb;

    memset(&cb, 0, sizeof(cb));
    cb.on_ping_success = on_answer;
    cb.on_ping_timeout = on_timeout;
    cb.on_ping_end     = on_end;
    cfg.count          = NDM_NET_PINGS;
    cfg.timeout_ms     = PING_TIMEOUT_MS;
    IP_SET_TYPE_VAL(cfg.target_addr, IPADDR_TYPE_V4);
    ip_2_ip4(&cfg.target_addr)->addr = s_addr.s_addr;
    if (esp_ping_new_session(&cfg, &cb, &s_hdl) != ESP_OK)
        return false;
    s_step.store(PING_RUNNING);                 /* before it can end */
    if (esp_ping_start(s_hdl) == ESP_OK)
        return true;
    esp_ping_delete_session(s_hdl);
    return false;
}

bool ping_start(const char *host)
{
    if (s_step.load() != PING_NONE || host[0] == '\0' || strlen(host) > NDM_NET_HOST_MAX)
        return false;
    strcpy(s_host, host);
    s_n.store(0u);
    s_given = 0u;
    s_step.store(PING_ASKED);
    return true;
}

static void finish(ndm_net_srv *srv, uint8_t status)
{
    s_step.store(PING_NONE);
    ndm_net_srv_end(srv, status, 0u);
}

void ping_poll(ndm_net_srv *srv, bool wifi_up)
{
    int     step = s_step.load();               /* before the count: at the end all are in */
    uint8_t ip[4];

    switch (step)
    {
    case PING_ASKED:
        if (!wifi_up)
        {
            finish(srv, NDM_NET_NOT_JOINED);
            break;
        }
        s_step.store(PING_LOOKUP);
        if (xTaskCreate(lookup_task, "ping-name", LOOKUP_STACK, NULL, 1, NULL) != pdPASS)
            finish(srv, NDM_NET_FAILED);
        break;
    case PING_NO_NAME:
        finish(srv, NDM_NET_NO_HOST);
        break;
    case PING_FOUND:
        if (!session_start())
            finish(srv, NDM_NET_FAILED);
        break;
    case PING_RUNNING:
    case PING_ENDED:
        memcpy(ip, &s_addr.s_addr, 4u);         /* network order: first byte first */
        for (; s_given < s_n.load(); s_given++)
            ndm_net_srv_pong(srv, ip, s_out[s_given].ok, s_out[s_given].ms);
        if (step == PING_ENDED)
        {
            /* One that could not even be sent (Wi-Fi gone) has no outcome. */
            for (; s_given < NDM_NET_PINGS; s_given++)
                ndm_net_srv_pong(srv, ip, false, 0u);
            esp_ping_delete_session(s_hdl);
            finish(srv, NDM_NET_OK);
        }
        break;
    default:
        break;
    }
}
