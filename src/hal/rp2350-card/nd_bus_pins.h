/**************************************************************************
** ND-100 CONTROLLER CARD - GPIO PIN MAP (RP2350B / Olimex BB48R)         **
**                                                                        **
** First transcribed from the old controller design's "Complete Pin      **
** Allocation" and "Pin Allocation Summary" (git history; the rev1       **
** map is docs/HARDWARE.md "GPIO map (rev1)"),                           **
** then kept in step with the LOKI rev1 schematic. This header is the    **
** firmware's pin authority; where an old doc disagrees, check the rev1  **
** schematic and fix whichever is wrong.                                 **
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

/* ======================================================================== *
 * POLARITY AT THE GPIO PINS - read this before touching any pin
 *
 * Every ND-100 bus line is ACTIVE LOW on the backplane: LOW = asserted,
 * HIGH = released (idle). The board has ONE inverter between the bus and each
 * control pin, in both directions, so:
 *
 *   an INPUT pin has the OPPOSITE level of its bus line,
 *   an OUTPUT pin has the SAME level as its bus line.
 *
 * INPUTS    bus line -> 74LVC14A Schmitt inverter (U10/U11) -> GPIO
 *           pin 1 = line LOW on the bus = ASSERTED
 *           pin 0 = line HIGH on the bus = released (the idle bus reads all 0)
 *           a line FALLING on the bus is a RISING edge at the pin
 *     GPIO20 BAPR_IN     GPIO21 BIOXE_IN    GPIO22 BDAP_IN     GPIO23 BDRY_IN
 *     GPIO33 BMEM_IN     GPIO34 BINACK_IN   GPIO35 BMCL_IN     GPIO36 BINPUT_IN
 *     GPIO37 INGRANT_IN  GPIO38 INIDENT_IN  GPIO39 BERROR_IN
 *           In code: trig_active(pin) in nd_bus_gpio.c; "wait 1 pin" = wait
 *           for asserted in nd_bus_engine.pio. Never write !gpio_get() for
 *           "asserted" on these pins.
 *
 * BUS CONTROL OUTPUTS   GPIO -> 74LVC14A (U12) -> N-MOSFET, open drain -> bus
 *           pin 0 = line pulled LOW = ASSERTED
 *           pin 1 = released (idle; a 10k pull-up holds it there during boot)
 *     GPIO41 BAPR_OUT    GPIO42 BDRY_OUT    GPIO43 BINPUT_OUT
 *     GPIO44 BDAP_OUT    GPIO45 BREQ_OUT
 *
 * INTERRUPT LINES BINT10-13   U16 latch bit -> N-MOSFET (Q6-Q9) -> bus
 *           latch bit 1 = line pulled LOW = ASSERTED, bit 0 = released
 *
 * DATA  BD0-23 are NOT inverted anywhere on the board (74LVC574A latches,
 *           74LVT16245B drivers). A byte on DBUS is the bus LEVEL. The bus is
 *           active low, so the ND's logic value is the COMPLEMENT: firmware
 *           inverts on the way in and on the way out (~addr, ~data).
 *
 * ENABLES AND STROBES (board-internal, nothing to do with the bus polarity)
 *     GPIO26-28 OE_IN_0..2    0 = that input latch drives DBUS     idle 1
 *     GPIO29-31 LE_OUT_0..2   RISING edge loads the output latch   idle 0
 *     GPIO32    BD_OE_BUS     0 = BD drivers ON                    idle 1
 *     GPIO3     LE_INT        RISING edge loads U16                idle 1
 *                             (pulsed LOW for one PIO cycle per byte; rests
 *                             HIGH like the module's 2.2 k pull-up)
 *     GPIO40    OE_INT        0 = U16 outputs on, 1 = all BINT released
 *     GPIO46/47 OE_DAISY_GRANT/_IDENT   0 = chain PASSES (idle), 1 = BLOCKED
 *
 * A rig that stands in for the board (the Tang) has to give the pins these
 * same levels: it drives every *_IN wire INVERTED (idle 0, 1 = asserted) and
 * reads every *_OUT wire as the bus level (0 = asserted).
 * Decided with commit 040b748 ("read control inputs through the inverters").
 * ======================================================================== */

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

/* Trigger sniffs. INVERTED by a 74LVC14A: pin 1 = line asserted (low on the
 * bus), pin 0 = released. See "POLARITY AT THE GPIO PINS" at the top. Bit
 * positions are RELATIVE to the 12-bit read window (bits 8..11); a window bit
 * of 1 therefore also means "asserted". */
#define NDB_PIN_BAPR_IN       20u   /* window bit 8  - address strobe,  1 = BAPR~ asserted  */
#define NDB_PIN_BIOXE_IN      21u   /* window bit 9  - IOX data phase,  1 = BIOXE~ asserted */
#define NDB_PIN_BDAP_IN       22u   /* window bit 10 - data present,    1 = BDAP~ asserted  */
#define NDB_PIN_BDRY_IN       23u   /* window bit 11 - data ready,      1 = BDRY~ asserted  */
#define NDB_TRIGBIT_BAPR       8u
#define NDB_TRIGBIT_BIOXE      9u
#define NDB_TRIGBIT_BDAP      10u
#define NDB_TRIGBIT_BDRY      11u

/* ---- Input-latch read-enables (3x 74LVC574, /OE active-low) ------------ *
 * Pin 0 = that latch drives DBUS, pin 1 = off (idle). Never two at 0. */
#define NDB_PIN_OE_IN_0       26u   /* BD 0-7  input latch  */
#define NDB_PIN_OE_IN_1       27u   /* BD 8-15 input latch  */
#define NDB_PIN_OE_IN_2       28u   /* BD 16-23 input latch */

/* ---- Output-latch latch-enables (3x 74LVC574) + master drive OE -------- *
 * LE_OUT: the RISING edge loads the byte on DBUS; idle 0.
 * BD_OE_BUS: pin 0 = BD drivers ON (LOKI drives BD0-23), pin 1 = off (idle). */
#define NDB_PIN_LE_OUT_0      29u   /* BD 0-7  output latch */
#define NDB_PIN_LE_OUT_1      30u   /* BD 8-15 output latch */
#define NDB_PIN_LE_OUT_2      31u   /* BD 16-23 output latch */
#define NDB_PIN_BD_OE_BUS     32u   /* master OE for the 74LVT16245 BD drivers (U4, U5).
                                     * Pulse it: they sink 38 mA per BD line, rated 32 mA
                                     * continuous / 64 mA at <= 50 % duty. Never leave the
                                     * BD drivers enabled outside our own bus cycles.     */

/* ---- The other bus inputs ------------------------------------------------ *
 * INVERTED by a 74LVC14A like the trigger sniffs: pin 1 = line asserted (low
 * on the bus), pin 0 = released. (The polled backend reads them with
 * gpio_get; the PIO bus engine waits on them directly.) */
#define NDB_PIN_BMEM_IN       33u   /* 1 = BMEM~ asserted    (a memory / DMA round runs) */
#define NDB_PIN_BINACK_IN     34u   /* 1 = BINACK~ asserted  (CPU is off BD)             */
#define NDB_PIN_BMCL_IN       35u   /* 1 = BMCL~ asserted    (master clear). Read as level *
                                     * AND as the pad's rising-edge latch (a pulse between *
                                     * two passes is kept): src/bus/nd_master_clear.h      */
#define NDB_PIN_BINPUT_IN     36u   /* 1 = BINPUT~ asserted                              */
#define NDB_PIN_INGRANT_IN    37u   /* 1 = INGRANT~ asserted (a grant is at our slot)    */
#define NDB_PIN_INIDENT_IN    38u   /* 1 = INIDENT~ asserted (a search is at our slot)   */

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
 * See docs/BUS-SCENARIOS.md sec 1 (signal legend / wired-OR).     *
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
 * docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md) sec 2a.
 *
 * LE_INT is on GPIO3 (Olimex socket J2 pin 7) since 2026-12-01; it was GPIO39.
 * Reason: the PIO window, see "PIO pin windows" above.
 * Board facts for this pin:
 *  - U16 (74LVC574A) captures DBUS on the RISING edge of LE_INT.
 *  - The Olimex module has a fixed 2.2 k pull-up to 3.3 V on GPIO3 (its R17,
 *    the I2C1_SCL position; read from Olimex's PICO2-BB48 rev A board file).
 *    LOKI has no resistor of its own on this net: R10 (4.7 k to GND) was
 *    removed 2026-12-15 because it could not outvote the pull-up (it left
 *    the pin at 2.25 V). While the RP2350 does NOT drive the pin (reset,
 *    boot) LE_INT is HIGH, 3.3 V.
 *  - The firmware therefore RESTS LE_INT HIGH too and loads U16 with a LOW
 *    pulse: the byte goes onto DBUS with the falling edge and U16 takes it
 *    on the rising edge that ends the pulse (ndb_dbus in nd_bus_engine.pio,
 *    int_latch_flush()/capture_strobe() in nd_bus_gpio.c; since 2026-12-15).
 *    A reset of the RP2350 lets the pin go to the level it already has: no
 *    edge, U16 is not clocked. /OE_INT (GPIO40, R11 pull-up) still holds
 *    U16's outputs off until the firmware has written "no interrupt".
 *    docs/BUS-INTERFACE-HW.md "Pin swap".
 *  - Driven by the RP2350 the level is always valid (low, during a pulse,
 *    it sinks 1.5 mA through the 2.2 k). */
#define NDB_PIN_LE_INT         3u   /* 4th latch-enable: strobe the interrupt/config mask */

/* Output enable of that 4th latch (U16 /OE, active-low) - LOKI rev1 PCB wiring.
 * Board: GPIO40 -> OE_INT_n, 10k pull-UP (R11) so the latch outputs are Hi-Z from
 * power-up until firmware enables them; the latch outputs have 10k pull-DOWNs
 * (R17-R20) that hold the gates of the BINT N-MOSFETs Q6-Q9 low, so Hi-Z = all
 * BINT10..13 released (a latch output HIGH turns its MOSFET on = BINT asserted).
 * Bring-up order: flush mask 0 via LE_INT, THEN drive this pin LOW. Drive HIGH
 * again to release all four BINT lines at once.
 * Documented in docs/HARDWARE.md ("Design changes", 2026-11-28). */
#define NDB_PIN_OE_INT        40u   /* /OE of the interrupt latch (active-low)       */

/* Bit layout of that 4th latch (U16) - one byte written over DBUS with LE_INT.
 * Bits 0-3 are the BINT mask above. Bit 5 was added on LOKI rev1 (2026-11-30,
 * docs/BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)); bits 4, 6 and 7 are not connected.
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
 * See docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md). */
#define NDB_PIN_BERROR_IN    39u    /* 1 = BERROR~ asserted on the bus (bus timeout)  */

/* ---- Bus control outputs ------------------------------------------------- *
 * GPIO -> 74LVC14 (U12, inverting) -> gate of an N-MOSFET (Q1-Q5, DMG1012T,
 * open drain onto the bus, ~0.5 ohm). Polarity is unchanged from the old
 * 74LVC07 buffer design: GPIO LOW = line asserted (pulled low), GPIO HIGH / 10k
 * pull-up during boot = released. The MOSFETs release in ~40 ns (typical),
 * slower than the old buffer; ND gives no release-time limit. On an IOX
 * read, have BD valid >= 40 ns before asserting BDRY (ND-120 PAL note). */
#define NDB_PIN_BAPR_OUT      41u   /* 0 = BAPR~ asserted:   DMA address phase            */
#define NDB_PIN_BDRY_OUT      42u   /* 0 = BDRY~ asserted:   we answer an IOX or an IDENT */
#define NDB_PIN_BINPUT_OUT    43u   /* 0 = BINPUT~ asserted: IOX read answer / DMA write  */
#define NDB_PIN_BDAP_OUT      44u   /* 0 = BDAP~ asserted:   DMA data phase               */
#define NDB_PIN_BREQ_OUT      45u   /* 0 = BREQ~ asserted:   we ask for the bus           */

/* ---- Daisy-chain pass-through control (74AHCT125 /OE, active-low) ------ *
 * Default LOW = pass-through ENABLED (hardware forwards INGRANT/INIDENT in a
 * few ns). Drive HIGH to BREAK the chain and capture the cycle ourselves.
 * U14 runs on the backplane +5V (5V_BUS), so the chains also pass while the
 * RP2350 is unpowered or booting; its TTL inputs accept our 3.3 V /OE.
 * NOTE (E9/A2): these are the fail-safe pull-DOWN pins - use 4.7k, not 10k. */
#define NDB_PIN_OE_DAISY_GRANT 46u  /* 0 = INGRANT~ passes to OUTGRANT~, 1 = blocked */
#define NDB_PIN_OE_DAISY_IDENT 47u  /* 0 = INIDENT~ passes to OUTIDENT~, 1 = blocked */

/* ---- Companion link: ESP32-S3 (LOLIN S3 mini on J4/J5) ----------------- *
 * NOT an ND bus signal: board-internal, 3.3 V on both ends, no inverters.
 * SPI0 with the RP2350 as master, plus two handshake lines and the ESP's
 * reset. Protocol: docs/COMPANION-LINK.md. Driver: src/link/ndm_link_spi.c
 * (build option NDM_ENABLE_LINK, default OFF).
 *
 *   GPIO  net           ESP32-S3   level meaning
 *   0     INT_BB48R     IO7        REQ: 1 = RP2350 wants a transfer (R21 4.7k to GND)
 *   1     INT_FROM_ESP  IO8        RDY: 1 = ESP has a slave transaction armed
 *                                  (through R32 470R, R22 4.7k to GND)
 *   2     ESP_RESET_n   EN         0 = ESP held in reset. Drive LOW to reset,
 *                                  RELEASE (input) to run: the Olimex 2.2k
 *                                  pull-up and the S3 mini's own EN RC take it
 *                                  high. Never drive it high. (R30 1k in series)
 *   4     SPI_MISO      IO13       SPI0 RX (through R31 470R)
 *   5     SPI_CSn       IO10       chip select, driven as a PLAIN GPIO, low for a
 *                                  whole 512-byte frame (the PL022's own CS would
 *                                  pulse between bytes in SPI mode 0)
 *   6     SPI_SCK       IO12       SPI0 SCK
 *   7     SPI_MOSI      IO11       SPI0 TX
 *
 * REQ and RDY rest LOW through the board's pull-downs while either chip is in
 * reset or booting: "nothing to do", so no transfer starts by accident. The
 * master clocks a frame ONLY while RDY is 1 (the ESP-IDF slave must have its
 * transaction queued before the first clock edge).
 * GPIO0/1 are the module's UART0 pins: stdio UART stays OFF (CMakeLists.txt). */
#define NDB_LINK_SPI_INDEX      0u  /* SPI0 (spi0 in the pico-sdk)                     */
#define NDB_PIN_LINK_REQ        0u  /* INT_BB48R    out: 1 = RP2350 wants a transfer   */
#define NDB_PIN_LINK_RDY        1u  /* INT_FROM_ESP in:  1 = ESP armed / has data      */
#define NDB_PIN_ESP_RESET_N     2u  /* ESP_RESET_n  0 = ESP in reset; release to run   */
#define NDB_PIN_LINK_MISO       4u  /* SPI_MISO     SPI0 RX                            */
#define NDB_PIN_LINK_CSN        5u  /* SPI_CSn      plain GPIO, active low             */
#define NDB_PIN_LINK_SCK        6u  /* SPI_SCK      SPI0 SCK                           */
#define NDB_PIN_LINK_MOSI       7u  /* SPI_MOSI     SPI0 TX                            */

/* ---- Convenience masks -------------------------------------------------- */
#define NDB_DBUS_MASK   (0xFFu << NDB_PIN_DBUS_BASE)   /* GPIO12..19 as a gpio mask */

#endif /* ND_BUS_PINS_H */
