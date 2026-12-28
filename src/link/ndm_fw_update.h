/**************************************************************************
** COMPANION LINK - new firmware for the ESP32-S3, sent by the RP2350     **
**                                                                        **
** FW_* messages (docs/COMPANION-LINK.md section 6.7), both ends:         **
**                                                                        **
**   RP2350 (ndm_fw_tx)                 ESP32 (ndm_fw_rx)                 **
**   FW_BEGIN size, crc          ->     erase / open the free app slot    **
**                               <-     FW_READ offset, length            **
**   FW_DATA offset, bytes ...   ->     write                             **
**                               <-     FW_READ ... until all is there    **
**                               <-     FW_RESULT status                  **
**                                                                        **
** The ESP asks, so a slow flash write holds the sender back by itself.   **
** The TAG numbers the update: messages of an older one are ignored.      **
** After FW_RESULT ok the ESP restarts into the new program; the sketch   **
** waits until the RP2350 has acknowledged the result                     **
** (ndm_fw_rx_restart_ready() and an empty send window).                  **
**                                                                        **
** Plain C11, no SDK, no ESP-IDF; tested on the PC (test_fw_update.c).    **
** Not locked: each end is used by one task, or under its owner's lock.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_FW_UPDATE_H
#define NDM_FW_UPDATE_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The ESP asks for one flash sector at a time. */
#define NDM_FW_CHUNK   4096u

/* FW_RESULT status, and the reason a sender ended. */
typedef enum
{
    NDM_FW_OK = 0,
    NDM_FW_BAD_SIZE,        /* empty, or larger than the free app slot           */
    NDM_FW_FLASH,           /* the ESP could not open or write its flash         */
    NDM_FW_BAD_CRC,         /* all bytes arrived, but they are not the ones sent */
    NDM_FW_BAD_IMAGE,       /* the ESP's own check refused the program           */
    NDM_FW_SEQUENCE,        /* bytes nobody asked for                            */
    NDM_FW_LINK_LOST,       /* the other end restarted                           */
    NDM_FW_CANCELLED        /* ended here                                        */
} ndm_fw_status;

/* ---- RP2350 end ----------------------------------------------------------- */
typedef enum { NDM_FW_TX_IDLE = 0, NDM_FW_TX_RUNNING, NDM_FW_TX_ENDED } ndm_fw_tx_state;

typedef struct
{
    ndm_fw_tx_state state;
    uint8_t         status;     /* ndm_fw_status, valid when ENDED               */
    uint8_t         tag;
    bool            begin_due;
    bool            abort_due;
    uint32_t        size;
    uint32_t        crc;
    uint32_t        want_off;   /* what the ESP asked for                        */
    uint32_t        want_len;   /* 0 = nothing outstanding                       */
    const uint8_t  *chunk;      /* the bytes for it; NULL = still to be supplied */
    uint32_t        sent;       /* of the chunk                                  */
} ndm_fw_tx;

void ndm_fw_tx_init(ndm_fw_tx *t);

/** Start an update. @return false if one is running or size is 0. */
bool ndm_fw_tx_begin(ndm_fw_tx *t, uint32_t size, uint32_t crc);

/** Does the ESP wait for bytes the caller has not supplied yet? */
bool ndm_fw_tx_needs(const ndm_fw_tx *t, uint32_t *offset, uint32_t *len);

/** The bytes it asked for. `data` must stay unchanged until the next
 *  ndm_fw_tx_needs() or the end. @return false if that is not what is asked. */
bool ndm_fw_tx_supply(ndm_fw_tx *t, uint32_t offset, const uint8_t *data, uint32_t len);

/** End it from this side; the ESP is told and keeps its old program. */
void ndm_fw_tx_cancel(ndm_fw_tx *t);

void ndm_fw_tx_fill(ndm_fw_tx *t, ndm_link_payload *p);
bool ndm_fw_tx_handle(ndm_fw_tx *t, const ndm_link_msg *m);
void ndm_fw_tx_peer_reset(ndm_fw_tx *t);

/* ---- ESP32 end ------------------------------------------------------------ */
typedef struct
{
    bool (*begin)(void *ctx, uint32_t size);            /* open the free slot        */
    bool (*write)(void *ctx, const uint8_t *d, uint16_t n);
    bool (*finish)(void *ctx);                          /* check it, make it the next */
    void (*abort)(void *ctx);                           /* drop what was written     */
} ndm_fw_ops;

typedef struct
{
    const ndm_fw_ops *ops;
    void             *ctx;
    uint32_t          max_size;
    bool              active;
    bool              finished_ok;  /* the new program is in place                */
    bool              read_due;
    bool              result_due;
    uint8_t           status;
    uint8_t           tag;
    uint32_t          size, crc_want, crc;
    uint32_t          next;         /* offset of the next byte expected           */
    uint32_t          asked_end;    /* end of the piece asked for                 */
} ndm_fw_rx;

void ndm_fw_rx_init(ndm_fw_rx *r, const ndm_fw_ops *ops, void *ctx, uint32_t max_size);
void ndm_fw_rx_fill(ndm_fw_rx *r, ndm_link_payload *p);
bool ndm_fw_rx_handle(ndm_fw_rx *r, const ndm_link_msg *m);
void ndm_fw_rx_peer_reset(ndm_fw_rx *r);

/** The new program is in place and the result has been handed to the link. */
bool ndm_fw_rx_restart_ready(const ndm_fw_rx *r);

#ifdef __cplusplus
}
#endif

#endif /* NDM_FW_UPDATE_H */
