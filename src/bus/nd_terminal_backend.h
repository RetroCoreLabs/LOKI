/**************************************************************************
** ND TERMINAL BACKEND - the host side of the nd_char seam for terminals **
**                                                                        **
** nd_terminal.c (the portable device core) drives the nd_char seam on     **
** CORE 1 (the core-1-pinned bus task). The actual bytes, though, live on   **
** the CONSOLE, which is USB-CDC on CORE 0. So this backend is a cross-core  **
** bridge, exactly like nd_core1_bridge but bidirectional and per-channel:  **
**                                                                        **
**   TX (ND -> host): the device PUTs a byte on core 1; we push it onto    **
**       that line's core1->core0 SPSC ring. core 0 drains it in            **
**       nd_terminal_backend_service() and, if the console is currently     **
**       'connect'ed to that line, prints the byte. A line a network        **
**       session owns (the companion link) is NOT drained here: the link    **
**       pulls its bytes (tx_get) as far as the ESP's credit reaches. When  **
**       the ring is full the PUT stays in flight, so the ND sees its        **
**       transmitter busy and waits - output is held, never dropped.        **
**   RX (host -> ND): while connected, the console pushes each typed byte   **
**       onto that channel's core0->core1 SPSC ring (one ring PER channel,  **
**       so rx_ready() is a simple per-channel non-empty test). The device  **
**       GETs it on core 1, which raises its level-12 receiver interrupt.   **
**                                                                        **
** Since 2026-12-29 the bytes are moved by the disc task on core 0          **
** (nd_devices_tick_step), so both ends of these rings are on core 0; only  **
** the terminal's registers are read and written on core 1.                 **
**                                                                        **
** MULTIPLE TERMINALS: each line has its OWN nd_char_queue (nd_devices.c), **
** all on this one backend, and the backend tracks one request in flight   **
** PER LINE. So a line whose output is held back never blocks the other   **
** lines. Each line has its own nd_char_dev (nd_terminal_backend_dev(n)), **
** whose context is the line number that indexes the rings.               **
**                                                                          **
** MEMORY: two fixed rings per line (ND_TERM_TX_DEPTH + ND_TERM_RX_DEPTH    **
** bytes), static, sized at build time; nothing is allocated. Bulk          **
** buffering for a slow network client is the ESP32's job (it has PSRAM).   **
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
#define NDM_TERM_LINES 8
#endif

/** Init the rings + state. Call on CORE 0 BEFORE core 1 is launched. */
void nd_terminal_backend_init(void);

/** The nd_char_dev of one line (0..NDM_TERM_LINES-1), NULL past the end.
 *  Hand it to that line's nd_char_queue_init(). Its start/poll/busy/rx_ready
 *  run on core 1 (in nd_char_queue_tick). The line comes from the device,
 *  not from the request's channel field. */
const nd_char_dev *nd_terminal_backend_dev(uint8_t line);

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

/* ---- core-0 side, for the companion link (src/link) ---------------------- */

/* Ring depths, bytes per line (powers of two - nd_spsc requires it). */
#ifndef ND_TERM_TX_DEPTH
#define ND_TERM_TX_DEPTH  32
#endif
#ifndef ND_TERM_RX_DEPTH
#define ND_TERM_RX_DEPTH  32
#endif

/** CORE 0: a network session takes (true) or lets go of (false) line
 *  `channel`. While taken, service() leaves the line's output for
 *  nd_terminal_backend_tx_get(). If the console was connected to that line
 *  it is detached and told so. */
void nd_terminal_backend_set_link(uint8_t channel, bool owned);

/** CORE 0: copy up to `max` bytes the line has transmitted. @return count. */
uint16_t nd_terminal_backend_tx_get(uint8_t channel, uint8_t *buf, uint16_t max);

/** CORE 0: bytes waiting in the line's receive ring (not yet read by the ND). */
uint16_t nd_terminal_backend_rx_level(uint8_t channel);

/** Called on CORE 0 when the console connects (`connect n`: next = n-1) or
 *  detaches (next = -1); prev is the line it had, or -1. The companion link
 *  uses it to give a line to the console and take it back. */
typedef void (*nd_terminal_console_hook)(int prev, int next);
void nd_terminal_backend_set_console_hook(nd_terminal_console_hook fn);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ND_TERMINAL_BACKEND_H */
