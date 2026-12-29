/**************************************************************************
** ND MASTER CLEAR (BMCL~) - what LOKI does when the bus says "clear"    **
**                                                                        **
** BMCL~ (C connector Cb20, active low, received on GPIO35 = BMCL_IN,     **
** 1 = asserted) is ND's master clear: the CPU raises it at power-up,     **
** from the panel's MCL button and from software (IOC bit 5 on the        **
** ND-120). Every card returns to its power-on state. ND's own 3207 does  **
** it with a one-shot (74LS123) that clears the card logic; nothing on    **
** the card restarts.                                                     **
**                                                                        **
** LOKI does the same, in firmware, and does NOT reboot the RP2350: the   **
** USB console stays up (status can be read while the ND is cleared) and  **
** the ESP32 link stays up so its clients can be told. What is cleared:   **
**                                                                        **
**   1. the bus backend (nd_bus_pio / nd_bus_gpio): everything of ours    **
**      off the bus at once - BD drivers, BAPR~/BDRY~/BINPUT~/BDAP~/BREQ~, **
**      interrupt mask 0, both daisy chains open (pass through) - its      **
**      state machines back to idle, a DMA word in flight dropped. While   **
**      BMCL~ stays asserted nothing is driven and nothing is started.     **
**   2. the devices: every device's vt->reset() - the NDDeviceCore        **
**      "master clear, power-on state" - with the PIO engine in its        **
**      interrupt. A command that was running is called off: its DMA       **
**      moves no more words, and a disc access core 0 is doing runs to     **
**      its end and starts nothing more. The character queues are emptied  **
**      by the disc task (nd_devices_after_clear). nd_mcl_abort_dma and    **
**      _storage below are not used for it any more.                       **
**   3. an event to core 0: printed on the console and handed to every    **
**      listener (the ESP32 link: MSG_BUS_MASTER_CLEAR, so its clients     **
**      can drop or re-sync their sessions).                               **
**                                                                        **
** The queue helpers below touch the NDDeviceCore queues' private fields  **
** (_head, _next, _queued, _inflight): the library has no "abort all"     **
** call and LOKI does not modify the library. They are kept here, small  **
** and host-tested (test/host/test_master_clear.c), until NDDeviceCore     **
** offers nd_dma_engine_abort_all() and friends; then use those.         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_MASTER_CLEAR_H
#define ND_MASTER_CLEAR_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_dma.h"
#include "nd_storage.h"
#include "nd_char.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- dropping queued work (core 1, inside the master clear) ------------ *
 * Each request that was queued is left done = true, error = true and NOT
 * queued, so its owner may submit it again; its completion callback is NOT
 * called. The queue is re-initialised on the same backend. */

/** Drop every DMA request. The bus backend must already have dropped the
 *  word it had in flight (its own master clear does that). */
void nd_mcl_abort_dma(nd_dma_engine *e);

/** Drop every storage request.
 *  @return true if the head request had been STARTED at the backend: the
 *  backend still works on it (on the RP2350: core 0 with FatFs, into or out
 *  of the device's buffer). The caller must then tell the backend to forget
 *  it (nd_core1_bridge_storage_abandon) and must not let anything write
 *  that buffer until the backend has let go (nd_core1_bridge_storage_settled). */
bool nd_mcl_abort_storage(nd_storage_queue *q);

/** Drop every character request. A request in flight at the backend is
 *  polled to its end first (LOKI's char backends finish on the first poll),
 *  so the backend's one-at-a-time gate is free again; its result is
 *  thrown away (a received byte in flight is lost, as on the real line). */
void nd_mcl_abort_char(nd_char_queue *q);

/* ---- the event, core 1 -> core 0 ---------------------------------------- */

/** A master clear happened (core 1, once per clear). */
void nd_mcl_post(void);

/** Master clears since boot. Any core. */
uint32_t nd_mcl_count(void);

/** Called on core 0, once per master clear, with the running count. A
 *  listener must not block. Up to ND_MCL_MAX_LISTENERS. */
typedef void (*nd_mcl_listener)(uint32_t count);
#define ND_MCL_MAX_LISTENERS 4

/** @return false if the table is full. */
bool nd_mcl_listen(nd_mcl_listener fn);

/** Core 0: report the master clears posted since the last call - one
 *  console line and every listener, once per clear. Call it from a core-0
 *  service task. */
void nd_mcl_service(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_MASTER_CLEAR_H */
