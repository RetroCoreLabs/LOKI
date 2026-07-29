/**************************************************************************
** ND TERMINAL BACKEND - the host side of the nd_char seam for terminals **
**                                                                        **
** nd_terminal.c (the portable device core) drives the nd_char seam on     **
** CORE 1 (the core-1-pinned bus task). The actual bytes, though, live on   **
** the CONSOLE, which is USB-CDC on CORE 0. So this backend is a cross-core  **
** bridge, exactly like nd_core1_bridge but bidirectional and per-channel:  **
**                                                                        **
**   TX (ND -> host): the device PUTs a byte on core 1; we push (channel,   **
**       byte) onto ONE core1->core0 SPSC ring. core 0 drains it in         **
**       nd_terminal_backend_service() and, if the console is currently     **
**       'connect'ed to that line, prints the byte.                         **
**   RX (host -> ND): while connected, the console pushes each typed byte   **
**       onto that channel's core0->core1 SPSC ring (one ring PER channel,  **
**       so rx_ready() is a simple per-channel non-empty test). The device  **
**       GETs it on core 1, which raises its level-12 receiver interrupt.   **
**                                                                        **
** MULTIPLE TERMINALS: NDM_TERM_LINES lines share ONE nd_char_queue (the    **
** seam serialises byte ops); each nd_terminal has a distinct channel       **
** (0..NDM_TERM_LINES-1) that indexes the rx rings and tags the tx ring.    **
**                                                                        **
** FUTURE ENDPOINTS: today the only endpoint is the USB-CDC console         **
** (connect/detach). The SAME backend is where a physical-UART transport or **
** the ESP32-over-SPI/WiFi transport will hang off: they replace the        **
** putchar()/rx-push at the core-0 edge, the device core and rings do NOT   **
** change. That is the whole point of routing through the seam.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_TERMINAL_BACKEND_H
#define ND_TERMINAL_BACKEND_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_char.h"   /* nd_char_dev - the seam this backend implements */

#ifdef __cplusplus
extern "C" {
#endif

/* How many terminal lines we instantiate. Console (0300) + 3 group lines
 * (0310/0320/0330) = 4. Power of two is NOT required here (it is the line
 * count, not a ring depth). */
#ifndef NDM_TERM_LINES
#define NDM_TERM_LINES 4
#endif

/** Init the rings + state. Call on CORE 0 BEFORE core 1 is launched. */
void nd_terminal_backend_init(void);

/** The nd_char_dev the terminals share. Hand this to nd_char_queue_init().
 *  Its start/poll/busy/rx_ready all run on core 1 (in nd_char_queue_tick). */
const nd_char_dev *nd_terminal_backend_dev(void);

/* ---- core-0 side (console / future UART / ESP32 transports) ------------- */

/** CORE 0: drain the TX ring; print bytes for the currently connected line.
 *  Call frequently from a core-0 task (the bus service task). */
void nd_terminal_backend_service(void);

/** CORE 0: hand one typed byte to line `channel`'s receiver. Non-blocking
 *  (drops if that line's rx ring is full). @return false if channel invalid
 *  or ring full. */
bool nd_terminal_backend_rx_push(uint8_t channel, uint8_t byte);

/** CORE 0: attach the console to line `channel` (0..NDM_TERM_LINES-1), or pass
 *  -1 to detach. While attached, service() prints that line's TX. */
void nd_terminal_backend_connect(int channel);

/** CORE 0: the currently connected line, or -1 if none. */
int nd_terminal_backend_connected(void);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ND_TERMINAL_BACKEND_H */
