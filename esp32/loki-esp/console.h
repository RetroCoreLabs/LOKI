/**************************************************************************
** LOKI ESP32 - USB serial console for setting up the ESP                 **
**                                                                        **
** STATUS, WIFI <ssid> <password>, HOSTNAME <name>,                        **
** HDLC <ch> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE,  **
** USERS, USER ADD <name> <password> [ADMIN], USER DEL <name>,            **
** USER PASSWORD <name> <password>, RESTART, HELP.                        **
** Not needed for setting up LOKI: its own console does all of it (wifi,  **
** network). This one also works when the link between the two chips does **
** not. The commands themselves: cfg_run.h.                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_CONSOLE_H
#define LOKI_CONSOLE_H

#include <stdbool.h>

void console_begin(bool spi_ok);
void console_poll(void);

#endif /* LOKI_CONSOLE_H */
