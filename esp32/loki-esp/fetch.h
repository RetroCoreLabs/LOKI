/**************************************************************************
** LOKI ESP32 - fetch a file from the web onto LOKI's SD card             **
**                                                                        **
** Asked for by LOKI (NET_FETCH, ndm_net_ctl.h); the S3 never fetches     **
** anything by itself. https:// only, also after a redirect (GitHub sends **
** every release file on to another server), and the server's certificate **
** is checked against ESP-IDF's list of authorities.                      **
**                                                                        **
** The connection blocks, so it lives in a task of its own, only while a  **
** fetch runs. It puts the bytes in a stream buffer; fetch_poll(), in     **
** Arduino's loop, moves them to the SD card over the link. So a slow     **
** server holds up nothing, and a busy card holds the server back.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_FETCH_H
#define LOKI_FETCH_H

#include <stdint.h>

#include "ndm_net_ctl.h"

/** @return NDM_NET_OK: started, or why not. */
uint8_t fetch_start(const char *url, const char *file);
void    fetch_stop(void);

/** Call often; reports to `srv` and ends the request there. */
void    fetch_poll(ndm_net_srv *srv);

#endif /* LOKI_FETCH_H */
