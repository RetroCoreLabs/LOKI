/**************************************************************************
** LOKI ESP32 - new firmware received over the companion link             **
**                                                                        **
** The protocol is ndm_fw_update.c; this is its flash end. The new        **
** program goes into the app slot that is not running. ESP-IDF checks it  **
** (header, chip, SHA-256) before it becomes the next one to start.       **
** After the restart it is on trial: only when the RP2350's HELLO has     **
** arrived is it kept. No link within FW_TRIAL_MS, or a crash before      **
** that, and the ESP starts the old program again.                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_FW_UPDATE_H
#define LOKI_FW_UPDATE_H

#include "ndm_esp_link.h"

#define FW_TRIAL_MS 60000u

/** Offer the update service on the link. Call after ndm_el_init(). */
void fw_begin(ndm_esp_link *l);

/** Restart into a finished update; end the trial of a new program. */
void fw_poll(const ndm_esp_link *l, uint32_t now_ms);

/** First 8 hex digits of the running program's ELF SHA-256: which build. */
const char *fw_build_id(void);

/** One line for STATUS: slot, build, on trial or not. */
void fw_status(char *buf, unsigned cap);

#endif /* LOKI_FW_UPDATE_H */
