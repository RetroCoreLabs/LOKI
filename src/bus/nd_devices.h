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

/** Thumbwheel of terminal line `line` (lines are given out in configuration
 *  order), or -1 when the line is not in use. */
int nd_devices_term_tw(uint8_t line);

/** First IOX address terminal line `line` answers, as its core decodes it;
 *  0 when the line is not in use. */
uint16_t nd_devices_term_iox(uint8_t line);

/**
 * The memory card instance (NDM_ENABLE_MEMCARD), or NULL when the card is not
 * built. Used by the `memcard` console command and, later, the bus side.
 */
struct nd_memcard;
struct nd_memcard *nd_devices_memcard(void);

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

/** One piece of a round: a bus write that was taken and answered but not yet
 *  carried out, else one device's tick, or one step of one byte, DMA or
 *  storage backend. The bus loop calls it once per look at the bus.
 *  @return true when the round is complete. */
bool nd_devices_tick_step(void);

/** A whole round: every device one tick (and their byte/DMA backends). Non-blocking. */
void nd_devices_tick(void);

/** BMCL~ (master clear): drop every queued DMA, storage and character request
 *  without its completion, then reset every device to its power-on state
 *  (vt->reset). Call on core 1 right after the bus backend reported the
 *  master clear (it has already released the bus and dropped its DMA word),
 *  before the next nd_devices_tick(). The firmware keeps running. See
 *  nd_master_clear.h. */
void nd_devices_master_clear(void);

/** Aggregated interrupt state: bit N set = level N asserted across all devices. */
uint16_t nd_devices_int_bits(void);

/** Sub-stage code of nd_devices_tick() (hang locator). See nd_devices.c. */
uint32_t nd_devices_tick_stage(void);

/** From here on a stage is a bus write being carried out: this plus the IOX
 *  address of the register (at most 24 bits, so it cannot run over). */
#define ND_DEV_STAGE_WRITE 0x10000000u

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
