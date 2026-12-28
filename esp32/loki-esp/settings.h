/**************************************************************************
** LOKI ESP32 - settings kept in NVS across restarts                      **
**                                                                        **
** One NVS namespace, "loki". Wi-Fi network, host name, and one route per **
** HDLC channel (off, listen on a port, or dial a host and port). Route   **
** changes take effect at the next restart; a Wi-Fi network is stored by  **
** wifi_join.cpp once it has joined. Users: users.h.                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_SETTINGS_H
#define LOKI_SETTINGS_H

#include <stdint.h>
#include <stdbool.h>

#define LOKI_HDLC_CHANNELS 4u            /* one per emulated HDLC controller */
#define LOKI_HDLC_DEFAULT_PORT 1362u     /* as HDLCGW's TCP SERVER           */

typedef struct
{
    uint8_t  mode;          /* NDM_HDLC_ROUTE_OFF / _TCP_SERVER / _TCP_CLIENT */
    uint16_t port;          /* listen port, or the port to dial              */
    char     host[64];      /* host to dial                                  */
    bool     escape_ctrl;   /* also escape bytes below 20 (RFC 1662 default) */
} loki_hdlc_setting;

typedef struct
{
    char ssid[33];
    char pass[65];
    char hostname[33];
    loki_hdlc_setting hdlc[LOKI_HDLC_CHANNELS];
} loki_settings;

/** Read everything (defaults for what was never stored). */
void settings_load(loki_settings *s);

/** Store everything. @return true when NVS took it. */
bool settings_save(const loki_settings *s);

#endif /* LOKI_SETTINGS_H */
