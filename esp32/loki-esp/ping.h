/**************************************************************************
** LOKI ESP32 - ping, asked for on LOKI's console                         **
**                                                                        **
** Looks the name up, sends NDM_NET_PINGS echo requests one second apart  **
** (ESP-IDF's esp_ping) and hands each outcome to ndm_net_ctl.c. IPv4.    **
**                                                                        **
** The look-up blocks, so it runs in a task of its own; esp_ping has its  **
** own task too. ping_poll(), in Arduino's loop task, collects from both  **
** and is the only one that touches the link.                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_PING_H
#define LOKI_PING_H

#include <stdbool.h>

#include "ndm_net_ctl.h"

/** Start one. @return false when the last one still runs or `host` is too long. */
bool ping_start(const char *host);

/** Call often; reports to `srv` and ends the request there. */
void ping_poll(ndm_net_srv *srv, bool wifi_up);

#endif /* LOKI_PING_H */
