/**************************************************************************
** HOST SHIM - hardware/gpio.h                                           **
**                                                                       **
** The real-pins bus backend (src/bus/nd_bus_gpio.c) reaches the pico-sdk **
** through EXACTLY the handful of gpio_* calls declared here (see the seam **
** spec in docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md) sec 7.1). On   **
** the host these                                                        **
** resolve to a small model of the board's 74LVC574 latch front-end       **
** (test/host/gpio_model.c) instead of silicon, so the IDENTICAL           **
** nd_bus_gpio.c compiles and runs under CTest with no #ifdef - proving    **
** the 3-chunk latch SEQUENCING (LE_OUT / OE_IN order, /BD_OE_BUS          **
** arbitration, DBUS direction flips) on a laptop.                         **
**                                                                       **
** These are NOT inline: they are real functions the model TU implements,  **
** so the same nd_bus_gpio.o links against the SDK (firmware) or the model **
** (host / a future Verilator simPico). This header is NEVER on the        **
** firmware include path - the real pico-sdk header wins there. See        **
** test/host/CMakeLists.txt (shim/ is prepended for host builds only).     **
***************************************************************************/
#ifndef NDM_HOST_SHIM_HARDWARE_GPIO_H
#define NDM_HOST_SHIM_HARDWARE_GPIO_H

#include <stdint.h>

/* Direction constants (pico-sdk: GPIO_IN 0, GPIO_OUT 1). */
#define GPIO_IN   0
#define GPIO_OUT  1

/* The complete SDK surface nd_bus_gpio.c uses - nothing more. */
void     gpio_init(unsigned pin);
void     gpio_set_dir(unsigned pin, unsigned out);   /* out: GPIO_IN/GPIO_OUT */
void     gpio_put(unsigned pin, int level);
void     gpio_put_masked(uint32_t mask, uint32_t value);
int      gpio_get(unsigned pin);
uint32_t gpio_get_all(void);

/* Edge events as the SDK numbers them (enum gpio_irq_level). The pad's edge
 * detector keeps them in IO_BANK0 INTR until acknowledged - see
 * shim/hardware/structs/io_bank0.h. No interrupt is ever enabled here. */
#define GPIO_IRQ_EDGE_FALL  0x4u
#define GPIO_IRQ_EDGE_RISE  0x8u

/* Clear latched edge events of one pin (SDK: writes the bits to INTR). */
void     gpio_acknowledge_irq(unsigned pin, uint32_t event_mask);

#endif /* NDM_HOST_SHIM_HARDWARE_GPIO_H */
