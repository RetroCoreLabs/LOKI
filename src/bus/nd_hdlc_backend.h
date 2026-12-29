/**************************************************************************
** ND HDLC BACKEND - frames between the HDLC controllers and core 0       **
**                                                                        **
** The controllers (nd_hdlc, NDDeviceCore) run on core 1, the link to the **
** ESP32 on core 0. Per channel there are two rings of whole frames       **
** (address + control + information, no FCS) between them:                **
**   to the line   : core 1 fills, core 0 (ndm_link_hdlc.c) empties        **
**   from the line : core 0 fills, core 1 empties                          **
** One producer and one consumer each, no lock: nobody waits for the       **
** other core. A full ring to the line makes send() answer false; the      **
** controller then offers the same frame again on a later tick, and the    **
** ND sees its transmitter still active.                                   **
**                                                                        **
** Everything here is disc side (nd_devices.c): the bus interrupt never    **
** comes here, so a frame being copied holds up no register access.        **
**                                                                        **
** Channel n is the n-th HDLC controller in the configuration, counted     **
** from 0, and the same number as on the ESP32 (its `HDLC n` setting).     **
**                                                                        **
** Static buffers, plain C11 (host-tested, test/host/test_link_hdlc.c).    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_HDLC_BACKEND_H
#define ND_HDLC_BACKEND_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_hdlc.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Controllers this firmware has room for (Ronny: a machine has 0 to 2). The ESP32 has 4 routes
 * (LOKI_HDLC_CHANNELS in esp32/loki-esp/settings.h). */
#define NDM_HDLC_CHANNELS 2u

/* Frames each ring holds. A power of two. */
#define NDM_HDLC_FRAMES   2u

typedef struct
{
    uint32_t frames_out;        /* taken from the controller                  */
    uint32_t frames_in;         /* handed to the controller                   */
} nd_hdlc_backend_stats;

/** Empty rings, no channel in use. Before core 1 is started. */
void nd_hdlc_backend_init(void);

/** Channel `ch` has a controller (nd_devices_init). */
void nd_hdlc_backend_use(uint8_t ch);
bool nd_hdlc_backend_used(uint8_t ch);

/* ---- core 1 ---------------------------------------------------------------- */

/** nd_hdlc's send_frame; `send_ctx` is nd_hdlc_backend_ctx(channel). */
bool  nd_hdlc_backend_send(void *send_ctx, const uint8_t *frame, uint16_t len);
void *nd_hdlc_backend_ctx(uint8_t ch);

/** One piece of work for a channel: the carrier when it has changed, and one
 *  frame from the line when the controller takes one. */
void nd_hdlc_backend_tick(uint8_t ch, nd_hdlc *h);

/* ---- core 0 ---------------------------------------------------------------- */

/** The oldest frame to the line, or NULL. It stays until ..._tx_done(). */
const uint8_t *nd_hdlc_backend_tx_peek(uint8_t ch, uint16_t *len);
void           nd_hdlc_backend_tx_done(uint8_t ch);

/** Free places in the ring from the line. */
unsigned nd_hdlc_backend_rx_room(uint8_t ch);

/** The next free place (ND_HDLC_MAX_RX_FRAME bytes) to put a frame together
 *  in, or NULL; ..._rx_put() hands it over. */
uint8_t *nd_hdlc_backend_rx_slot(uint8_t ch);
void     nd_hdlc_backend_rx_put(uint8_t ch, uint16_t len, bool fcs_bad);

/** The far end is connected or not: the controller shows it as carrier. */
void nd_hdlc_backend_set_carrier(uint8_t ch, bool up);

/** Called when core 1 has left a frame or made room since the last call of
 *  ..._service(): the link has something to do. */
void nd_hdlc_backend_set_hook(void (*hook)(void));

/** From the bus service task, every ms. */
void nd_hdlc_backend_service(void);

void nd_hdlc_backend_get_stats(uint8_t ch, nd_hdlc_backend_stats *out);

#ifdef __cplusplus
}
#endif

#endif /* ND_HDLC_BACKEND_H */
