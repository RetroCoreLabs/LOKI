/**************************************************************************
** HOST SHIM - hardware/structs/io_bank0.h                               **
**                                                                       **
** Only what nd_bus_gpio.c reads: the RAW interrupt register INTR, where  **
** the RP2350 keeps every pin's edge events (4 bits per pin, 8 pins per   **
** word: bit 2 = falling edge, bit 3 = rising edge) until they are        **
** cleared by writing a 1 - gpio_acknowledge_irq() does that. They are    **
** set whether or not an interrupt is enabled. The model (gpio_model.c)   **
** sets them when the test changes an input pin.                          **
***************************************************************************/
#ifndef NDM_HOST_SHIM_HARDWARE_STRUCTS_IO_BANK0_H
#define NDM_HOST_SHIM_HARDWARE_STRUCTS_IO_BANK0_H

#include <stdint.h>

typedef struct
{
    uint32_t intr[6];       /* 48 GPIO x 4 event bits */
} io_bank0_hw_t;

extern io_bank0_hw_t gm_io_bank0;
#define io_bank0_hw (&gm_io_bank0)

#endif /* NDM_HOST_SHIM_HARDWARE_STRUCTS_IO_BANK0_H */
