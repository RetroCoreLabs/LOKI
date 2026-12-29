/**************************************************************************
** ND DEVICE REGISTRY - constructs the enabled NDDeviceCore cores and     **
** dispatches decoded bus cycles to them.                                 **
**                                                                        **
** This is the one place that OWNS the nd_device instances (and their      **
** backends: char queues, storage). The bus loop calls dispatch()/tick()   **
** against this; it never touches a device struct directly. Phase A         **
** registers a single line printer (TX-only, simplest), backed by a "paper" **
** char sink that logs each printed byte.                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_DEVICES_H
#define ND_DEVICES_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_bus_transport.h"
#include "nd_bus_slave.h"     /* nd_bus_slave_dev - the handshake's device seam */

#ifdef __cplusplus
extern "C" {
#endif

/** Construct + register the devices of the running configuration
 *  (ndm_config_running()). Call once at boot, after ndm_config_boot(). */
void nd_devices_init(void);

/** What of a configuration this firmware cannot build (too many of a kind,
 *  a kind with no core, memory larger than the PSRAM), as one message, or
 *  NULL when all of it can be built. */
struct ndm_config;
const char *nd_devices_can_build(const struct ndm_config *c);

/** How many of each kind there is room for, as one line of text (`config help`). */
const char *nd_devices_room(void);

/** Thumbwheel of terminal line `line` (lines are given out in configuration
 *  order), or -1 when the line is not in use. */
int nd_devices_term_tw(uint8_t line);

/** First IOX address terminal line `line` answers, as its core decodes it;
 *  0 when the line is not in use. */
uint16_t nd_devices_term_iox(uint8_t line);

/** The HDLC controller of a channel (0 = the first one configured), to look at,
 *  or NULL. */
const struct nd_hdlc *nd_devices_hdlc(uint8_t ch);

/**
 * The memory card instance (NDM_ENABLE_MEMCARD), or NULL when the card is not
 * built. Used by the `memcard` console command and, later, the bus side.
 */
struct nd_memcard;
struct nd_memcard *nd_devices_memcard(void);

/** How often LOKI's own ND memory was read or written since the start, by the
 *  ND-100 or by LOKI's controllers. Always 0 without a `memory` line in the
 *  running configuration. There is no wire on the board that says the ND-100 is
 *  running; that this number goes up is the nearest thing to it. */
uint32_t nd_devices_ram_uses(void);

/** Route one decoded cycle to the claiming device, filling the response. */
void nd_devices_dispatch(const bus_cycle *c, bus_response *r);

/** True if any registered device claims this IOX register address. Pure (no
 *  side effect) - the bus-slave handshake needs it at BAPR, before it knows
 *  whether the later read/write will actually happen. */
bool nd_devices_claims(uint32_t address);

/** The registry viewed as an nd_bus_slave_dev (claims/read/write/ident over
 *  the registered cores). This is what wires the real ND-100 bus handshake
 *  (nd_bus_slave) - or the gpio backend - onto the device layer. */
const nd_bus_slave_dev *nd_devices_bus_slave_dev(void);

/** One piece of a round: one device's tick, or one step of one byte, DMA or
 *  storage backend. The disc side (core 0): the bus is answered meanwhile.
 *  @return true when the round is complete. */
bool nd_devices_tick_step(void);

/** The disc side can go on without waiting for anybody. */
bool nd_devices_work_left(void);

/** Bus side, once per pass where no interrupt does it: take the DMA word that is
 *  done, start the next. */
void nd_devices_bus_step(void);

/** Bus side: call this when the disc side has something to do (a register was
 *  read or written, a DMA request ended). Runs on core 1, maybe in an interrupt. */
void nd_devices_set_wake(void (*wake)(void));

/** A whole round of both sides: every device one tick (and their byte/DMA
 *  backends). Non-blocking. For the tests: one thread does everything there. */
void nd_devices_tick(void);

/** Core 0 has answered a storage request: take it in the next tick_step. May be
 *  called from an interrupt. */
void nd_devices_storage_ready(void);

/** BMCL~ (master clear), see nd_master_clear.h. nd_devices_master_clear(): every
 *  device to its power-on state, waiting characters dropped; for a backend that
 *  polls, on core 1 right after it reported the clear. The PIO backend resets the
 *  devices itself, in its interrupt; the bus task then only calls
 *  nd_devices_after_clear(). The firmware keeps running. */
void nd_devices_master_clear(void);

/** What a SCSI controller has at a SCSI ID. */
typedef enum
{
    ND_SCSI_DRIVE_NONE = 0,
    ND_SCSI_DRIVE_DISC,
    ND_SCSI_DRIVE_TAPE
} nd_scsi_drive_kind;

/** The drive an image of this name is for: a tape if it ends in .TAP. */
nd_scsi_drive_kind nd_devices_scsi_kind_of(const char *image);

/** The drive at SCSI ID `id`. Drives come from the configuration at the start;
 *  an image can be changed at any time. */
nd_scsi_drive_kind nd_devices_scsi_drive(uint8_t thumbwheel, uint8_t id);

/** Another image is in a SCSI drive, or none (NULL). An image of the other kind
 *  is not used: the drive is then empty. Core 0. */
void nd_devices_scsi_image(uint8_t thumbwheel, uint8_t id, const char *image);

/** Another diskette in the floppy card at this thumbwheel, or none: the card
 *  forgets the deleted records and track formats of the old one. Core 0. */
void nd_devices_new_diskette(uint8_t thumbwheel, uint8_t unit);
void nd_devices_after_clear(void);
/** The first half alone (bus side), for the backend that polls. */
void nd_devices_reset_all(void);

/** Aggregated interrupt state: bit N set = level N asserted across all devices. */
uint16_t nd_devices_int_bits(void);

/** Sub-stage code of nd_devices_tick() (hang locator). See nd_devices.c. */
uint32_t nd_devices_tick_stage(void);

/** Corruption guard: 0 if device/DMA invariants intact, else a latched code
 *  (1000+i dev ptr, 2000+i vt ptr, 3000 dma hal, 4000 sentinel). */
uint32_t nd_devices_check_integrity(void);
/** The same for the shared parts and the one device that nd_devices_tick_step()
 *  calls next: cheap enough for every pass of the bus loop. */
uint32_t nd_devices_check_integrity_step(void);

/** Details of the first guard trip (code/expected/got/device-index). */
void nd_devices_guard_detail(uint32_t *code, uint32_t *expect, uint32_t *got, int *idx);

/** Addresses of the two words the task-#4 DWT watchpoints guard (device 0's
 * vtable pointer field, and device 0's array slot). Used by the core-1 task to
 * arm its own per-core DWT on the same targets. */
void *nd_devices_watch_vt_addr(void);
void *nd_devices_watch_dev_addr(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_DEVICES_H */
