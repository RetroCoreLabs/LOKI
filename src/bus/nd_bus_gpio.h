/**************************************************************************
** ND BUS GPIO BACKEND - the real-pins side of nd_bus_transport (Phase E) **
**                                                                        **
** Implements the SAME sample()/drive() seam as nd_bus_virtual, but over   **
** the physical ND-100 bus via the RP2350 GPIO + the 74LVC574 latch /      **
** 74LVT245 driver front-end (see docs/design/CONTROLLER-DESIGN.md and     **
** nd_bus_pins.h). Nothing ABOVE the seam (nd_devices dispatch, the device  **
** cores) changes - only which transport the bus loop is handed.           **
**                                                                        **
** ============================ STATUS ================================== **
** SCAFFOLD, UNVALIDATED ON HARDWARE. No ND-bus pin is wired yet. This is  **
** the BIT-BANGED first implementation the doc calls out as the pre-PIO    **
** step ("Why PIO Can Replace Hardware Latches" is the OPTIMISATION; this   **
** proves SEQUENCING first, on a slow-clocked exerciser / Tang-20K rig).   **
** Mechanical parts (GPIO init, 3-chunk BD read/write, BINT/daisy/OE       **
** control) are transcribed from the doc's Read/Write Sequences and are    **
** believed correct; the IDENT-capture and DMA-master timing are left as   **
** explicit TODOs because they depend on daisy-chain timing that MUST be   **
** validated on real silicon (never assume - see project rules).           **
** ===================================================================== **
**                                                                        **
** Gated by the CMake option NDM_ENABLE_BUSGPIO (default OFF): the default **
** firmware build does not include this file, so it cannot affect the      **
** working virtual-harness build until deliberately enabled for bring-up.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUS_GPIO_H
#define ND_BUS_GPIO_H

#include "nd_bus_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Configure every ND-bus GPIO to its SAFE power-on state (all bus drivers
 *  off, interrupts released, daisy chain passing through, latches inactive)
 *  and prepare the backend. Call once before the bus loop starts. Safe to call
 *  even with nothing wired - it only sets local GPIO. */
void nd_bus_gpio_init(void);

/** The transport vtable (sample/drive) for the bus loop to run over real pins. */
const nd_bus_transport *nd_bus_gpio_get(void);

/* ---- interrupt lines (called from the bus loop when int state changes) ---- *
 * Open-drain via 74LVC07: assert = drive the GPIO LOW (device pulls the bus
 * line low); release = drive HIGH (74LVC07 output floats, bus pull-up wins). */
void nd_bus_gpio_set_int(uint16_t level, bool assert);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_GPIO_H */
