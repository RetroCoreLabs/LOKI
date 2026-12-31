/**************************************************************************
** LOKI ESP32 - the companion's network side (WEMOS/LOLIN S3 mini)        **
**                                                                        **
** A raw transport only (docs/COMPANION-LINK.md):                         **
**   - telnet logins onto LOKI's terminal lines, and onto LOKI's own      **
**     console for admin users;                                           **
**   - FTP to the files on LOKI's SD card, for admin users;              **
**   - each emulated HDLC controller's frames to and from TCP, RFC 1662   **
**     byte-stuffed, listening or dialling out as set per channel.        **
** No XMSG, LAPB or COSMOS here.                                          **
**                                                                        **
** One task (Arduino's loop) runs everything: the SPI link, the sockets   **
** and the USB console. The portable parts it calls are tested on the PC  **
** (LOKI test/host); this file and its .cpp neighbours only move bytes.   **
**                                                                        **
** Build: build.ps1 in this folder.                                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <esp_random.h>

#include "settings.h"
#include "users.h"
#include "link_spi.h"
#include "net.h"
#include "wifi_join.h"
#include "console.h"
#include "fw_update.h"
#include "ftp.h"
#include "sftp.h"
#include "cfg_run.h"
#include "ndm_esp_link.h"
#include "ndm_term_server.h"
#include "ndm_hdlc_route.h"
#include "libhdlc/byte_frame.h"

/* build.ps1 passes the git revision as a bare word (no quotes survive the
 * Arduino builder's command line on Windows); it is made a string here. */
#define LOKI_STR2(x) #x
#define LOKI_STR(x) LOKI_STR2(x)
#ifdef LOKI_ESP_REV
#define LOKI_ESP_BUILD "loki-esp " LOKI_STR(LOKI_ESP_REV)
#else
#define LOKI_ESP_BUILD "loki-esp dev"
#endif

static loki_settings   g_set;
static ndm_term_server g_ts;
static ndm_hdlc_route  g_routes[LOKI_HDLC_CHANNELS];
static ndm_esp_link    g_link;
static bool            g_spi_ok;
static char            g_build[40];

void setup()
{
    unsigned ch;
    uint8_t  session;

    Serial.begin(115200);
    settings_load(&g_set);
    users_begin();

    ndm_ts_init(&g_ts, users_store(), users_random());
    do
        session = (uint8_t)(esp_random() & 0xFFu);
    while (session == 0u);
    /* HELLO carries the revision and the build id: LOKI compares the id with
     * the firmware it has packed (`link update`). */
    snprintf(g_build, sizeof(g_build), "%s %s", LOKI_ESP_BUILD, fw_build_id());
    ndm_el_init(&g_link, session, g_build, &g_ts.cc);
    fw_begin(&g_link);
    for (ch = 0u; ch < LOKI_HDLC_CHANNELS; ch++)
    {
        ndm_hr_init(&g_routes[ch], (uint8_t)ch,
                    g_set.hdlc[ch].escape_ctrl ? BYTE_FRAME_ACCM_ALL_CONTROL : BYTE_FRAME_ACCM_NONE);
        if (g_set.hdlc[ch].mode != NDM_HDLC_ROUTE_OFF)
            (void)ndm_el_add_route(&g_link, &g_routes[ch]);
    }

    g_spi_ok = link_spi_begin();
    wifi_begin(&g_set, &g_link);
    net_begin(&g_set, &g_ts, g_routes);
    ftp_begin(&g_link);
    sftp_begin();
    cfg_begin(&g_set, &g_link);
    console_begin(g_spi_ok);
}

void loop()
{
    uint32_t now = millis();
    if (g_spi_ok)
        link_spi_poll(&g_link);
    wifi_poll(now);
    net_poll(now);
    ftp_poll(now);
    sftp_poll(now);
    fw_poll(&g_link, now);
    cfg_poll(&g_link);
    console_poll();
    delay(1);           /* let the idle task run; the link is polled 1000 times a second */
}
