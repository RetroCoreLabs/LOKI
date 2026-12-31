/**************************************************************************
** `wifi` console command. See wifi_cmd.h.                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

#include "wifi_cmd.h"
#include "ndm_link_spi.h"
#include "ndm_net_ctl.h"

#define WAIT_SHORT_MS  2000u
#define WAIT_SCAN_MS  25000u     /* the S3 gives up after 20 s                  */
#define WAIT_JOIN_MS  35000u     /* leaving 15 s + joining 15 s at the most     */
#define WAIT_PING_MS  40000u     /* a slow name server, then the pings          */
#define FETCH_STALL_MS 60000u   /* no byte for this long: give up             */
#define KEY_WAIT_MS  120000u     /* nobody types the password: give up          */

/* The answer, and the last scan's list for `wifi join <n>`. Static: too
 * large for the console's stack. */
static ndm_net_cli   s_ans;
static ndm_net_found s_list[NDM_NET_FOUND_MAX];
static unsigned      s_n_list;

/* Wait for the request just started. @return true when the S3 has answered
 * (s_ans.status may still say no). */
static bool wait_answer(bool started, uint32_t ms)
{
    TickType_t t0 = xTaskGetTickCount();

    if (!ndm_link_up())
    {
        ndm_link_net_cancel();
        printf("wifi: no link to the S3 (see: advanced on, link)\r\n");
        return false;
    }
    if (!started)
    {
        printf("wifi: another wifi command is still running\r\n");
        return false;
    }
    for (;;)
    {
        ndm_link_net_get(&s_ans);
        if (s_ans.state == NDM_NET_CLI_ENDED)
            return true;
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(ms))
        {
            ndm_link_net_cancel();
            printf("wifi: the S3 did not answer. If its program is older than this one: link update\r\n");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

/* ESP-IDF's wifi_err_reason_t, the ones people meet. */
static const char *reason_text(uint8_t r)
{
    switch (r)
    {
    case 2:
    case 15:
    case 202:
    case 204: return "wrong password, most often";
    case 201: return "no network with that name in reach; the S3 has 2.4 GHz only";
    case 210:
    case 211: return "the network uses a kind of security the S3 does not accept";
    case 0:   return "no answer in time";
    default:  return "see the ESP-IDF Wi-Fi reason codes";
    }
}

static const char *status_text(uint8_t s)
{
    switch (s)
    {
    case NDM_NET_BAD_DATA:  return "the S3 did not accept the name or password";
    case NDM_NET_BUSY:      return "the S3 is still busy with a scan, a join, a ping or a file; try again soon";
    case NDM_NET_FAILED:    return "the S3's radio or its settings store failed";
    case NDM_NET_LINK_LOST: return "the S3 restarted meanwhile";
    case NDM_NET_NO_HOST:   return "no address found for that name";
    default:                return "stopped";
    }
}

static const char *signal_text(int rssi)
{
    return (rssi >= -60) ? "strong" : (rssi >= -75) ? "good" : "weak";
}

static void show(void)
{
    const ndm_net_state *n = &s_ans.net;

    if (!wait_answer(ndm_link_net_state(), WAIT_SHORT_MS))
        return;
    if (s_ans.status != NDM_NET_OK)
        printf("wifi: %s\r\n", status_text(s_ans.status));
    else if (n->state == NDM_NET_ST_UP)
        printf("WIFI      UP   network \"%s\"   address %u.%u.%u.%u   signal %s (%d dBm)\r\n", n->ssid,
               n->ip[0], n->ip[1], n->ip[2], n->ip[3], signal_text(n->rssi), n->rssi);
    else if (n->state == NDM_NET_ST_JOINING)
    {
        if (n->reason == 0u)
            printf("WIFI      joining \"%s\"\r\n", n->ssid);
        else
            printf("WIFI      not on \"%s\", tried again every minute\r\n"
                   "          last try failed, code %u: %s\r\n", n->ssid, n->reason, reason_text(n->reason));
    }
    else
        printf("WIFI      no network set. Use: wifi scan, then wifi join <number>\r\n");
}

static void scan(void)
{
    unsigned i;

    printf("wifi: listening...\r\n");
    if (!wait_answer(ndm_link_net_scan(), WAIT_SCAN_MS))
        return;
    if (s_ans.status != NDM_NET_OK)
    {
        printf("wifi: %s\r\n", status_text(s_ans.status));
        return;
    }
    s_n_list = s_ans.n_found;
    memcpy(s_list, s_ans.found, sizeof(s_list));
    for (i = 0u; i < s_n_list; i++)
        printf(" %2u  %-32s  %-6s  %s\r\n", i + 1u, s_list[i].ssid, signal_text(s_list[i].rssi),
               s_list[i].secured ? "password" : "open");
    printf("%u networks. Join one with: wifi join <number>\r\n", s_n_list);
}

/* Read a line without showing it. @return false when cancelled or empty. */
static bool read_secret(char *buf, unsigned cap)
{
    unsigned   n    = 0u;
    TickType_t last = xTaskGetTickCount();

    for (;;)
    {
        int c = getchar_timeout_us(0);

        if (c == PICO_ERROR_TIMEOUT)
        {
            if (xTaskGetTickCount() - last > pdMS_TO_TICKS(KEY_WAIT_MS))
                break;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        last = xTaskGetTickCount();
        if (c == '\n' && n == 0u)
            continue;                            /* the rest of the command's CR LF */
        if (c == '\r' || c == '\n')
        {
            buf[n] = '\0';
            printf("\r\n");
            return n > 0u;
        }
        if (c == 0x03 || c == 0x1B)              /* Ctrl-C, ESC */
            break;
        if (c == '\b' || c == 0x7F)
        {
            if (n > 0u)
                n--;
        }
        else if (c >= 0x20 && c < 0x7F)
        {
            if (n >= cap - 1u)
            {
                printf("\r\nwifi: too long");
                break;
            }
            buf[n++] = (char)c;
        }
    }
    memset(buf, 0, cap);
    printf("\r\n");
    return false;
}

static void join(const char *who)
{
    static char ssid[NDM_NET_SSID_MAX + 1u];
    char        pass[NDM_NET_PASS_MAX + 1u] = "";
    char       *end;
    long        nr      = strtol(who, &end, 10);
    bool        secured = true;
    bool        started;

    if (who[0] == '\0' || strlen(who) > NDM_NET_SSID_MAX)
    {
        printf("usage: wifi join <number from wifi scan, or a name>\r\n");
        return;
    }
    strcpy(ssid, who);
    if (*end == '\0')
    {
        /* Only digits: always a number of the list. A network whose name is
         * a number is joined by its number in the list too. */
        if (nr < 1 || nr > (long)s_n_list)
        {
            printf("wifi: number %s is not in the list; run wifi scan first\r\n", who);
            return;
        }
        strcpy(ssid, s_list[nr - 1].ssid);
        secured = s_list[nr - 1].secured;
    }
    if (secured)
    {
        printf("Password for \"%s\" (not shown, ESC stops): ", ssid);
        fflush(stdout);
        if (!read_secret(pass, sizeof(pass)))
        {
            printf("wifi: nothing changed\r\n");
            return;
        }
    }
    printf("wifi: joining \"%s\"...\r\n", ssid);
    started = ndm_link_net_join(ssid, pass);
    memset(pass, 0, sizeof(pass));
    if (!wait_answer(started, WAIT_JOIN_MS))
        return;
    if (s_ans.status == NDM_NET_OK)
    {
        printf("wifi: joined and stored; the S3 joins it by itself from now on\r\n");
        show();
    }
    else if (s_ans.status == NDM_NET_NOT_JOINED)
        printf("wifi: NOT joined, code %u: %s.\r\n  Nothing was stored; a network stored before is kept.\r\n",
               s_ans.reason, reason_text(s_ans.reason));
    else
        printf("wifi: %s\r\n", status_text(s_ans.status));
}

static void forget(void)
{
    if (wait_answer(ndm_link_net_forget(), WAIT_SHORT_MS))
        printf("wifi: %s\r\n", (s_ans.status == NDM_NET_OK) ? "the stored network is forgotten"
                                                            : status_text(s_ans.status));
}

void handle_wifi(const char *args)
{
    if (args[0] == '\0')
        show();
    else if (strcasecmp(args, "scan") == 0)
        scan();
    else if (strcasecmp(args, "forget") == 0)
        forget();
    else if (strncasecmp(args, "join ", 5) == 0)
    {
        args += 5;
        while (*args == ' ')
            args++;
        join(args);
    }
    else
        printf("usage: wifi | wifi scan | wifi join <number or name> | wifi forget\r\n");
}

/* Prints each answer as it comes, so it waits here and not in wait_answer(). */
void handle_ping(const char *args)
{
    TickType_t t0 = xTaskGetTickCount();
    unsigned   shown = 0u, answered = 0u;

    if (args[0] == '\0' || strlen(args) > NDM_NET_HOST_MAX || strchr(args, ' ') != NULL)
    {
        printf("usage: ping <address or name>\r\n");
        return;
    }
    if (!ndm_link_up())
    {
        printf("ping: no link to the S3 (see: advanced on, link)\r\n");
        return;
    }
    if (!ndm_link_net_ping(args))
    {
        printf("ping: a wifi command is still running\r\n");
        return;
    }
    printf("ping: %s (ESC stops)\r\n", args);
    for (;;)
    {
        int c = getchar_timeout_us(0);

        if (c == 0x03 || c == 0x1B)              /* Ctrl-C, ESC */
            ndm_link_net_cancel();
        ndm_link_net_get(&s_ans);
        for (; shown < s_ans.n_pong; shown++)
        {
            const ndm_net_pong *g = &s_ans.pong[shown];

            printf("  %u  %u.%u.%u.%u  ", shown + 1u, g->ip[0], g->ip[1], g->ip[2], g->ip[3]);
            if (!g->ok)
                printf("no answer\r\n");
            else if (g->ms == 0u)
                printf("under 1 ms\r\n");
            else
                printf("%u ms\r\n", g->ms);
            answered += g->ok ? 1u : 0u;
        }
        if (s_ans.state == NDM_NET_CLI_ENDED)
            break;
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(WAIT_PING_MS))
        {
            ndm_link_net_cancel();
            printf("ping: the S3 did not answer. If its program is older than this one: link update\r\n");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_ans.status == NDM_NET_OK)
        printf("ping: %u of %u answered\r\n", answered, shown);
    else if (s_ans.status == NDM_NET_NOT_JOINED)
        printf("ping: the S3 is not on a network (see: wifi)\r\n");
    else
        printf("ping: %s\r\n", status_text(s_ans.status));
}

static const char *card_text(uint8_t e)
{
    switch (e)
    {
    case NDM_LINK_ERR_FULL:      return "the SD card is full";
    case NDM_LINK_ERR_NO_CARD:   return "no SD card";
    case NDM_LINK_ERR_NOT_FOUND: return "no such folder on the SD card";
    case NDM_LINK_ERR_IN_USE:    return "that file is in use";
    case NDM_LINK_ERR_BUSY:      return "the SD card is busy with another file for the S3; try again soon";
    default:                     return "the SD card could not be written";
    }
}

static void fetch_failed(void)
{
    switch (s_ans.status)
    {
    case NDM_NET_NOT_JOINED: printf("fetch: the S3 is not on a network (see: wifi)\r\n"); break;
    case NDM_NET_BUSY:       printf("fetch: the S3 is busy: somebody uses FTP, or another request runs\r\n"); break;
    case NDM_NET_BAD_DATA:   printf("fetch: only addresses that start with https:// work\r\n"); break;
    case NDM_NET_NO_SERVER:  printf("fetch: no connection to the server, or its certificate is not right\r\n"); break;
    case NDM_NET_NO_FILE:    printf("fetch: the server has no such file\r\n"); break;
    case NDM_NET_REFUSED:    printf("fetch: the server answered with code %u\r\n", 300u + s_ans.reason); break;
    case NDM_NET_BROKEN:     printf("fetch: the connection broke; nothing is kept\r\n"); break;
    case NDM_NET_CARD:       printf("fetch: %s\r\n", card_text(s_ans.reason)); break;
    case NDM_NET_CANCELLED:  printf("fetch: stopped; nothing is kept\r\n"); break;
    default:                 printf("fetch: %s\r\n", status_text(s_ans.status)); break;
    }
}

bool wifi_fetch(const char *url, const char *file)
{
    TickType_t moved = xTaskGetTickCount();
    uint32_t   last = 0u, shown = 0u;
    bool       stopped = false;

    if (strlen(url) > NDM_NET_URL_MAX || strlen(file) > NDM_NET_FILE_MAX)
    {
        printf("fetch: address or file name too long\r\n");
        return false;
    }
    if (!ndm_link_up())
    {
        printf("fetch: no link to the S3 (see: advanced on, link)\r\n");
        return false;
    }
    if (!ndm_link_net_fetch(url, file))
    {
        printf("fetch: a wifi command is still running\r\n");
        return false;
    }
    for (;;)
    {
        int c = getchar_timeout_us(0);

        ndm_link_net_get(&s_ans);
        if (s_ans.state == NDM_NET_CLI_ENDED)
            break;
        if (s_ans.done != last)
        {
            last  = s_ans.done;
            moved = xTaskGetTickCount();
        }
        if (last - shown >= 256u * 1024u)
        {
            shown = last;
            if (s_ans.total != 0u)
                printf("  %lu of %lu KB\r\n", (unsigned long)(last / 1024u), (unsigned long)(s_ans.total / 1024u));
            else
                printf("  %lu KB\r\n", (unsigned long)(last / 1024u));
        }
        if (!stopped && (c == 0x03 || c == 0x1B))    /* Ctrl-C, ESC */
        {
            stopped = true;
            printf("fetch: stopping...\r\n");
            ndm_link_net_stop();
        }
        if (xTaskGetTickCount() - moved > pdMS_TO_TICKS(FETCH_STALL_MS))
        {
            ndm_link_net_stop();                     /* for an S3 that still works on it */
            vTaskDelay(pdMS_TO_TICKS(200));
            ndm_link_net_cancel();
            printf("fetch: the S3 did not answer. If its program is older than this one: link update\r\n");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (s_ans.status != NDM_NET_OK)
    {
        fetch_failed();
        return false;
    }
    printf("fetch: %s, %lu bytes\r\n", file, (unsigned long)s_ans.done);
    return true;
}
