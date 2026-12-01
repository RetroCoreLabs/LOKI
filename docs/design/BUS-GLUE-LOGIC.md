# LOKI rev1 — bus glue logic: what hardware does, what firmware does

**Status 2026-12-01: in the schematic (ERC clean). The PCB is not updated yet.**

Corrected 2026-12-01: a BMEM~ driver (Q10, R45) was added on 2026-11-30 and removed again. Only the
CPU's bus control unit drives BMEM~ (ND-06.016.01 sec. V.4); LOKI reads it.

Background: the ND-Schematics review of ND's 3207 controller, the ND-120 Verilog and ND-06.016.01
(forwarded 2026-11-30) listed six hardware findings. The 3207 is a hard-wired card, so it solves
all of them with logic chips. LOKI has PIO, which is hardware-timed logic, so only what firmware
physically cannot do was added to the board. The larger design that was considered first is kept at
the end, for a later revision if the test rig shows it is needed.

Signal names: `X_IN` is the bus line X~ after its 74LVC14 inverter (U10/U11), so **`X_IN` = 1 means
X~ is asserted**.

## The rule this design rests on

**Only the address is time-critical.** The CPU holds the address about 25 ns after BAPR~ falls
(ND-120 simulation; the manual says 50 ns). Nothing in firmware can react that fast, so the address
is captured in hardware.

**Everything else is a handshake that waits for LOKI**, up to the CPU's bus timeout (8 µs by the
1980 manual, 19.5–32.5 µs on the ND-120):

| Cycle | Who holds what, until when |
|---|---|
| IOX write | The CPU holds the data on BD until LOKI asserts BDRY~ |
| IOX read | The CPU waits for LOKI's BINPUT~, answers BINACK~, then waits for BDRY~ |
| DMA write (LOKI is master) | LOKI holds address, then data, until memory asserts BDRY~ |
| DMA read (LOKI is master) | Memory holds the data until LOKI releases BDAP~ |

ND-06.016.01 Fig. V.4.2 shows the DMA handshake ending BDRY~ falls → BDAP~ rises → BDRY~ rises, so
memory waits for the controller. To be confirmed on the rig or from the ND-120 Verilog: that the CPU
keeps IOX write data on BD until BDRY~ falls, and that memory keeps its read data until BDAP~ rises
(Fig. V.4.1).

BAPR~ is never active in the data phase: the bus is always an address cycle, then a data cycle.

## What was added to the board

| Part | Does |
|---|---|
| **U19** 74LVC1G86 (single XOR, SOT-353), C30, R46 | Latch clock for U1–U3 becomes `LATCH_CLK` = `BAPR_IN` XOR `CAP_STROBE` |
| R3, R7–R9: 10 k → 4.7 k | More margin on the enables while the RP2350 is in reset |

No GPIO was used. The new control is a spare output of U16, the latch that already holds the
interrupt mask:

| U16 bit | Signal | Meaning |
|---|---|---|
| 0–3 | BINT10–13 | 1 = assert the interrupt line (unchanged) |
| 4 | – | Not connected |
| 5 | `CAP_STROBE` | Pulse to re-clock U1–U3 |
| 6–7 | – | Not connected |

### Capturing the data word

With `CAP_STROBE` = 0 the clock is plain `BAPR_IN`, so the address is latched on the BAPR~ falling
edge exactly as before. The XOR adds at most 5 ns: the address must now stay valid 6.4 ns (U10) +
5 ns (U19) + 2 ns (latch hold) = 13.4 ns after BAPR~ falls, against the 25 ns the CPU gives.

To read data, firmware pulses `CAP_STROBE` 0 → 1 → 0. Because BAPR~ is released in the data phase,
the leading edge of the pulse is the clock edge (first row below). The gate is an XOR and not an OR
as a margin: an XOR output changes on every input change, so the pulse would still produce exactly
one rising clock edge if BAPR~ ever were low:

| BAPR~ during the pulse | Rising clock edge on |
|---|---|
| Released (`BAPR_IN` = 0) — the normal case | The leading edge of the pulse |
| Asserted (`BAPR_IN` = 1) — should never happen | The trailing edge of the pulse |

Either way the same latches take whatever is on BD during the data phase. Rules for firmware:

1. Read the address out of the latches **before** the pulse; the pulse overwrites it. If the data
   is not wanted (not LOKI's address, IOX read, IDENT), do not pulse: the address stays.
2. Pulse only while the data is held (table above).
3. Leave `CAP_STROBE` at 0. Left at 1, the clock is inverted and the address would be captured when
   BAPR~ is released.

R46 pulls `CAP_STROBE` low while U16's outputs are off, so the address capture works from power-up.

### Pull-ups in reset

RP2350 pins leave reset with an internal pull-down of at least 36 kΩ. Against it, a 10 k pull-up
gives 3.3 V × 36/46 = 2.58 V, only 0.58 V above the 2.0 V threshold of the enables. With 4.7 k it is
3.3 V × 36/40.7 = 2.92 V. Changed: R3 (BD driver enable) and R7–R9 (input latch enables).

### Pin swap: LE_INT and BERROR (2026-12-01)

A PIO block reaches 32 pins: GPIO0–31 or GPIO16–47 (its GPIOBASE register can only be 0 or 16).
Reading a data word needs DBUS, the latch enables and a write to U16 (`CAP_STROBE`) from one state
machine, and U16's clock `LE_INT` was on GPIO39, outside the window that holds DBUS. So the two
signals swapped pins:

| Signal | Was | Now | Olimex socket |
|---|---|---|---|
| `LE_INT` (clock of U16) | GPIO39 | **GPIO3** | J2 pin 7 |
| `BERROR_IN` (from U11) | GPIO3 | **GPIO39** | J3 pin 46 |

| PIO window | Reaches |
|---|---|
| GPIO0–31 | DBUS (12–19), triggers (20–23), OE_IN (26–28), LE_OUT (29–31), LE_INT (3): address read, U16 write and strobe, data read — one state machine |
| GPIO16–47 | Triggers (20–23), BD_OE_BUS (32), BMEM, BINACK, BMCL, BINPUT, INGRANT, INIDENT (33–38), BERROR (39), OE_INT (40), control outputs (41–45), chain enables (46–47) |

GPIO16–31 are in both windows. DBUS bits 0–3 (GPIO12–15) and LE_INT are only in the low one.

**Open: R10.** The Olimex module has a fixed 2.2 kΩ pull-up to 3.3 V on GPIO3 (its R17, the I2C1_SCL
position; read from Olimex's PICO2-BB48 rev A board file). LOKI's R10 (4.7 kΩ to GND) was meant to
hold `LE_INT` low while the RP2350 is in reset. Against the pull-up it cannot: the level with the pin
not driven is 3.3 V × 4.7/6.9 = 2.25 V, a HIGH for U16 (threshold 2.0 V) with 0.25 V of margin.
While the RP2350 drives the pin, the level is always valid.

What this changes: when the RP2350 resets, `LE_INT` goes from low to high and U16 clocks once,
taking whatever is on DBUS. R11 switches U16's outputs off at the same moment, but more slowly
(10 kΩ against about 1.5 kΩ), so BINT10–13 and `CAP_STROBE` can show that byte for some tens of
nanoseconds (estimated, not measured). On GPIO39 there was no such edge.

Proposed, not done: remove R10 and have firmware idle `LE_INT` HIGH and clock U16 with a low pulse
(the rising edge at the end of the pulse captures). The pin then rests at 3.3 V in reset and a reset
makes no edge.

## What firmware does, and what it costs

| Finding | Firmware solution | Risk that remains |
|---|---|---|
| BD drivers have no hardware interlock | A PIO program owns the BD enable: it opens only inside the BINACK~ window (never on BIOXE~ alone), closes when BIOXE~ goes high, and needs a fresh "go" from the C code for every cycle. A hung C program leaves nothing driven. | A bug in the PIO program itself |
| BMCL~ (master clear) | GPIO interrupt clears the card state. Watchdog on: a hung firmware is reset, the pins float and the pull-ups turn every driver off. | A hung firmware keeps an interrupt line asserted until the watchdog fires |
| Chain may pass and answer in one cycle | Block the chain **before** asserting the interrupt or BREQ~, not when the cycle arrives. PIO changes the block only while the chain input is idle. If an IDENT is for a level LOKI is not interrupting on, pass it on late (passing late is safe, blocking late is not). | About 15 ns in which a change can clip a chain pulse; a hardware latch would make it about 2 ns |
| BERROR~ is a ~76 ns pulse | PIO samples it at the BDRY~ edge | – |
| BDRY~ ~100 ns after the data | A PIO delay | – |
| Release BDRY~ when BIOXE~ goes high | Already how `nd_bus_slave.c` works; do not wait for BINACK~ | – |

Why these risks are acceptable for rev1: the failure is a hung ND that needs master clear or a
power cycle, not damage; the bus engine is tested on the Tang rig before a real machine; and each
item can still get a chip in a later revision.

Firmware state: (a) inputs read through the inverters, 1 = asserted, and (b) no BDAP~ from the slave
are done (commit 040b748). Open: (c) BINPUT~ on IDENT, (f) clear the interrupt enable on IDENT,
(g) BD16–23, and the PIO bus engine itself.

## DMA as bus master: what the board provides

| Step | Line | On LOKI |
|---|---|---|
| Ask for the bus | BREQ~ out | Q5 |
| Is LOKI eligible? | **BMEM~ in**: BREQ~ must already be low when BMEM~ falls | U10 → GPIO33 |
| Get it | INGRANT~ in, OUTGRANT~ blocked for the whole cycle | U11, U14 |
| Address | BD0–23 out, BAPR~ out | U7–U9 → U4/U5, Q1 |
| Direction | BINPUT~ out (low = write) | Q3 |
| Data strobe | BDAP~ out. Write: after the data is on BD. Read: after the address is off BD | Q4 |
| Write data | BD0–15 out | U7–U9 → U4/U5 |
| Memory answers | BDRY~ in — wait for it, with no time limit other than the CPU's timeout. BMEM~ and INGRANT~ go away at this edge; that is normal | U10 |
| Read data | BD0–15 in, taken after BDRY~ falls | U1–U3, clocked by `CAP_STROBE` **(new)** |
| End | Release BDAP~, then wait for BDRY~ to rise | Q4, U10 |
| Failed cycle | BERROR~ in | U11 → GPIO39 |

## Not built: the full hardware version

For reference, the design that was worked out before the decision above, about eight more packages:
separate data registers (3 × 74LVC16374) with a 74LVC138 for the read enables; an "armed" flip-flop
cleared by BMCL~ that turns off every driver until firmware re-arms; a BD drive gate (armed AND
firmware enable AND (BINACK~ OR answering IDENT OR holding the grant)); IDENT latched at the BAPR~
edge and GRANT at the BMEM~ edge in a 74LVC74; a status buffer and a latched BERROR~. Facts that
would be needed first: the DMA grant and IDENT sequences of the 3207 edge by edge, when the card
closes BD on an IOX read, and the BMCL~ pulse width.
