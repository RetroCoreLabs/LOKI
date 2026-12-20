/**************************************************************************
** LOKI ESP32 - SPI slave end of the companion link                       **
**                                                                        **
** docs/COMPANION-LINK.md sections 2-4: SPI2 (FSPI) slave, MOSI IO11,      **
** MISO IO13, SCLK IO12, CS IO10, mode 0, one 512-byte frame per          **
** transaction, DMA. RDY (IO8) goes high in post_setup_cb (transaction    **
** loaded) and low in post_trans_cb; the RP2350 clocks only while RDY is  **
** high. A transaction is queued when this end has something to send or  **
** owes an acknowledgement, or when REQ (IO7) is high.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_LINK_SPI_H
#define LOKI_LINK_SPI_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_esp_link.h"

#define LOKI_PIN_MOSI 11
#define LOKI_PIN_MISO 13
#define LOKI_PIN_SCLK 12
#define LOKI_PIN_CS   10
#define LOKI_PIN_REQ  7     /* RP2350 -> ESP, pulled down on LOKI */
#define LOKI_PIN_RDY  8     /* ESP -> RP2350, pulled down on LOKI */

/** @return false when the SPI slave driver could not start. */
bool link_spi_begin(void);

/** Queue a transaction when wanted, take a finished one. Never waits. */
void link_spi_poll(ndm_esp_link *l);

/** Transactions finished since start. */
uint32_t link_spi_count(void);

#endif /* LOKI_LINK_SPI_H */
