/**************************************************************************
** LOKI ESP32 - the settings commands                                     **
**                                                                        **
** The one place where settings are changed, for both consoles: LOKI's    **
** own (the Olimex board, `network`; words over the link, ndm_espcfg.h)  **
** and this chip's USB port (console.cpp). Every wrong value is refused   **
** with the reason; nothing is cut short in silence.                      **
**                                                                        **
**   STATUS                                                               **
**   HOSTNAME <name>                                                      **
**   HDLC <ch> OFF | LISTEN <port> | DIAL <host> <port> | ESCAPE ALL|NONE **
**   USERS, USER ADD <name> <password> [ADMIN], USER DEL <name>,          **
**   USER PASSWORD <name> <password>                                      **
**   RESTART                                                              **
**                                                                        **
** The host name and the HDLC lines are stored at once and used after a   **
** restart; users at once.                                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_CFG_RUN_H
#define LOKI_CFG_RUN_H

#include <stdbool.h>

#include "settings.h"
#include "ndm_esp_link.h"

/** Offer the commands on the link. Call after ndm_el_init(). */
void cfg_begin(loki_settings *s, ndm_esp_link *l);

/** Run what came over the link; restart once the answer to RESTART is there. */
void cfg_poll(const ndm_esp_link *l);

/** Run one command; the answer in `out`. @return done, or refused. */
bool cfg_run(unsigned n, char **words, char *out, unsigned cap);

#endif /* LOKI_CFG_RUN_H */
