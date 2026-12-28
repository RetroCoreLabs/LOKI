/**************************************************************************
** `wifi` - the ESP32-S3's network, set from LOKI's console               **
**                                                                        **
**   wifi            state: network, address, signal                     **
**   wifi scan       list the networks in reach, numbered                 **
**   wifi join <n>   join number n of that list, or a network by name;    **
**                   asks for the password and does not show it            **
**   wifi forget     drop the stored network                              **
**                                                                        **
** The S3 stores the network, and only once it has joined. LOKI keeps no  **
** copy of the password. Console task, core 0.                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef WIFI_CMD_H
#define WIFI_CMD_H

void handle_wifi(const char *args);

/** `ping <address or name>`: the S3 pings it over the Wi-Fi. */
void handle_ping(const char *args);

#endif /* WIFI_CMD_H */
