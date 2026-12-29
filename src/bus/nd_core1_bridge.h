/**************************************************************************
** CORE-1 <-> CORE-0 BRIDGE - the two seams the bus loop cannot cross     **
**                                                                        **
** Phase D of docs/TESTING.md (was VIRTUAL-BUS-HARNESS.md): the bus loop **
** runs on                                                               **
** core 1 (now an SMP FreeRTOS task pinned there - see nd_busloop.c), which  **
** must NEVER call FatFs/SD (ndm_media_read/write) or printf/newlib. Those   **
** two are bridged to core 0 over the lock-free nd_spsc ring (__dmb         **
** barriers, NOT a pico queue_t spinlock and NOT a FreeRTOS queue per        **
** FreeRTOSConfig.h - core 1 must not enter the kernel on the hot path):     **
**                                                                        **
**   STORAGE  core 1 nd_storage_dev.start()  -> request ring   -> core 0    **
**            core 0 does ndm_media_read/write into the device's SRAM       **
**            block buffer -> the controller's reply mailbox -> core 1     **
**            nd_storage_dev.poll()                                         **
**            (ndm_media_present/size/readonly are SRAM-only - no SD I/O -   **
**            so .info() stays synchronous on core 1.)                      **
**   CHAR OUT core 1 hands a printed byte to core 0, which printf's it.     **
**                                                                        **
** nd_core1_bridge_service() runs on CORE 0 and drains both queues.        **
**                                                                        **
** Since 2026-12-29 the "core 1" side of both is the disc task              **
** (nd_busloop.c), which runs on core 0: the rings now lie between two      **
** tasks. The disc task must not wait for the SD card either, so the        **
** request and reply are the same as before.                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_CORE1_BRIDGE_H
#define ND_CORE1_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Create the cross-core queues. Call on core 0 BEFORE launching core 1. */
void nd_core1_bridge_init(void);

/** How each core tells the other: wake_core0 after core 1 has put a storage
 *  request in, ring_core1 after core 0 has answered one. Either may be NULL. */
void nd_core1_bridge_signals(void (*wake_core0)(void), void (*ring_core1)(void));

#if NDM_ENABLE_FAT
#include "nd_storage.h"   /* nd_storage_dev */
/** The storage backend the device registry hands to nd_storage_queue_init.
 *  Its start/poll marshal to core 0; info() reads ndm_media synchronously. */
/* Storage backend for ONE media slot (= one controller instance). `ctrl` is
 * an ndm_ctrl (uint8_t to avoid pulling ndm_media.h into this header):
 * NDM_CTRL_FLOPPY, _SMD, _SMD_TW1, ... NULL past the table. Each slot has its
 * own request slot and reply mailbox, so one op in flight per controller and
 * a busy controller never stops another from starting; core 0 works the one
 * SD card one op at a time, in arrival order. */
const nd_storage_dev *nd_core1_bridge_storage_dev(uint8_t ctrl);

/** CORE 1, master clear (nd_master_clear.h): the storage queues dropped their
 *  requests, but the ops core 0 may be working on cannot be called back -
 *  they read or write device block buffers. Abandon them: each reply is
 *  taken and thrown away when it comes, and until then that controller
 *  starts no new op. */
void nd_core1_bridge_storage_abandon(void);

/** CORE 1: true when no abandoned op is left, i.e. core 0 has let go of
 *  every device buffer. Until then the device layer must not let anything
 *  (DMA) write those buffers. Also takes the abandoned op's reply. */
bool nd_core1_bridge_storage_settled(void);
#endif

/** CORE 1: hand a printed byte to core 0 for display. Non-blocking (drops on
 *  a full queue). dev_type/unit tag the source (ndm_dev_class). */
void nd_core1_bridge_char_out(uint8_t dev_type, uint8_t unit, uint8_t byte);

/** CORE 0: service both bridges - do the SD I/O + reply, and printf queued
 *  characters. Call frequently from a core-0 task. */
void nd_core1_bridge_service(void);

/** iolog: when enabled, nd_core1_bridge_service() emits one NDM_MSG_IO_OP debug
 *  event per resolved disk block op (controller, unit, R/W, LBA, word count) as
 *  it drains each storage request on core 0 - the single funnel every
 *  controller's SD I/O passes through. Off by default; the `iolog` console
 *  command toggles it. No-op / always-off when DEBUG or FAT is compiled out. */
void nd_core1_bridge_iolog_enable(bool on);
bool nd_core1_bridge_iolog_enabled(void);

/** Monotonic count of storage block ops the bridge has completed (all
 *  controllers, independent of iolog). The always-on "disk activity" signal the
 *  LED machine polls; the caller compares successive values for CHANGE. */
uint32_t nd_core1_bridge_io_count(void);

/** An emulated disc waits for the SD card right now (core 0: others that use
 *  the card stand back). */
bool nd_core1_bridge_storage_waiting(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_CORE1_BRIDGE_H */
