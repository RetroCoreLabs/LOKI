/**************************************************************************
** LOKI ESP32 - sockets: telnet terminal sessions and HDLC TCP routes     **
**                                                                        **
** Moves bytes between WiFi sockets and the portable parts:               **
**   - telnet port 23 -> ndm_term_server (login, menu, ports);            **
**   - per HDLC channel, as set: listen on a port (one peer at a time) or **
**     dial a host and port, -> ndm_hdlc_route.                           **
** Every socket is read only as far as the part takes the bytes; what it  **
** does not take yet stays in a small buffer here, and the socket is not  **
** read again until that is gone, so TCP holds the far end back.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_NET_H
#define LOKI_NET_H

#include <stdint.h>

#include "settings.h"
#include "ndm_term_server.h"
#include "ndm_hdlc_route.h"

/** Start Wi-Fi and the listeners. */
void net_begin(const loki_settings *s, ndm_term_server *ts, ndm_hdlc_route *routes);

/** Service every socket once. Never waits long (a dial-out waits at most
 *  NET_DIAL_TIMEOUT_MS, once every NET_DIAL_EVERY_MS while its peer is away). */
void net_poll(uint32_t now_ms);

/** For the console. */
void net_status(char *buf, unsigned cap);

#define NET_DIAL_TIMEOUT_MS 300u
#define NET_DIAL_EVERY_MS   10000u

#endif /* LOKI_NET_H */
