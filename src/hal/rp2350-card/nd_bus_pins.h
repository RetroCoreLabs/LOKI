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

/* ---- PIO pin windows (RP2350B) ------------------------------------------ *
 * One PIO block reaches only 32 pins, chosen by its GPIOBASE register, and
 * GPIOBASE can only be 0 or 16 (RP2350 datasheet, PIO GPIOBASE). So a PIO
 * block sees GPIO0-31 or GPIO16-47, never both ends. The pins are placed so
 * that each job fits one window:
 *   GPIOBASE = 0  (GPIO0-31): everything needed to capture and read a word -
 *     DBUS 12-19, triggers 20-23, OE_IN 26-28, LE_OUT 29-31 and LE_INT 3
 *     (U16 write = interrupt mask and the CAPTURE strobe). Address read,
 *     strobe and data read can run in ONE state machine with no hand-over.
 *   GPIOBASE = 16 (GPIO16-47): the handshake lines - triggers 20-23 again,
 *     BD_OE_BUS 32, BMEM 33, BINACK 34, BMCL 35, BINPUT_IN 36, INGRANT 37,
 *     INIDENT 38, BERROR 39, OE_INT 40, control outputs 41-45, daisy /OE 46-47.
 * GPIO16-31 (DBUS bits 4-7, the triggers, OE_IN, LE_OUT) are in both windows.
 * Only in the low window: DBUS bits 0-3 (GPIO12-15) and LE_INT. So a state
 * machine that reads or writes a whole DBUS byte must use GPIOBASE = 0, and
 * it then cannot touch GPIO32-47. This is why LE_INT and BERROR swapped pins
 * on 2026-12-01 (LE_INT 39 -> 3, BERROR 3 -> 39). */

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
#define NDB_PIN_BD_OE_BUS     32u   /* master OE for the 74LVT16245 BD drivers (U4, U5).
                                     * Pulse it: they sink 38 mA per BD line, rated 32 mA
                                     * continuous / 64 mA at <= 50 % duty. Never leave the
                                     * BD drivers enabled outside our own bus cycles.     */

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
 *   1. the open-drain N-MOSFET drivers below (GPIO HIGH -> line floats), *
 *   2. nd_bus_arbiter releasing the control lines whenever we are not    *
 *      the bus owner (nd_bus_gpio.c poll gates them on ctrl_drive_enable).*
 * LOKI rev1 only DRIVES BAPR, BDRY, BINPUT, BDAP, BREQ and BINT10-13.    *
 * BMCL and BERROR are received only (BERROR: NDB_PIN_BERROR_IN below).   *
 * See docs/design/BUS-SCENARIOS.md sec 1 (signal legend / wired-OR).     *
 * ===================================================================== */

/* ---- Interrupts: LATCHED via the 4th latch-enable LE_INT --------------- *
 * BINT10..13 are NOT driven by dedicated GPIO. nd_bus_gpio_set_int() maintains a
 * 4-bit mask (bit n = interrupt level 10+n, 1 = assert), writes it onto DBUS, and
 * pulses LE_INT to capture it into a 4th 74LVC574; that latch's outputs drive
 * BINT10..13 through the open-drain buffers (active low). This replaces 4 wires
 * with 1 strobe - saving 3 header pins on a pin-tight board (the Tang rig).
 * Formerly BINT10/11/12/13 = GPIO39/40/2/3 (direct drive). On LOKI rev1 GPIO2
 * now drives the ESP32-S3 EN/reset (ESP_RESET_n, via R30), GPIO40 is reused as
 * the latch output enable (NDB_PIN_OE_INT below) and GPIO39 reads BERROR
 * (NDB_PIN_BERROR_IN below). DBUS byte layout + rationale:
 * docs/design/PIO-BUS-ARBITER.md sec 2a.
 *
 * LE_INT is on GPIO3 (Olimex socket J2 pin 7) since 2026-12-01; it was GPIO39.
 * Reason: the PIO window, see "PIO pin windows" above.
 * Board facts for this pin:
 *  - U16 (74LVC574A) captures DBUS on the RISING edge of LE_INT.
 *  - The Olimex module has a fixed 2.2 k pull-up to 3.3 V on GPIO3 (its R17,
 *    the I2C1_SCL position; read from Olimex's PICO2-BB48 rev A board file).
 *    LOKI's own R10 (4.7 k to GND) is on the same net. While the RP2350 does
 *    NOT drive the pin (reset, boot) the net therefore sits at
 *    3.3 V x 4.7 / (4.7 + 2.2) = 2.25 V: a HIGH for U16 (VIH 2.0 V), with
 *    little margin. R10 no longer holds the line low. OPEN: remove R10 and
 *    idle LE_INT high - docs/design/BUS-GLUE-LOGIC.md "Pin swap".
 *  - Driven by the RP2350 the level is always valid (low: sinks 1.5 mA
 *    through the 2.2 k). */
#define NDB_PIN_LE_INT         3u   /* 4th latch-enable: strobe the interrupt/config mask */

/* Output enable of that 4th latch (U16 /OE, active-low) - LOKI rev1 PCB wiring.
 * Board: GPIO40 -> OE_INT_n, 10k pull-UP (R11) so the latch outputs are Hi-Z from
 * power-up until firmware enables them; the latch outputs have 10k pull-DOWNs
 * (R17-R20) that hold the gates of the BINT N-MOSFETs Q6-Q9 low, so Hi-Z = all
 * BINT10..13 released (a latch output HIGH turns its MOSFET on = BINT asserted).
 * Bring-up order: flush mask 0 via LE_INT, THEN drive this pin LOW. Drive HIGH
 * again to release all four BINT lines at once.
 * Documented in docs/design/CONTROLLER-DESIGN.md (DESIGN UPDATE banner, 2026-11-28). */
#define NDB_PIN_OE_INT        40u   /* /OE of the interrupt latch (active-low)       */

/* Bit layout of that 4th latch (U16) - one byte written over DBUS with LE_INT.
 * Bits 0-3 are the BINT mask above. Bit 5 was added on LOKI rev1 (2026-11-30,
 * docs/design/BUS-GLUE-LOGIC.md); bits 4, 6 and 7 are not connected.
 * Every write must carry the whole byte: keep one shadow copy and change bits
 * in it, never write a bare mask.
 *
 * LOKI never drives BMEM~. The CPU's bus control unit asserts it when it grants
 * a DMA request (ND-06.016.01 sec V.4, Fig V.4.1/V.4.2); LOKI only reads it
 * (NDB_PIN_BMEM_IN). Its falling edge is the "freeze": LOKI may take INGRANT~
 * only if its BREQ~ was already asserted when BMEM~ fell, otherwise it must pass
 * the grant on to OUTGRANT~.
 *
 * CAPTURE (bit 5): the input latches U1-U3 are clocked by
 *       LATCH_CLK = BAPR_IN XOR CAPTURE        (U19, 74LVC1G86; pull-down R46)
 *   With CAPTURE = 0 this is plain BAPR_IN: the ADDRESS is captured in hardware
 *   on the BAPR~ falling edge. That is the only time-critical capture on the bus
 *   (the CPU holds the address ~25 ns; the path U10 + U19 needs <= 11.4 ns).
 *   To read the DATA word, pulse CAPTURE 0 -> 1 -> 0 during the data phase: the
 *   rising edge of the pulse re-clocks the SAME latches with whatever is on BD
 *   now. (BAPR~ is never active in the data phase, so the pulse's leading edge
 *   is the clock edge. The gate is an XOR, so a pulse would still give exactly
 *   one clock edge - on its trailing edge - if BAPR~ ever were low.)
 *   Rules:
 *   - Read the address out of the latches BEFORE pulsing: the pulse overwrites
 *     it. If the data is not wanted (not our address, IOX read, IDENT), do not
 *     pulse: the address then stays in the latches.
 *   - Pulse only while the data is held: IOX write = after BIOXE~ falls and
 *     before LOKI asserts BDRY~; DMA read (LOKI is master) = after memory's
 *     BDRY~ falls and before LOKI releases BDAP~.
 *   - Leave CAPTURE at 0. Left at 1 it inverts the clock, and the address would
 *     be captured when BAPR~ is released instead of when it falls. */
#define NDB_INTLATCH_BINT_MASK   0x0Fu  /* bits 0-3: BINT10..13, 1 = assert       */
#define NDB_INTLATCH_CAPTURE     0x20u  /* bit 5: pulse to re-clock U1-U3         */

/* ---- BERROR (bus error / bus timeout), input only (LOKI rev1) ------------ *
 * Bus BERROR~ (C connector Cb21, active low, wired-OR, terminated like the
 * other control lines) -> 74LVC14 U11 (pin 11 -> 10) -> GPIO39 (Olimex socket
 * J3 pin 46). So the pin is ACTIVE HIGH like the other *_IN signals:
 * 1 = bus error. LOKI never drives it. It was on GPIO3 until 2026-12-01 and
 * swapped places with LE_INT, so that BERROR sits in the same PIO window
 * (GPIO16-47) as BDRY and the other handshake lines.
 * (The debug LED4/R37 and the J9 holes that used GPIO3 were removed
 * 2026-11-30; the heartbeat is the Olimex user LED on GPIO25.)
 *
 * What drives it: the CPU on BUS TIMEOUT (ND-120 3202D chip 3A, a 74F241
 * enabled by TOUT, pulls BERROR~ low and - from that net, one gate later -
 * BDRY~ low, so the stuck cycle ends as if answered). The CPU's own BDRY~
 * comes back through a 50 ns delay line and clears TOUT, so BERROR~ is a
 * PULSE of about 50 ns that falls BEFORE BDRY~ (inferred from the nd-120
 * Verilog; the manuals give no duration). Possibly also a memory card on a
 * fatal memory error (ND-06.016.01 p215; no drawing found). Timeout length:
 * 8 us (ND-06.016.01), 10-15 us (ND-06.015.02, ND-06.026); design for 8 us.
 *
 * Firmware rules:
 *  - DMA master: success = BDRY with NO BERROR seen during that cycle. Never
 *    SAMPLE BERROR: the pulse is far shorter than a poll. Take it from a
 *    latch (ND's 3207 has a flip-flop for it). Two latches exist:
 *      * the pad's edge detector: the rising-edge bit of GPIO39 in the raw
 *        interrupt register IO_BANK0 INTR stays set until written to 1. No
 *        interrupt needs to be enabled. nd_bus_gpio.c clears it when a
 *        grant that is ours comes in and reads it during the cycle;
 *      * the PIO bus engine has its own, armed by the grant itself:
 *        ndb_berr in src/bus/nd_bus_engine.pio.
 *    On BERROR the read data are invalid / the write did not happen, and
 *    the CPU has taken the grant back (its own BDRY pulse came with the
 *    BERROR): abort AT ONCE, release the bus, report it in the emulated
 *    controller's status word, no blind retry. A PIO block with GPIOBASE = 16 sees BERROR (39) together
 *    with BDRY (23): IN PINS, 20 from GPIO20 covers GPIO20..39 in one sample.
 *  - IOX slave: BERROR during a cycle addressed to us = we answered too
 *    slowly (must be well inside 8 us): counted, see nd_bus_gpio_get_stats().
 *  - The pin must be made an input with gpio_init(): an RP2350 pad that was
 *    never initialised has its input switched off and reads 0 for ever.
 * GPIO39 has no pull resistor on the module or on LOKI; U11 always drives it.
 * See docs/design/BUS-DRIVE-REVIEW.md. */
#define NDB_PIN_BERROR_IN    39u    /* 1 = BERROR~ asserted on the bus (bus timeout)  */

/* ---- Bus control outputs ------------------------------------------------- *
 * GPIO -> 74LVC14 (U12, inverting) -> gate of an N-MOSFET (Q1-Q5, DMG1012T,
 * open drain onto the bus, ~0.5 ohm). Polarity is unchanged from the old
 * 74LVC07 path: GPIO LOW = line asserted (pulled low), GPIO HIGH / 10k
 * pull-up during boot = released. The MOSFETs release in ~40 ns (typical),
 * slower than the old buffer; ND gives no release-time limit. On an IOX
 * read, have BD valid >= 40 ns before asserting BDRY (ND-120 PAL note). */
#define NDB_PIN_BAPR_OUT      41u   /* drive BAPR during DMA address phase       */
#define NDB_PIN_BDRY_OUT      42u   /* drive BDRY when we respond                */
#define NDB_PIN_BINPUT_OUT    43u   /* IOX-read response / DMA write             */
#define NDB_PIN_BDAP_OUT      44u   /* drive BDAP during DMA cycles              */
#define NDB_PIN_BREQ_OUT      45u   /* request DMA (bus master)                  */

/* ---- Daisy-chain pass-through control (74AHCT125 /OE, active-low) ------ *
 * Default LOW = pass-through ENABLED (hardware forwards INGRANT/INIDENT in a
 * few ns). Drive HIGH to BREAK the chain and capture the cycle ourselves.
 * U14 runs on the backplane +5V (5V_BUS), so the chains also pass while the
 * RP2350 is unpowered or booting; its TTL inputs accept our 3.3 V /OE.
 * NOTE (E9/A2): these are the fail-safe pull-DOWN pins - use 4.7k, not 10k. */
#define NDB_PIN_OE_DAISY_GRANT 46u
#define NDB_PIN_OE_DAISY_IDENT 47u

/* ---- Convenience masks -------------------------------------------------- */
#define NDB_DBUS_MASK   (0xFFu << NDB_PIN_DBUS_BASE)   /* GPIO12..19 as a gpio mask */

#endif /* ND_BUS_PINS_H */
