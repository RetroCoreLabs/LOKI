/**************************************************************************
** ND-100 CONTROLLER CARD - GPIO PIN MAP (RP2350B / Olimex BB48R)         **
**                                                                        **
** TRANSCRIBED VERBATIM from docs/design/CONTROLLER-DESIGN.md "Complete   **
** Pin Allocation" (the DEFINITIVE pin map, section ~line 191) + "Pin     **
** Allocation (locked in)" (~line 4344). Every number here is the doc's;  **
** if the doc and this header ever disagree, the DOC wins - fix this file.**
**                                                                        **
** STATUS: UNVALIDATED ON HARDWARE. No pin is wired yet (Phase E). These  **
** are the intended assignments for the PCB / Tang-20K rig, captured so    **
** the gpio bus backend (nd_bus_gpio.c) can be written against real       **
** constants instead of magic numbers. Do NOT treat as bring-up-proven.   **
**                                                                        **
** THE LOAD-BEARING INVARIANT: GPIO12-23 is ONE contiguous 12-bit block - **
** GPIO12-19 = DBUS (8-bit shared latch bus), GPIO20-23 = the 4 trigger   **
** sniffs (BAPR/BIOXE/BDAP/BDRY). A single `IN PINS, 12` reads data+       **
** triggers atomically (~7 ns @150 MHz). Never split this block across the **
** GPIO31->32 LOW/HIGH bank boundary.                                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUS_PINS_H
#define ND_BUS_PINS_H

/* ---- PIO read group: 12 contiguous pins, GPIO12..23 -------------------- */
#define NDB_PIN_DBUS_BASE     12u   /* GPIO12..19 = DBUS 0..7 (shared latch bus) */
#define NDB_PIN_DBUS_COUNT     8u
#define NDB_PIN_TRIG_BASE     20u   /* GPIO20..23 = trigger sniffs (see below)   */
#define NDB_PIN_TRIG_COUNT     4u
#define NDB_PIN_READ_BASE     12u   /* base of the atomic IN PINS,12 window      */
#define NDB_PIN_READ_COUNT    12u

/* Trigger sniffs (buffered by 74LVC14; active-low on the bus). Bit positions
 * are RELATIVE to the 12-bit read window (bits 8..11). */
#define NDB_PIN_BAPR_IN       20u   /* window bit 8  - address strobe            */
#define NDB_PIN_BIOXE_IN      21u   /* window bit 9  - IOX execute (data phase)  */
#define NDB_PIN_BDAP_IN       22u   /* window bit 10 - data present (mem cycle)  */
#define NDB_PIN_BDRY_IN       23u   /* window bit 11 - data ready                */
#define NDB_TRIGBIT_BAPR       8u
#define NDB_TRIGBIT_BIOXE      9u
#define NDB_TRIGBIT_BDAP      10u
#define NDB_TRIGBIT_BDRY      11u

/* ---- Input-latch read-enables (3x 74LVC574, /OE active-low) ------------ */
#define NDB_PIN_OE_IN_0       26u   /* BD 0-7  input latch  */
#define NDB_PIN_OE_IN_1       27u   /* BD 8-15 input latch  */
#define NDB_PIN_OE_IN_2       28u   /* BD 16-23 input latch */

/* ---- Output-latch latch-enables (3x 74LVC574) + master drive OE -------- */
#define NDB_PIN_LE_OUT_0      29u   /* BD 0-7  output latch */
#define NDB_PIN_LE_OUT_1      30u   /* BD 8-15 output latch */
#define NDB_PIN_LE_OUT_2      31u   /* BD 16-23 output latch */
#define NDB_PIN_BD_OE_BUS     32u   /* master OE for the 74LVT245 output drivers */

/* ---- Non-time-critical input sniffs (read via gpio_get, not PIO) ------- */
#define NDB_PIN_BMEM_IN       33u
#define NDB_PIN_BINACK_IN     34u
#define NDB_PIN_BMCL_IN       35u
#define NDB_PIN_BINPUT_IN     36u
#define NDB_PIN_INGRANT_IN    37u
#define NDB_PIN_INIDENT_IN    38u

/* ===================================================================== *
 * WIRED-OR BUS LINES - open-drain discipline (DO NOT VIOLATE)           *
 *                                                                       *
 * BAPR, BDRY, BINPUT, BDAP, BREQ, BMCL, BERROR and BINT10-13 are        *
 * WIRED-OR on the ND-100 backplane: the card both DRIVES them (in some   *
 * cycles) and RECEIVES them (in others) - e.g. BDRY is card-driven in a  *
 * slave read but received FROM memory during the card's own DMA; BAPR is *
 * CPU-driven in a slave cycle but card-driven as DMA master. They MUST   *
 * be driven OPEN-DRAIN: pull LOW to assert, RELEASE otherwise (never     *
 * actively drive HIGH), or two masters collide and contend the bus.      *
 *                                                                       *
 * On THIS board that is guaranteed two ways, and a future real-pins      *
 * DMA-master backend MUST keep BOTH:                                    *
 *   1. the 74LVC07 open-drain buffers below (GPIO HIGH -> output floats),*
 *   2. nd_bus_arbiter releasing the control lines whenever we are not    *
 *      the bus owner (nd_bus_gpio.c poll gates them on ctrl_drive_enable).*
 * See docs/design/BUS-SCENARIOS.md sec 1 (signal legend / wired-OR).     *
 * ===================================================================== */

/* ---- Interrupt drives (open-drain via 74LVC07, drive LOW to assert) ---- *
 * DESIGN OPTION (adopted by the Tang rig, docs/design/PIO-BUS-ARBITER.md sec 2a
 * + nd120_tang20k_rig.*): instead of 4 dedicated BINT pins, LATCH the interrupt
 * mask - write the 4-bit mask onto DBUS and pulse a 4th latch-enable LE_INT
 * (repurposes GPIO39), so the interrupt/config latch drives BINT10..13 and
 * GPIO40/2/3 are freed. That saves 3 header pins on a pin-tight board. It is a
 * firmware change (nd_bus_gpio.c would drive interrupts via the latch, not these
 * GPIO) - NOT yet done here; the defines below are the current DIRECT-drive path. */
#define NDB_PIN_BINT10        39u
#define NDB_PIN_BINT11        40u
#define NDB_PIN_BINT12         2u   /* also I2C1_SDA on BB48R (2.2k pull-up ok)  */
#define NDB_PIN_BINT13         3u   /* also I2C1_SCL on BB48R                    */
/* #define NDB_PIN_LE_INT     39u      the latched-interrupt option (see above)  */

/* ---- Bus control outputs (open-drain via 74LVC07) --------------------- */
#define NDB_PIN_BAPR_OUT      41u   /* drive BAPR during DMA address phase       */
#define NDB_PIN_BDRY_OUT      42u   /* drive BDRY when we respond                */
#define NDB_PIN_BINPUT_OUT    43u   /* IOX-read response / DMA write             */
#define NDB_PIN_BDAP_OUT      44u   /* drive BDAP during DMA cycles              */
#define NDB_PIN_BREQ_OUT      45u   /* request DMA (bus master)                  */

/* ---- Daisy-chain pass-through control (74LVC125 /OE, active-low) ------- *
 * Default LOW = pass-through ENABLED (hardware forwards INGRANT/INIDENT in a
 * few ns). Drive HIGH to BREAK the chain and capture the cycle ourselves.
 * NOTE (E9/A2): these are the fail-safe pull-DOWN pins - use 4.7k, not 10k. */
#define NDB_PIN_OE_DAISY_GRANT 46u
#define NDB_PIN_OE_DAISY_IDENT 47u

/* ---- Convenience masks -------------------------------------------------- */
#define NDB_DBUS_MASK   (0xFFu << NDB_PIN_DBUS_BASE)   /* GPIO12..19 as a gpio mask */

#endif /* ND_BUS_PINS_H */
