/**************************************************************************
** LOKI ESP32 - USB serial console for setting up the ESP                 **
**                                                                        **
** STATUS, WIFI <ssid> <password>, HOSTNAME <name>,                        **
** HDLC <ch> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE,  **
** USERS, USER ADD <name> <password> [ADMIN], USER DEL <name>,            **
** USER PASSWORD <name> <password>, RESTART, HELP.                        **
** Wi-Fi and HDLC changes are stored at once and used after RESTART.      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_CONSOLE_H
#define LOKI_CONSOLE_H

#include "settings.h"
#include "ndm_esp_link.h"

void console_begin(loki_settings *s, const ndm_esp_link *link, bool spi_ok);
void console_poll(void);

#endif /* LOKI_CONSOLE_H */
