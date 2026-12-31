/**************************************************************************
** COMPANION LINK - the ESP32's message layer                             **
**                                                                        **
** Everything the ESP does with a 512-byte frame except clocking it:      **
**   - delivery (ndm_link_arq, go-back-N, as the RP2350);                 **
**   - HELLO at start and after every new RP2350 session; the link is up  **
**     once the RP2350's HELLO with our major version has arrived;        **
**   - PING answered with PONG (same tag and cookie);                     **
**   - CHAR_* to the terminal server's client, HDLC_* to the route of its **
**     channel; anything else counted as unknown;                         **
**   - FW_* to the firmware receiver, when there is one;                   **
**   - NET_* to the Wi-Fi settings, CFG_* to the other settings, FILE_* to **
**     the files, when there are;                                          **
**   - the next payload filled terminal bytes first, then HDLC pieces     **
**     (docs/COMPANION-LINK.md section 6);                                 **
**   - a new RP2350 session ends every terminal session and resets every **
**     route's credit. The first session seen after our own start is not **
**     a restart: until the RP2350's HELLO nothing but HELLO/PONG leaves  **
**     this end, so no request can have been lost, and none is dropped.   **
** Plain C11; the sketch calls ndm_el_prepare before each SPI transaction **
** and ndm_el_receive after it. One task.                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_ESP_LINK_H
#define NDM_ESP_LINK_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"
#include "ndm_char_client.h"
#include "ndm_hdlc_route.h"
#include "ndm_fw_update.h"
#include "ndm_net_ctl.h"
#include "ndm_espcfg.h"
#include "ndm_file.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_EL_MAX_ROUTES 4u

typedef struct
{
    ndm_link_arq      arq;
    ndm_char_client  *cc;                     /* may be NULL */
    ndm_hdlc_route   *route[NDM_EL_MAX_ROUTES];
    unsigned          n_routes;
    ndm_fw_rx        *fw;                     /* firmware updates; may be NULL      */
    ndm_net_srv      *net;                    /* Wi-Fi settings; may be NULL        */
    ndm_espcfg_srv      *cfg;                    /* the other settings; may be NULL    */
    ndm_file_cli     *file;                   /* files on the SD card; may be NULL  */

    bool              up;                     /* the RP2350's HELLO has arrived     */
    bool              paired;                 /* an RP2350 session has been seen     */
    bool              hello_due;              /* our HELLO still to go               */
    char              peer_build[40];
    const char       *our_build;

    /* small replies (PONG) waiting for the next payload */
    uint8_t           pong_tag;
    uint8_t           pong[4];
    bool              pong_due;

    uint32_t          frames_in, frames_bad, unknown_msgs, peer_resets;
} ndm_esp_link;

/** @param session  this boot's random session id, 1..255. */
void ndm_el_init(ndm_esp_link *l, uint8_t session, const char *build, ndm_char_client *cc);
bool ndm_el_add_route(ndm_esp_link *l, ndm_hdlc_route *r);

/** Accept new firmware from the RP2350 through `fw` (ndm_fw_update.h). */
void ndm_el_set_fw(ndm_esp_link *l, ndm_fw_rx *fw);

/** Let the RP2350 set the Wi-Fi through `net` (ndm_net_ctl.h). */
void ndm_el_set_net(ndm_esp_link *l, ndm_net_srv *net);

/** Let the RP2350 change the other settings through `cfg` (ndm_espcfg.h). */
void ndm_el_set_cfg(ndm_esp_link *l, ndm_espcfg_srv *cfg);

/** Every answer of `cfg` is with the RP2350: a restart loses none of them. */
bool ndm_el_cfg_told(const ndm_esp_link *l);

/** Reach the files on LOKI's SD card through `file` (ndm_file.h). */
void ndm_el_set_file(ndm_esp_link *l, ndm_file_cli *file);

/** New firmware is in place and the RP2350 has acknowledged the result:
 *  the sketch may restart now. */
bool ndm_el_fw_restart_ready(const ndm_esp_link *l);

/** Should the ESP raise RDY (it has data or owes an acknowledgement)? */
bool ndm_el_wants_exchange(ndm_esp_link *l);

/** Build the frame for the next transaction (NDM_LINK_FRAME_SIZE bytes). */
void ndm_el_prepare(ndm_esp_link *l, uint8_t *out);

/** The frame the RP2350 clocked in during that transaction. */
void ndm_el_receive(ndm_esp_link *l, const uint8_t *in);

#ifdef __cplusplus
}
#endif

#endif /* NDM_ESP_LINK_H */
