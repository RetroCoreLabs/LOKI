/**************************************************************************
** COMPANION LINK - the RP2350's character port table (firmware glue)     **
**                                                                        **
** Fills the ndm_char_link port table (ndm_link_char.h) at start-up:      **
**                                                                        **
**   port 1..NDM_TERM_LINES  the emulated terminal lines (IOX 300, 310,   **
**                           ...), through nd_terminal_backend; only with **
**                           NDM_ENABLE_BUSSIM                            **
**   next port               LOKI CONSOLE: LOKI's own command shell. It   **
**                           is a second stdio channel beside the USB     **
**                           serial port: the shell's output goes to both **
**                           and keys from both reach it, so LOKI can be  **
**                           run with no USB cable in the Olimex board.   **
**                           USB never loses it; one ESP session at a     **
**                           time may have it.                            **
**                                                                        **
** Memory: the console port has a 512-byte output ring and a 64-byte      **
** input ring, static. The console output a network session has not      **
** taken yet when the ring is full is dropped and counted (USB is never   **
** held up by a slow network client).                                     **
**                                                                        **
** Runs on core 0 under the link's lock (ndm_link_spi.c).                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_CHAR_PORTS_H
#define NDM_CHAR_PORTS_H

#include <stdint.h>
#include "ndm_link_char.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_CON_TX_DEPTH  512u   /* console output waiting for the ESP (power of two) */
#define NDM_CON_RX_DEPTH   64u   /* keys from the ESP waiting for the shell           */

/** Register every port in `l` and the console's stdio channel. Core 0, once. */
void ndm_char_ports_init(ndm_char_link *l);

/** Port number of terminal line `channel` (0-based), or 0 if none. */
uint8_t ndm_char_ports_terminal(uint8_t channel);

/** Console output bytes dropped because the network session was behind. */
uint32_t ndm_char_ports_console_dropped(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CHAR_PORTS_H */
