/**************************************************************************
** HOST GPIO / LATCH MODEL - the ND-bus side of the card front-end        **
**                                                                       **
** Backs the shim gpio_* calls (shim/hardware/gpio.h) with an in-memory   **
** model of the controller card's latch silicon so the UNCHANGED           **
** src/bus/nd_bus_gpio.c runs under CTest. The model is deliberately        **
** cycle-level, not timing-level: it honours WHO drives the shared 8-bit    **
** DBUS and WHEN a 74LVC574 captures/presents a byte (the things a chunk-   **
** sequencing bug would trip on), not propagation delay. See                **
** docs/design/TANG-LATCH-EMULATION.md sec 7.3-7.5.                        **
**                                                                       **
** Modelled parts (Pico face <-> ND-bus face):                            **
**   - 3x 74LVC574 INPUT latches : hold the 24-bit value the CPU drove;    **
**     /OE_IN_k gates slice k onto DBUS when the Pico reads (dir IN).       **
**   - 3x 74LVC574 OUTPUT latches: LE_OUT_k rising captures the DBUS byte   **
**     the Pico drives (dir OUT); /BD_OE_BUS enables the 74LVT245 onto BD.  **
**   - open-drain control/INT lines: HIGH = released (float), LOW = assert. **
**                                                                       **
** The TEST plays the ND-bus/CPU role: set the input latches + the sampled  **
** bus control pins, poll nd_bus_gpio, then read back what the Pico drove.  **
***************************************************************************/
#ifndef NDM_HOST_GPIO_MODEL_H
#define NDM_HOST_GPIO_MODEL_H

#include <stdint.h>

/* Reset the whole model to power-on: all pins released, latches cleared.
 * Call BEFORE nd_bus_gpio_init() (which then sets the real safe states). */
void     gm_reset(void);

/* ---- ND-bus -> Pico (the test drives these) --------------------------- */

/* Set the level an INPUT pin presents to the Pico. This is the PIN level. The
 * bus control sniffs (BAPR_IN, BIOXE_IN, BINACK_IN, INIDENT_IN, BMEM_IN,
 * INGRANT_IN, ...) sit behind a 74LVC14 inverter, so for them 1 = bus line
 * ASSERTED, 0 = released. gm_reset() leaves them all released (0). */
void     gm_set_pin(unsigned pin, int level);

/* Load the 3 input latches with the RAW 24-bit value on BD (active low, as
 * the CPU drove it). nd_bus_gpio's bd_read24() must reassemble exactly this. */
void     gm_set_input_latch(uint32_t bd_raw24);

/* ---- Pico -> ND-bus (the test observes these) ------------------------- */

/* The 24-bit value currently held in the 3 output latches (what the Pico
 * loaded via LE_OUT_0/1/2). Valid to read whether or not the drivers are on. */
uint32_t gm_output_latch(void);

/* The 4-bit interrupt mask held in the LE_INT latch (bit n = level 10+n
 * asserted) - what the Pico last wrote via DBUS + LE_INT. */
uint8_t  gm_int_latch(void);

/* Non-zero while the interrupt latch outputs are enabled, i.e. the Pico is
 * actively driving /OE_INT (GPIO40) LOW. The board pull-up keeps them off
 * otherwise. */
int      gm_int_outputs_enabled(void);

/* What actually reaches BINT10..13 (bit n = level 10+n asserted on the bus):
 * the latched mask while /OE_INT is active, 0 (all released) while it is not. */
uint8_t  gm_int_bus(void);

/* The latch contents at the FIRST moment /OE_INT went active since gm_reset(),
 * or -1 if never. Must be 0: the latch powers up with garbage (the model
 * starts it at 0x0B), so firmware has to flush a clean mask before enabling. */
int      gm_int_latch_at_first_enable(void);

/* Non-zero when /BD_OE_BUS is asserted, i.e. the 74LVT245 is driving BD. */
int      gm_bus_driven(void);

/* The level the Pico is currently driving on an output pin (1 = released/high
 * for an open-drain control/INT line, 0 = asserted/low). */
int      gm_ctrl(unsigned pin);

#endif /* NDM_HOST_GPIO_MODEL_H */
