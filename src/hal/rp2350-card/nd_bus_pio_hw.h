/**************************************************************************
** ND BUS PIO BACKEND ON THE RP2350 - loads and runs the PIO bus engine   **
**                                                                        **
** The hardware half of the PIO backend: it loads the eight programs of   **
** src/bus/nd_bus_engine.pio into PIO0, PIO1 and PIO2, configures every    **
** state machine and pin, and gives the portable driver (nd_bus_pio.c)    **
** its way to the FIFOs, flags and pins.                                   **
**                                                                        **
** Built with the CMake option NDM_BUS_PIO (default OFF).                  **
** STATUS: compiles; the state-machine configuration is the one the host   **
** test runs in simulation (test/host/test_pio_bus.c, pio_setup). NOT run  **
** on hardware. See docs/design/PIO-BUS-ENGINE.md.                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_PIO_HW_H
#define ND_BUS_PIO_HW_H

#ifdef __cplusplus
extern "C" {
#endif

/** Every ND-bus pin to its safe state, the engine loaded and running, the
 *  driver bound (nd_bus_pio_init), interrupt lines released. Call once,
 *  before the bus loop starts. After it: nd_bus_pio_poll() every pass. */
void nd_bus_pio_hw_init(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_PIO_HW_H */
