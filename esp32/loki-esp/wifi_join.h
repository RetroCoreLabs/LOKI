/**************************************************************************
** LOKI ESP32 - joining the Wi-Fi network and staying joined              **
**                                                                        **
** Joins the stored network, and again when it is lost or was not there   **
** (ndm_wifi_retry.h has the times and what the board's light shows).     **
** A new network (LOKI's `wifi join`, or WIFI on this console) is tried   **
** first and stored only once it has joined: a typing mistake never loses **
** the network that worked. The join, trial and retry rules are those of  **
** HDLCGW's wifi_station.cpp, where they were tested on real boards.      **
**                                                                        **
** Everything runs in Arduino's loop task; nothing here waits.            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_WIFI_JOIN_H
#define LOKI_WIFI_JOIN_H

#include <stdint.h>
#include <stdbool.h>

#include "settings.h"
#include "ndm_esp_link.h"
#include "ndm_wifi_retry.h"

#define WIFI_TRY_MS   NDM_WR_JOIN_MS     /* how long a new network gets to join */
#define WIFI_SCAN_MS  20000u     /* a scan that takes longer has failed */

/** Start the radio side and let LOKI set it over the link. */
void wifi_begin(loki_settings *s, ndm_esp_link *l);
void wifi_poll(uint32_t now_ms);

/** From this chip's own console. @return false while something else runs,
 *  or when a text is empty or too long. */
bool wifi_try(const char *ssid, const char *pass);

/** One line of status text. */
void wifi_status(char *buf, unsigned cap);

#endif /* LOKI_WIFI_JOIN_H */
