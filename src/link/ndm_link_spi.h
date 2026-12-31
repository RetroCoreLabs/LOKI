/**************************************************************************
** COMPANION LINK - RP2350 SPI0 master (ESP32-S3 on J4/J5)              **
**                                                                        **
** The hardware end of docs/COMPANION-LINK.md on the RP2350: SPI0 as      **
** master, CS as a plain GPIO, REQ out (GPIO0), RDY in (GPIO1, rising-     **
** edge interrupt), ESP reset (GPIO2). One core-0 FreeRTOS task clocks a  **
** 512-byte frame each time the ESP raises RDY; the frame, message and    **
** retransmission rules are the portable core in ndm_link_proto.c.        **
**                                                                        **
** Build option NDM_ENABLE_LINK (default OFF).                            **
** STATUS: STUB. Compiles; the protocol core is host-tested; nothing here **
** has run on hardware, and there is no ESP32 firmware yet. Frames move  **
** by DMA (two channels, completion interrupt on DMA_IRQ_1).              **
**                                                                        **
** Runs on CORE 0 ONLY. Never call from core 1 (bus loop).                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_LINK_SPI_H
#define NDM_LINK_SPI_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"
#include "ndm_fw_update.h"
#include "ndm_net_ctl.h"
#include "ndm_espcfg.h"
#if NDM_ENABLE_BUSSIM && NDM_ENABLE_FAT
#include "ndm_link_hdlc.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Start values (docs/COMPANION-LINK.md sec 2). Raise the clock after measuring. */
#define NDM_LINK_SPI_HZ          10000000u  /* 10 MHz, SPI mode 0, MSB first          */
#define NDM_LINK_CS_SETUP_US            2u  /* CS low before the first clock          */
#define NDM_LINK_CS_HOLD_US             2u  /* after the last clock, before CS high    */
#define NDM_LINK_RDY_LOW_TIMEOUT_US  2000u  /* RDY must drop after each frame         */
#define NDM_LINK_KEEPALIVE_MS        1000u  /* PING after this long with nothing sent */
#define NDM_LINK_ESP_RESET_MS          20u  /* ESP_RESET_n low time                   */

typedef struct
{
    ndm_link_stats proto;         /* frames: see ndm_link_proto.h                   */
    uint32_t hs_timeouts;         /* RDY did not drop after a frame                 */
    uint32_t dma_timeouts;        /* a frame's DMA did not finish in time           */
    uint32_t tx_dropped;          /* ndm_link_send() found no room                  */
    uint32_t esp_resets;
    uint32_t spi_hz;              /* the clock the PL022 really runs at             */
    bool     up;                  /* HELLO with our major version received          */
    uint8_t  peer_minor;
    char     peer_build[40];      /* the ESP's build string from its HELLO          */
} ndm_link_status;

/** Receives every message the link does not handle itself (HELLO, PING,
 *  PONG, ERROR and CLOCK_SET are handled here). Called in the link task;
 *  must not block. msg->data is valid only during the call. */
typedef void (*ndm_link_rx_handler)(const ndm_link_msg *msg);

/** Set up the pins and SPI0 and start the link task (core 0). Call once,
 *  before vTaskStartScheduler(). Leaves the ESP running (does not reset it). */
void ndm_link_start(void);

/** Install the handler for media / terminal / other messages (NULL = none:
 *  requests with a TAG are then answered with ERROR "unknown type"). */
void ndm_link_set_rx_handler(ndm_link_rx_handler fn);

/** Queue one message for the ESP. Never blocks (safe from a master-clear
 *  listener). @return false if there is no room now: try again later. */
bool ndm_link_send(uint8_t type, uint8_t tag, const void *data, uint16_t len);

/** True once the ESP's HELLO has arrived (and no new ESP session since). */
bool ndm_link_up(void);

/** Reset the ESP: ESP_RESET_n low for NDM_LINK_ESP_RESET_MS, then released.
 *  Task context only (it sleeps). Never called automatically in v1. */
void ndm_link_esp_reset(void);

/** Snapshot of the counters (for a future `link` console command). */
void ndm_link_get_status(ndm_link_status *out);

/** New firmware for the ESP (ndm_fw_update.h), from one task (the console):
 *  begin, then poll with _get(); whenever ndm_fw_tx_needs() says so, _supply()
 *  the bytes and leave them unchanged until the next request or the end. */
bool ndm_link_fw_begin(uint32_t size, uint32_t crc);
bool ndm_link_fw_supply(uint32_t offset, const uint8_t *data, uint32_t len);
void ndm_link_fw_cancel(void);
void ndm_link_fw_get(ndm_fw_tx *out);

/** The ESP's Wi-Fi (ndm_net_ctl.h), from one task (the console): start one
 *  request, then poll with _get() until it has ENDED, or _cancel() it. */
bool ndm_link_net_state(void);
bool ndm_link_net_scan(void);
bool ndm_link_net_join(const char *ssid, const char *pass);
bool ndm_link_net_forget(void);
bool ndm_link_net_ping(const char *host);
bool ndm_link_net_fetch(const char *url, const char *file);
void ndm_link_net_stop(void);      /* the fetch; it still ends with an answer */
void ndm_link_net_cancel(void);
void ndm_link_net_get(ndm_net_cli *out);

/** The ESP's other settings (ndm_espcfg.h), from one task (the console): start
 *  one command, then poll with _get() until it has ENDED, or _cancel() it. */
bool ndm_link_cfg_run(unsigned n, const char *const *words);
void ndm_link_cfg_cancel(void);
void ndm_link_cfg_get(ndm_espcfg_cli *out);

#if NDM_ENABLE_BUSSIM && NDM_ENABLE_FAT
/** One HDLC channel's state and counters. */
void ndm_link_hdlc_get(uint8_t ch, ndm_link_hdlc_ch *out);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NDM_LINK_SPI_H */
