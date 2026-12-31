/**************************************************************************
** LOKI ESP32 - fetch a file from the web. See fetch.h.                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <atomic>
#include <string.h>

#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <freertos/stream_buffer.h>

#include "fetch.h"
#include "ftp.h"
#include "ndm_file.h"

#define FETCH_STACK     12288u
#define FETCH_BUFFER     8192u
#define HTTP_TIMEOUT_MS 15000
#define HTTP_HOPS           5       /* GitHub needs one                       */
/* GitHub's redirect is one header line of about a kilobyte, and the request
 * for it is as long. */
#define HTTP_LINE        4096

typedef enum { CARD_NONE = 0, CARD_OPENING, CARD_WRITING, CARD_CLOSING } card_step;

/* Shared with the task: it sets s_status, then s_over. */
static std::atomic<bool>     s_quit, s_over;
static std::atomic<uint32_t> s_total;
static uint8_t               s_status, s_reason;
static StreamBufferHandle_t  s_bytes;
static char                  s_url[NDM_NET_URL_MAX + 1u];

/* The loop's own. */
static card_step     s_card;
static ndm_file_cli *s_file;
static uint8_t       s_piece[1024];
static size_t        s_off, s_len;
static uint32_t      s_done, s_told, s_told_at;
static uint8_t       s_end, s_end_reason;

static bool is_https(const char *url) { return strncasecmp(url, "https://", 8) == 0; }

/* One request, redirects followed. @return ndm_net_status with *reason. */
static uint8_t open_url(esp_http_client_handle_t h, uint8_t *reason)
{
    static char at[2048];           /* one fetch at a time */
    int         hop, code;

    for (hop = 0; hop <= HTTP_HOPS && !s_quit.load(); hop++)
    {
        if (esp_http_client_open(h, 0) != ESP_OK)
            return NDM_NET_NO_SERVER;
        if (esp_http_client_fetch_headers(h) < 0)
            return NDM_NET_BROKEN;
        code = esp_http_client_get_status_code(h);
        if (code == 200)
            return NDM_NET_OK;
        if (code != 301 && code != 302 && code != 303 && code != 307 && code != 308)
        {
            *reason = (code >= 300 && code < 556) ? (uint8_t)(code - 300) : 0u;
            return (code == 404) ? NDM_NET_NO_FILE : NDM_NET_REFUSED;
        }
        *reason = (uint8_t)(code - 300);
        if (esp_http_client_set_redirection(h) != ESP_OK
            || esp_http_client_get_url(h, at, sizeof(at)) != ESP_OK || !is_https(at))
            return NDM_NET_REFUSED;
        (void)esp_http_client_close(h);
    }
    return s_quit.load() ? NDM_NET_CANCELLED : NDM_NET_REFUSED;
}

static uint8_t run(uint8_t *reason)
{
    static uint8_t           buf[2048];
    esp_http_client_config_t cfg;
    esp_http_client_handle_t h;
    uint8_t                  rc;
    uint32_t                 got = 0u;
    int                      n = 0;

    memset(&cfg, 0, sizeof(cfg));
    cfg.url               = s_url;
    cfg.timeout_ms        = HTTP_TIMEOUT_MS;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.user_agent        = "LOKI";
    cfg.buffer_size       = HTTP_LINE;
    cfg.buffer_size_tx    = HTTP_LINE;
    h = esp_http_client_init(&cfg);
    if (h == NULL)
        return NDM_NET_FAILED;
    rc = open_url(h, reason);
    if (rc == NDM_NET_OK)
    {
        int64_t size = esp_http_client_get_content_length(h);

        *reason = 0u;
        s_total.store((size > 0 && size < 0x7FFFFFFF) ? (uint32_t)size : 0u);
        while (!s_quit.load() && (n = esp_http_client_read(h, (char *)buf, sizeof(buf))) > 0)
        {
            size_t off = 0u;

            while (off < (size_t)n && !s_quit.load())
                off += xStreamBufferSend(s_bytes, &buf[off], (size_t)n - off, pdMS_TO_TICKS(100));
            got += (uint32_t)n;
        }
        if (s_quit.load())
            rc = NDM_NET_CANCELLED;
        else if (n < 0 || !esp_http_client_is_complete_data_received(h)
                 || (s_total.load() != 0u && got != s_total.load()))
            rc = NDM_NET_BROKEN;
    }
    (void)esp_http_client_close(h);
    (void)esp_http_client_cleanup(h);
    return rc;
}

static void fetch_task(void *arg)
{
    uint8_t reason = 0u;

    (void)arg;
    s_status = run(&reason);
    s_reason = reason;
    s_over.store(true);
    vTaskDelete(NULL);
}

uint8_t fetch_start(const char *url, const char *file)
{
    if (!is_https(url))
        return NDM_NET_BAD_DATA;
    if (s_card != CARD_NONE)
        return NDM_NET_BUSY;
    s_file = ftp_file_take();
    if (s_file == NULL)
        return NDM_NET_BUSY;                    /* somebody uses FTP */
    strcpy(s_url, url);
    s_quit.store(false);
    s_over.store(false);
    s_total.store(0u);
    s_off = s_len = 0u;
    s_done = s_told = 0u;
    s_end  = NDM_NET_OK;
    s_end_reason = 0u;
    s_bytes = xStreamBufferCreate(FETCH_BUFFER, 1u);
    if (s_bytes != NULL && ndm_file_cli_open(s_file, NDM_FILE_WRITE, 0u, file))
    {
        if (xTaskCreate(fetch_task, "fetch", FETCH_STACK, NULL, 1, NULL) == pdPASS)
        {
            s_card = CARD_OPENING;
            return NDM_NET_OK;
        }
        ndm_file_cli_close(s_file, false);
        /* the file client ends by itself; the next one waits for that */
    }
    if (s_bytes != NULL)
        vStreamBufferDelete(s_bytes);
    s_bytes = NULL;
    ftp_file_give_back();
    return NDM_NET_FAILED;
}

void fetch_stop(void) { s_quit.store(true); }

static void end_with(uint8_t status, uint8_t reason)
{
    if (s_end == NDM_NET_OK)
    {
        s_end        = status;
        s_end_reason = reason;
    }
    s_quit.store(true);
}

/* Bytes from the task to the card. @return true: the last one is over there. */
static bool move(void)
{
    for (unsigned i = 0u; i < 4u; i++)          /* the loop has more to do */
    {
        bool over = s_over.load();              /* before looking: then nothing comes after */

        if (s_off == s_len)
        {
            s_off = 0u;
            s_len = xStreamBufferReceive(s_bytes, s_piece, sizeof(s_piece), 0);
            if (s_len == 0u)
                return over;
        }
        s_off += ndm_file_cli_write(s_file, &s_piece[s_off], s_len - s_off);
        if (s_off < s_len)
            return false;                       /* no room now */
        s_done += s_len;
    }
    return false;
}

void fetch_poll(ndm_net_srv *srv)
{
    if (s_card == CARD_NONE)
        return;
    if (s_card != CARD_CLOSING)
    {
        if (s_file->state == NDM_FC_ENDED)      /* refused, full, card gone, LOKI restarted */
        {
            end_with(NDM_NET_CARD, s_file->status);
            s_card = CARD_CLOSING;
        }
        else if (s_file->state == NDM_FC_STREAM)
        {
            s_card = CARD_WRITING;
            if (s_quit.load())
            {
                end_with(NDM_NET_CANCELLED, 0u);
                ndm_file_cli_close(s_file, false);
                s_card = CARD_CLOSING;
            }
            else if (move())
            {
                if (s_status != NDM_NET_OK)
                    end_with(s_status, s_reason);
                ndm_file_cli_close(s_file, s_status == NDM_NET_OK);
                s_card = CARD_CLOSING;
            }
        }
        if (s_done != s_told && millis() - s_told_at >= 200u)
        {
            s_told    = s_done;
            s_told_at = millis();
            ndm_net_srv_progress(srv, s_done, s_total.load());
        }
        return;
    }
    if (s_file->state != NDM_FC_ENDED || !s_over.load())
        return;                                 /* the task still holds the buffer */
    if (s_end == NDM_NET_OK && s_file->status != 0u)
        end_with(NDM_NET_CARD, s_file->status);
    vStreamBufferDelete(s_bytes);
    s_bytes = NULL;
    s_card  = CARD_NONE;
    ftp_file_give_back();
    ndm_net_srv_progress(srv, s_done, s_total.load());
    ndm_net_srv_end(srv, s_end, s_end_reason);
}
