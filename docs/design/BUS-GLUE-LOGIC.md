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

Where the firmware pulses (`src/bus/nd_bus_gpio.c`, polled backend):

| Data word | Pulse when | Not pulsed for |
|---|---|---|
| IOX write (CPU → LOKI) | In the poll that first sees BIOXE~ low, if the address already read from the latches is a write to a register one of LOKI's devices claims. Once per cycle, before BDRY~ goes out. | An IOX read, an address nobody on LOKI claims, IDENT, a memory cycle: the address stays in the latches. |
| DMA read (memory → LOKI) | In the poll that sees memory's BDRY~ low, with LOKI's BDAP~ still low. | A DMA write. |

If one poll finds that BAPR~ and BIOXE~ have both fallen since the last poll, the address is taken
out of the latches first and the pulse comes after that, in the same poll. Until 2026-12-01 there
was no pulse for an IOX write at all: the device was handed the address as its data word. The host
test did not see it because it loaded the data straight into the modelled latches; the model can no
longer do that.

Limit of the polled backend, unchanged: a BAPR~ pulse that has come and gone between two polls is
not seen at all, so that cycle (read or write) is not answered, although the hardware did latch
its address. Slow-clocked rig only; the PIO bus engine has to take BAPR~ as an edge.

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
| BERROR~ is a ~76 ns pulse | Never sampled: taken from a latch. Polled backend: the pin's edge bit in the RP2350 (raw interrupt register), cleared at our grant. PIO engine: its own latch, armed by the grant. | – |
| BDRY~ ~100 ns after the data | A PIO delay | – |
| Release BDRY~ when BIOXE~ goes high | Already how `nd_bus_slave.c` works; do not wait for BINACK~ | – |

Why these risks are acceptable for rev1: the failure is a hung ND that needs master clear or a
power cycle, not damage; the bus engine is tested on the Tang rig before a real machine; and each
item can still get a chip in a later revision.

Firmware state: (a) inputs read through the inverters, 1 = asserted, and (b) no BDAP~ from the slave
are done (commit 040b748), and (c) no BINPUT~/BINACK~ on IDENT since 2026-12-01. (f) clear the
interrupt enable on IDENT was already there: every device core does it in its own `ident()`.
The DMA master drives the real pins since 2026-12-01 (polled, slow rig only; see "DMA cycle on the
real pins" below), and the data word of an IOX write is fetched with the `CAP_STROBE` (see
"Capturing the data word"). The PIO bus engine (DMA, IOX and IDENT, both daisy chains) is written,
simulated and built into the firmware behind `NDM_BUS_PIO` since 2026-12-02 (`PIO-BUS-ENGINE.md`);
it has not run on hardware. Open: (g) BD16–23.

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

## IDENT cycle: what LOKI must do

Source: ND-06.016.01 Fig. IV.2.2–IV.2.5 (PDF pages 123–128) and the text on p129, as read in the
ND-Schematics review of 2026-12-01; the 3207 readings. The board needs no change for this cycle.

| ND step | On LOKI |
|---|---|
| CPU puts the level code PLxx on BD and asserts BAPR~ | U1–U3 latch it in hardware on the BAPR~ edge, like any address. Firmware reads the low byte from U1 (PLxx is 6 bits: 004, 011, 022, 043 octal for levels 10–13). No `CAP_STROBE` pulse in this cycle. |
| Every interface "freezes" its interrupt status at the BAPR~ edge | Firmware: a copy of the U16 interrupt mask as it was at that edge. The PIO state machine that writes U16 also sees BAPR~ (pin swap above), so "before or after the edge" is decided in one place. |
| About 100 ns after the BAPR~ leading edge the CPU starts the search; BINIDENT~ arrives through the chain | U11 → GPIO38. The chain is already blocked (GPIO47 high) because LOKI blocks it before it asserts an interrupt. |
| Flagged interface: stop the search, ident code on BD, then BDRY~ | Chain stays blocked. Ident code into U7/U8, BD drivers on, about 100 ns, BDRY~ low (Q2). **No BINPUT~, no wait for BINACK~.** |
| Interface not flagged: BINIDENT~ straight to BOUTIDENT~ | Open U14, so BOUTIDENT~ follows BINIDENT~, late by LOKI's reaction time. |
| CPU takes the code at BDRY~, BINIDENT~ goes high, the interface releases BDRY~ | Release BDRY~ and turn the BD drivers off when `INIDENT_IN` goes inactive. |

Rules for firmware:

1. **Freeze.** Answer only for an interrupt that was already asserted at the BAPR~ edge. One raised
   later waits for the next IDENT.
2. **Do not change the chain block** from the BAPR~ edge until the cycle has ended. A change in
   between can clip the search pulse, and then two cards answer.
3. **No BINPUT~ and no BINACK~** in an IDENT cycle. Neither is in ND's figures, and the 3207 uses
   neither.
4. **Release BDRY~ when BINIDENT~ goes high.** Also give up on BERROR~ (the CPU's timeout).
5. **Release BINT~ when answering** (Fig. IV.2.3 draws it rising; the 3207 clears its interrupt
   enable). LOKI is several devices in one slot: it lets go of the line only when no other LOKI
   device is pending on that level, and answers the next IDENT for the next device.
6. **Pass on quickly.** If LOKI is blocked for one level and the search is for another, LOKI's
   reaction time is added to the search for every card behind it. That decision belongs in PIO.

State of the code on 2026-12-01 (`src/bus/nd_bus_slave.c`, `src/bus/nd_bus_gpio.c`,
`src/bus/nd_bus_ident_gate.c`):

| Rule | Code today |
|---|---|
| 4, BDRY~ release | **Correct.** BDRY~ and BD are released when BINIDENT~ goes high (`outident_rise`). |
| 3, no BINPUT~/BINACK~ | **Done.** The ident code and BDRY~ go out when BINIDENT~ falls; BINPUT~ is never asserted in an IDENT cycle. Before, BINPUT~ was asserted and BDRY~ only came when BINACK~ fell, so on a CPU that sends no BINACK~ in an IDENT LOKI would never have answered. |
| 2 and 6, the chain | **Done in the bit-bang backend** (`nd_bus_ident_gate.c`). The chain is blocked before an interrupt line is asserted, stays blocked while LOKI answers, is opened for a search on another level and closed again afterwards. Before this, the pin was never changed and LOKI answered while the search also went on to the next slot. Timing is only as good as the poll loop: see the limits below. |
| 1, freeze | **Done** in the same module. The slave is shown a search only if that interrupt line was on the bus and the chain block in place before the search's BAPR~. |
| BINACK~ branch | **Done.** A BINACK~ while an IDENT answer is on the bus is ignored. Before, the IOX read case was tested first, and a level code that is also a claimed IOX address put IOX read data on BD. |

Not known: whether the ND CPU answers BINACK~ if a card does assert BINPUT~ during an IDENT. The
slave no longer depends on it. Still open from the rules: the about 100 ns between the code on BD
and BDRY~ — the slave sets both in one step; the bit-bang backend drives BD first, a PIO version
needs an explicit delay.

Rule 5, BINT~ release per device:

- The per-device part was already in the device cores (`lib/NDDeviceCore`): a core answers an
  IDENT only while its own request is pending on that level, and in the same call clears its
  interrupt enable and its own level bit. `nd_devices_int_bits()` is the OR of all cores, so a
  level stays set exactly as long as another core is still pending on it, and the registry asks
  the cores in order, first pending one wins.
- What was missing was the line on the real pins. It was released only when the bus loop next
  compared interrupt bits, one poll after the answer. Now the backend asks the registry what is
  still pending in the poll where the IDENT is put to the devices (`int_bits` in
  `nd_bus_slave_dev`) and releases the line in that same poll, before the ident code and BDRY~ go
  out. If another device is still pending on the level, the line stays low and the next search is
  answered for that one. The backend only ever releases here; asserting stays behind the chain
  block.
- The bus loop now hands the interrupt state to the backend on every pass, not only when it
  changed. Otherwise a device that raises the same level again right after it was identified
  would not get its line back: the bits look unchanged from the bus loop.

`nd_bus_slave.c` now differs on purpose from its twins in the nd-120 repository
(`NDBus.cpp`, `ND_BUS_SLAVE.v`), which still use BINPUT~/BINACK~ for IDENT. They were not changed.

Also since 2026-12-01: an address is LOKI's only if BMEM~ is high at BAPR~ (the 3207 blocks its
address comparator with BMEM~), and the slave's cycle state is idle unless a cycle is LOKI's. It
used to be set on every BAPR~ and cleared only when BIOXE~ went high, so after a memory cycle or
an IDENT the bus arbiter saw the slave as busy and would have kept the DMA master off the bus.
The awkward case is an IDENT that is not LOKI's, with a level code (004, 011, 022, 043) that is
also a claimed IOX address: the chain gate hides that search from the slave, which saw only a
BAPR~ that looked like the start of an IOX read. The pin backend now reports it
(`nd_bus_slave_cycle_not_ours()`, called while BINIDENT~ is low and the search is not shown to
the slave), and the slave goes idle. The call is ignored while BIOXE~ is low, so it cannot end
a real IOX cycle.

How the chain gate works, and its limits:

- `nd_bus_gpio_set_int()` only records the wish. `nd_bus_gpio_poll()` raises the chain pin on one
  poll and asserts the interrupt line on the next, after it has seen the pin high with BAPR~ and
  BINIDENT~ both idle. A release goes out on the next poll.
- The pin is raised only if BINIDENT~ reads high immediately before the write. Raising it while a
  search pulse is passing through U14 would cut the pulse short for the cards behind LOKI. What
  remains is the time between that read and the write: tens of nanoseconds in this code, about
  15 ns for a PIO version.
- This is the polled bit-bang backend. One poll takes several microseconds, so it follows the
  slow-clocked rig, not a real ND-100, where BINIDENT~ comes about 100 ns after BAPR~. The rules
  move unchanged into the PIO bus engine.
- After a search has been passed on, the block has to be seen in place again (one poll) before
  LOKI counts as flagged. A search for LOKI's own level inside that one poll is passed on as well
  and nobody answers it; the CPU asks again because the interrupt line is still low.
- The grant chain (`NDB_PIN_OE_DAISY_GRANT`) is gated the same way: next section.
- Host tests: `host_bus_ident_gate` (the gate alone, safety property checked after every step) and
  `host_bus_gpio` (the gate in the pin backend).

## DMA grant chain: what LOKI must do

Source: ND-06.016.01 sec V.3 and V.4 (Fig. V.3.1, V.4.1, V.4.2), the 3207 readings. The grant chain is
the other half of U14: INGRANT~ in, OUTGRANT~ on to the next slot, enable `NDB_PIN_OE_DAISY_GRANT`
(low = pass, high = blocked). The rules are the IDENT rules with other signal names: the freeze
point is the BMEM~ leading edge, the token is INGRANT~.

| ND step | On LOKI |
|---|---|
| A controller asserts BREQ~ | Chain blocked first, BREQ~ (Q5) one step later, once the block has been seen in place. |
| The bus control unit asserts BMEM~: this freezes the request status | A grant is LOKI's only if BREQ~ was already on the bus and the chain already blocked at this edge. |
| INGRANT~ arrives; the first frozen requester takes it and stops the search | Ours: shown to the DMA master, chain stays blocked. Not ours: hidden from the master, chain opened so it goes on, closed again afterwards. |
| Granted: release BREQ~, drive the address and BAPR~ | BREQ~ released at once; the chain stays blocked until INGRANT~ goes high. |
| BDRY~ leading edge: the bus control unit releases BMEM~ and INGRANT~ | Chain passes again when there is no request left. |

What is in the code (`src/bus/nd_bus_grant_gate.c`, wired into `src/bus/nd_bus_gpio.c`):

- The DMA master (`nd_bus_master`, inside `nd_bus_gpio.c`) decides when it wants the bus; its
  request goes to the gate, never to the pin. `nd_bus_gpio_poll()` writes the chain pin and BREQ~.
  The master is shown a grant only if the gate says it is LOKI's.
- BREQ~ is on the bus only behind a confirmed block. If a grant for another card has to be passed
  on, BREQ~ is taken back while the chain is open and asserted again when the block is back. So the
  bus control unit never freezes a request LOKI could not safely take.
- A BMEM~ with no grant (the CPU's own memory cycles) changes nothing: LOKI stays blocked and
  requesting.
- The existing DMA master (`nd_bus_master.c`, a port of the Verilog master) keeps its own freeze
  latch and an `outgrant_n` output. On LOKI the chain is U14 and a pin, so the gate decides: the
  master's `outgrant_n` is not used, and the master only ever sees a grant the gate has flagged.
- Host tests: `host_bus_grant_gate` (the gate alone, then the real master behind it against a small
  bus control unit and memory model: a read, a write, and a card behind LOKI served first) and
  `host_bus_gpio` (the pins).

Limits:

- The same timing limits as for the IDENT chain: polled bit-bang code, several microseconds per
  poll, good for the slow-clocked rig only. A grant passed on is late by one poll. The pin is never
  raised while INGRANT~ reads low; what remains is the time between that read and the write.
- The DMA master decides to request two polls before BREQ~ reaches the pin (the chain is blocked
  first). A BMEM~ edge in between belongs to somebody else's round: the gate, not the master's own
  freeze latch, says so, and that grant is passed on. `host_bus_gpio` tries every alignment.

## DMA cycle on the real pins

Since 2026-12-01 a device's DMA word is a real bus-master cycle: `nd_bus_gpio_dma_hal()` in
`src/bus/nd_bus_gpio.c` gives the device DMA engine the usual start/poll interface, and
`nd_bus_gpio_poll()` does the bus work, one step per poll. Build option `NDM_DMA_VIA_PINS`
(default **OFF**, needs `NDM_ENABLE_BUSGPIO`): without it the devices still move their DMA words in
the virtual memory window and LOKI never asks for the bus.

One word, poll by poll:

| Step | On the pins | Rule |
|---|---|---|
| Device calls `dma_start` | nothing | One word at a time; a second start is refused. |
| Request | grant chain blocked, one poll later BREQ~ low | See the grant chain section above. |
| Grant is LOKI's | BREQ~ released, chain stays blocked | The bus arbiter hands the bus to the master only if no IOX or IDENT answer of ours is on the bus. |
| Address | BINPUT~ low for a write, then the 24-bit address on BD, then BAPR~ low; three polls | BD is valid before BAPR~ falls. |
| Data, write | BAPR~ released, then the data on BD, then BDAP~ low | BD only changes with no strobe low. |
| Data, read | BAPR~ released, then the BD drivers off, then BDAP~ low | LOKI never drives BD while memory does. |
| BDRY~ low | read: `CAPTURE` strobe on U1–U3, then the three latch bytes are read. Then BDAP~ and BINPUT~ released, then BD released | The word is taken while BDAP~ is still low. Strobes go before BD. |
| BDRY~ high | nothing left on the bus | The word is reported to the device. |

Rules built in:

- **Order inside a poll** (`apply_bus()`): release the strobes that go away, change BD, assert the
  strobes that come on. The gpio model in the host test checks this at every pin write.
- **Read data is taken at BDRY~ only.** After LOKI's own BAPR~ the input latches hold LOKI's own
  address. At any other moment the master is told BD is free, so that address can never come back
  as data. (A memory word of 0 looks exactly like a free bus: all lines high. Tested.)
- **BDRY~ alone is not success.** BERROR~ during the cycle makes the word an error. BERROR~ is
  not sampled: the RP2350 keeps the edge of every pin in its raw interrupt register until it is
  cleared, with no interrupt enabled. The latch is cleared when a grant that is ours comes in and
  read in every poll of the cycle. This is the flip-flop ND's 3207 has.
- **BERROR~ ends the cycle at once.** The CPU's timeout pulls BERROR~ and BDRY~ for some tens of
  ns and takes the grant back. The bus is then no longer LOKI's: everything is released in the
  poll that finds the latch set, BREQ~ included, and the word is an error.
- **Waiting for a grant is never an error.** A granted cycle that does not end within 4096 polls
  (`DMA_STUCK_POLLS`) is given up: everything is released and the word is an error.
- **While LOKI only waits for a grant, the CPU's IOX and IDENT cycles to LOKI are still answered.**
  The arbiter counts the master as wanting the bus from the moment the grant is LOKI's, not from
  the request.
- BINPUT~ (direction) is held until BDRY~, as on the 3207.
- BDRY~ is memory's line in this cycle; the master never drives it.

Limits:

- **Not run on hardware.** Host tests only (`host_bus_gpio`, against a pin-level model of the bus
  control unit and memory).
- **Too slow for a real machine.** Every step is one poll, and a poll takes several microseconds
  (reading the three input latches alone waits 3 µs). From the grant to BDAP~ there are at least
  four polls, so more than 12 µs. The ND-100 manual gives the bus timer 8 µs from bus allocation to
  BDRY~; the ND-120 fires after 19.5–32.6 µs. On a real machine this backend's DMA cycles will
  time out. It is for the slow-clocked Tang rig; a real machine needs the PIO bus engine.
  It exists and is simulated: 1.03 µs from bus allocation to BDRY~ in the worst case, see
  `PIO-BUS-ENGINE.md`. It is in the firmware behind `NDM_BUS_PIO`; not run on hardware.
- **What sampling BERROR~ missed (checked 2026-12-01, fixed with the latch):**
  - in every phase, a pulse that fell between two polls: 50–76 ns against several µs per poll,
    so nearly all of them;
  - the poll between "the grant is ours" and the address phase, where it was not looked at;
  - the BDRY~ the CPU sends with it, which is a pulse too. The master went on waiting for a
    BDRY~ that had come and gone, holding BDAP~ and BD on a bus that was no longer its own,
    until the 4096-poll backstop;
  - cycles the CPU addressed to LOKI: never looked at. Now counted
    (`nd_bus_gpio_get_stats()`, `slave_berror`): the CPU gave up on LOKI's answer;
  - the BERROR pin was never made an input (`gpio_init`), so on the RP2350 it would have read 0
    for ever. Fixed.
- **One poll of blindness remains** in the polled backend: the latch is cleared in the poll that
  first sees the grant, so a BERROR~ between the grant and that poll is lost. The PIO engine
  arms its latch from the grant itself.
- **Not confirmed:** that memory keeps the read data on BD until BDAP~ goes high. ND's text only
  says the controller strobes the data in with BDRY~. LOKI takes it one poll after BDRY~ falls,
  with BDAP~ still low.

## Not built: the full hardware version

For reference, the design that was worked out before the decision above, about eight more packages:
separate data registers (3 × 74LVC16374) with a 74LVC138 for the read enables; an "armed" flip-flop
cleared by BMCL~ that turns off every driver until firmware re-arms; a BD drive gate (armed AND
firmware enable AND (BINACK~ OR answering IDENT OR holding the grant)); IDENT latched at the BAPR~
edge and GRANT at the BMEM~ edge in a 74LVC74; a status buffer and a latched BERROR~. Facts that
would be needed first: the DMA grant and IDENT sequences of the 3207 edge by edge, when the card
closes BD on an IOX read, and the BMCL~ pulse width.
