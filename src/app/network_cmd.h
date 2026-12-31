/**************************************************************************
** `network` console command: every setting of the ESP32-S3 that is not   **
** the Wi-Fi itself (`wifi`): its name on the network, who may log in     **
** with telnet and FTP, and where the HDLC lines go. The commands are     **
** carried out by the S3 (ndm_espcfg.h); nothing here needs its own USB  **
** port.                                                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NETWORK_CMD_H
#define NETWORK_CMD_H

void handle_network(const char *args);

#endif /* NETWORK_CMD_H */
