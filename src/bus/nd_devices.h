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

#ifdef __cplusplus
extern "C" {
#endif

/** Construct + register the enabled device cores. Call once at boot. */
void nd_devices_init(void);

/** Route one decoded cycle to the claiming device, filling the response. */
void nd_devices_dispatch(const bus_cycle *c, bus_response *r);

/** Advance every device one tick (and their byte/DMA backends). Non-blocking. */
void nd_devices_tick(void);

/** Aggregated interrupt state: bit N set = level N asserted across all devices. */
uint16_t nd_devices_int_bits(void);

/** Sub-stage code of nd_devices_tick() (wedge locator). See nd_devices.c. */
uint32_t nd_devices_tick_stage(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_DEVICES_H */
