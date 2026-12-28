/**************************************************************************
** LOKI ESP32 - joining the Wi-Fi network and staying joined              **
**                                                                        **
** Joins the stored network and tries again every 20 s while it is away.  **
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

/* A WPA2 join can take 5..8 s, and starting again in the middle tears it
 * down (HDLCGW, bench 2026-11-08): long on purpose. */
#define WIFI_RETRY_MS 20000u
#define WIFI_TRY_MS   15000u     /* how long a new network gets to join */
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
