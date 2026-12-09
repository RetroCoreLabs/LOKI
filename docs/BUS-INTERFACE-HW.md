# Bus interface hardware

The card's bus interface: glue logic, the drive review, DBUS bit order, the IDENT and RP2350-E9
decisions, and the bus-interface sections of the original controller design.


## IDENT: no CPLD, BD drive, RP2350-E9 (moved from the README's open issues)

*Moved from the README's "Open issues". "The old controller design" below is
`docs/design/CONTROLLER-DESIGN.md`, now split by section across this file, `HARDWARE.md`,
`ARCHITECTURE.md`, `PIO-BUS-ENGINE.md`, `STORAGE-AND-MEDIA.md` and `FACTS-AND-SOURCES.md`
(history: `git log -- docs/design/CONTROLLER-DESIGN.md`). Each item now starts with its current
state, checked against the files named in it.*

### The three items — do not silently resolve these

1. **IDENT — RESOLVED 17-JUL-2026. No CPLD. And there is no 100 ns deadline.**

   *Now:* the old controller design's "Critical Issues Summary" table (now in
   `ARCHITECTURE.md`) carries the CPLD row struck through and marked SUPERSEDED, and its
   "Updated Architecture Recommendation" strikes "Add a CPLD" the same way.

   The table used to say *"IDENT 100 ns timing | CRITICAL | Add CPLD comparator"*. **That text
   was a trap** — it was superseded twice before it was marked. `git log -S` on the doc proves the order (all
   2026-04-10): `beddab3` added the CPLD position → `2b5ed6d` added the no-CPLD
   solutions → `47f30d6` **"Reframe IDENT as a normal 8us bus cycle, not a 100ns hard
   deadline"**. The current truth is §"IDENT Cycle Reality Check: It's Just a Bus Cycle"
   (now in `ARCHITECTURE.md`): *"the 100 ns 'be ready' window is a design target, not a hard deadline…
   bounded by the 8 us total cycle limit, and the bus is fully asynchronous."* The
   "Decision Matrix" (now in `ARCHITECTURE.md`) concludes: *"Avoid CPLD unless future flexibility is
   required."*

   **Locked-in design — one PIO SM + a pending-levels mask** (supersedes the doc's
   Solutions A/B/C/D):

   ```
   firmware updates a 4-bit mask only when pending-interrupt state changes (rare)
   PIO SM:  mask == 0        -> pass-through enabled, never blocks, zero latency
            /BAPR + match    -> block chain, IRQ firmware, decide within 8 µs
            /BAPR + no match -> forward (few ns)
   ```

   A card with no interrupt pending cannot be the IDENT target, so the common case needs
   no analysis at all. That reframes the question from "which level is it" (the doc's
   Solution C burned 4 PIO SMs, one per level) to "do I have anything pending" — a 4-bit
   mask and **one** SM. No CPLD, no comparator, no last-slot constraint.

   It is also *more correct*, not merely faster: the apparent race between the mask
   update and BAPR is the bus's own specified behaviour. Per
   nd-120 `Verilog/ND-BUS-DEVICES/README.md`, *"interrupt status for IDENT freezes at
   BAPR… A request/interrupt raised after the freeze edge waits for the next round."*
   The mask **is** the frozen status. `ND_TAPE_400.v` samples pending identically, so
   `make test-tape-core` will enforce the match.

   Residual risk: firmware dying with a stale non-zero mask leaves the chain blocked →
   pull-down default + watchdog. Note that pull-down is an **E9** pull-down — 4.7 kΩ,
   see issue #3.
2. **BD drive abstraction.** *Now answered by the PIO bus engine:* `src/bus/nd_bus_engine.pio`
   drives the 24-bit value as three bytes on DBUS, each followed by its own strobe
   (`LE_OUT_0`, `LE_OUT_1`, `LE_OUT_2` as side-set pins), so the chunking is inside the PIO
   program — see `PIO-BUS-ENGINE.md`. Not run on hardware. The original question: the doc drives a full 24-bit value in one `pio_sm_put`, but
   the hardware is 8-bit latched (3 chunks via `LE_OUT_0/1/2` + `/BD_OE_BUS`). Whether
   `BD_DRIVE_CMD` hides the chunking inside the PIO SM is **not stated**.
3. **RP2350-E9 — CONFIRMED PRESENT. Not a risk; a measured fact.**

   *Now:* done in the rev1 schematic. A netlist exported from `hardware/kicad/rev1` with
   `kicad-cli` shows every pull-down on the RP2350's safety lines is 4.7 kΩ to GND:
   R1 `OE_DAISY_IDENT_n`, R2 `OE_DAISY_GRANT_n`, R4–R6 `LE_OUT_0..2`, R10 `LE_INT`. There is no
   `BUS_DRIVE_OK` net in rev1; the bus drivers are held off by R3, a 4.7 kΩ pull-UP on
   `BD_OE_BUS_n`. The pull-down table further down in this file ("Pull Resistor Summary Table")
   already shows 4.7 kΩ for every pull-down.

   **The BB48R on this bench reports stepping A2** (`chip` on 17-JUL-2026: board id
   `8C15A713EC7AED4E`, `SYSINFO_CHIP_ID revision = 2`). The board was newly bought, so
   **"new" does not imply A3/A4 — Olimex is shipping A2 stock. Design for A2.**

   E9: an RP2350 GPIO as input with a pull-down can latch at **~2.0-2.2 V** instead of 0.
   There is **no software mitigation** — pico-sdk maintainer, closing issue #1914:
   *"We won't be providing a software workaround… The user can use an external
   resistor."* Fixed only in A3/A4 silicon. Documented mitigation: external pull-down
   **≤ 8.2 kΩ**. The old controller design specified **10 kΩ** ("0603 4x10K array") on exactly
   the safety-critical defaults:

   | Pin | Intended safe state | On A2 with 10 kΩ |
   |---|---|---|
   | `/OE_DAISY_GRANT` `/OE_DAISY_IDENT` (GPIO46-47) | LOW = pass-through enabled | may latch HIGH → **daisy chain blocked**; downstream cards never see GRANT/IDENT |
   | `BUS_DRIVE_OK` | LOW = drivers off | may latch HIGH → **bus drivers enabled before firmware boots** |

   During reset these pins are high-Z inputs — precisely when the pull-down is
   load-bearing. So the old controller design's claim that *"even a hardware fault that
   crashes the MCU still leaves the card in a safe state"* is **FALSE on A2 with 10 kΩ**,
   and the second row is the bus-contention scenario the same doc rates *Critical*.

   **ACTION (before schematic capture): change every pull-DOWN to 4.7 kΩ.** Pull-ups are
   unaffected — E9 is pull-down only. Do this regardless of stepping: the BOM must not
   depend on which silicon happened to be in stock.

   (`PICO_RP2350_A2_SUPPORTED` is *not* an E9 mitigation — that's erratum E3, the
   activity LED. A common and expensive misreading.)

## LOKI rev1 — bus glue logic: what hardware does, what firmware does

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

## LOKI rev1 - bus drive review and the changes it needs

*(Was `docs/design/BUS-DRIVE-REVIEW.md`.)*

Date: 2026-11-30. Applies to `hardware/kicad/rev1` (schematic first; the PCB must be re-placed and
re-routed afterwards - see "Board follow-up").

The ND-100 backplane terminates **both ends** of every control line with 180 Ω to +5 V and 390 Ω to
GND, and every BD line with 220 Ω / 330 Ω (ND "ND-100-BUS termination", 30 June 1988; typed out in
NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`). A driver holding one line low
therefore sees a Thevenin source of:

| Line group | Source seen by a driver | Current at 0.5 V | at 0.4 V | at 0 V |
|---|---|---|---|---|
| Control (BAPR, BDRY, BINPUT, BDAP, BREQ, BINT10-13, BERROR ...) | 61.6 Ω to 3.42 V | 47 mA | 49 mA | 56 mA |
| BD0-23 | 66 Ω to 3.0 V | 38 mA | 39 mA | 45 mA |

ND's own level definition (ND-06.016.01, App. F p213/p219): logical "1" (asserted) **0-0.5 V**,
"0" 2.4-5.0 V, normal TTL noise margins assumed, receivers with hysteresis recommended, maximum
load **0.8 mA per slot**.

The rev1 schematic as reviewed could not meet this: 74LVC07A/06A/245A are rated 24 mA at 0.55 V
(VCC = 3 V) and 50 mA absolute per pin.

---

### Changes

| # | Ref | Was | Becomes | Why |
|---|---|---|---|---|
| 1 | Q1-Q5 (new), U12 | U12 74LVC07A driving BAPR, BDRY, BINPUT, BDAP, BREQ | U12 = **74LVC14A** (C6065, same pinout and footprint) driving the gates of 5 × **DMG1012T-7** N-MOSFETs (C20512, drain to the bus line, source to GND), 100 kΩ gate pull-down each (R38-R42, C25803) | 49-56 mA per line; LVC07A cannot |
| 2 | Q6-Q9 (new), U13 | U13 74LVC06A driving BINT10-13 from U16 Q0-Q3 | U16 Q0-Q3 drive 4 × **DMG1012T-7** gates directly; R17-R20 (10 k) are the gate pull-downs; **U13 removed** | as 1 |
| 3 | U4, U5 (U6 removed) | 3 × 74LVC245A (SOIC-20W) driving BD0-23 | 2 × **Nexperia 74LVT16245BDGG,118** (C458772, TSSOP-48): U4 = BD0-15, U5 = BD16-23 (second half disabled, its pins tied to GND) | 38 mA per line; octal parts have one GND pin |
| 4 | U11 gate 5 | spare (input to GND) | **BERROR~** (J1 Cb21) → U11 pin 11 → pin 10 → **GPIO39** (`BERROR_IN`, active high; on GPIO3 until 2026-12-01) | firmware must see bus timeouts during DMA |
| 5 | LED4, R37, J9 | debug LED and 3 debug holes on GPIO3 | **removed**; heartbeat is the Olimex user LED on GPIO25 | GPIO3 was needed for BERROR (now LE_INT) |
| 6 | U14 | 74LVC125A on +3V3 | **SN74AHCT125DR** (C155176) on **5V_BUS**, same pinout; its decoupling capacitor moves to 5V_BUS | R23/R24 and a downstream card's pull-up fed current into +3V3 |
| 7 | R43, R44, C28 (new) | INIDENT/INGRANT with nothing on them | INIDENT: 1 kΩ to 5V_BUS + 100 pF to GND (as the 3207: R5, C27). INGRANT: 1 kΩ to 5V_BUS only | defined level, as ND's 3207 |

Firmware pin map: GPIO3 changes from `NDB_PIN_DBG_LED` to `NDB_PIN_BERROR_IN` (2026-12-01:
`NDB_PIN_BERROR_IN` moved to GPIO39 and `NDB_PIN_LE_INT` to GPIO3, see `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "Pin swap"). Nothing else in
the firmware's pin use or polarity changes: GPIO low still asserts BAPR/BDRY/BINPUT/BDAP/BREQ (the
74LVC14A inverts, the MOSFET inverts again), and a 1 in the BINT mask still asserts the line.

---

### 1-2. Control lines and BINT: discrete N-MOSFETs

**DMG1012T-7** (Diodes Inc., datasheet DS31783): V(BR)DSS 20 V, ID 0.63 A continuous (25 °C),
IDSS ≤ 100 nA at 20 V, RDS(on) ≤ 0.5 Ω at VGS = 2.5 V (≤ 0.4 Ω at 4.5 V), VGS(th) 0.5-1.0 V,
Ciss 61 pF, Qg 0.74 nC (4.5 V), ESD protected 2 kV, SOT-523, pin 1 G, 2 S, 3 D.

- Gate drive: 74LVC14A VOH ≥ VCC − 0.2 V at 100 µA, i.e. ≥ 3.1 V on a 3.3 V rail: above the
  2.5 V at which RDS(on) is specified.
- Worst-case low level: I = 3.42 V / (61.6 Ω + 0.5 Ω) = 55 mA, VOL ≤ 55 mA × 0.5 Ω = **28 mV**.
  Power 1.5 mW. Each MOSFET has its own source to the ground plane: no shared package GND pin.
- Off states: while the RP2350 boots, R12-R16 (10 k to +3V3) hold the U12 inputs high, so the
  gates are low. With +3V3 absent (card unpowered, or crate on standby) the gate pull-downs hold
  every MOSFET off; a MOSFET cannot back-feed anything and its body diode conducts only below −0.7 V.
- Speed: datasheet typical (4.5 V gate, RG 10 Ω) td(on) 5.1 ns + tr 7.4 ns, td(off) 26.7 ns +
  tf 12.3 ns. Release is therefore about 40 ns typical (no maximum given), against a few ns for
  the 74LVC07A. ND gives no release-time requirement (NOT FOUND in ND-06.016.01, ND-06.015.02,
  ND-06.026); the effect is that the next bus cycle starts that much later.

Rejected: **74F38** (TI SN74F38: VOL ≤ 0.5 V at 64 mA, very good) - TTL inputs (IIL −0.6 mA)
read an open input as high, so the output goes low and the bus line is asserted whenever the
3.3 V side is unpowered or booting; avoiding it needs ~1 k pull-downs on every input, a 5 V logic
domain and 3 packages. ND's own drivers are 7438 / 7407 (3207, ND-120 CPU).

### 3. BD0-23: 74LVT16245

**Nexperia 74LVT16245B** (datasheet Rev. 14, 2024): VCC 2.7-3.6 V, inputs/outputs tolerate 5.5 V
(abs. max. 7 V), IOFF ±100 µA at VCC = 0 V and 0-4.5 V on the pins, power-up 3-state,
VOL ≤ 0.5 V at 32 mA and ≤ 0.55 V at 64 mA (VCC = 3.0 V; typical 0.3 V / 0.4 V), output
abs. max. 128 mA per output (low state), Ptot 500 mW. **IOL recommended: 32 mA continuous, 64 mA
at duty ≤ 50 % and f ≥ 1 kHz.** 8 GND pins for 16 outputs.

- Why not an octal 74LVT245: onsemi's 74LVT245 datasheet gives IGND ±128 mA per ground pin
  (absolute maximum). One GND pin carrying 8 lines × 37.7 mA = 302 mA is over that. TI's
  SN74LVT245B datasheet gives no ground-pin figure at all. The 16-bit part spreads 16 outputs over
  8 GND pins: about 75 mA per pin.
- Low level on a BD line: the line needs 37.9 mA to be held at 0.5 V. Guaranteed: 32 mA at
  0.5 V and 64 mA at 0.55 V, so VOL ≤ 0.55 V is guaranteed and ≤ 0.5 V is not; a straight line
  between the two guaranteed points crosses the bus's load line at **≈ 0.51 V, 37.7 mA**.
  Typical ≈ 0.32 V. ND's own 3207 uses SN74S240 (VOL ≤ 0.55 V at 64 mA, TI SDLS144D) and the ND-120
  CPU 74AS648: the same class of guarantee. Accepted 2026-11-30.
- Package dissipation, all 16 outputs low: 16 × 37.7 mA × 0.51 V ≈ 0.31 W < 0.5 W.
- Firmware rule from the 64 mA duty limit: BD is driven only during LOKI's own cycles; never
  leave `BD_OE_BUS_n` enabled for long (32 mA continuous is the steady-state rating).
- Use the 74LVT16245**B** without H: the bus-hold version (LVTH) adds up to 500 µA overdrive
  current per line, most of ND's 0.8 mA per slot.
- Docs and board agree again: the documents named "74LVT245", the schematic had 74LVC245A.

### 4-5. BERROR~

BERROR~ (Cb21) is active low, wired-OR, terminated like the other control lines (rests at 3.4 V).
LOKI only reads it: J1 Cb21 → 74LVC14A U11 (gate 5, pin 11 → 10) → GPIO39, so `BERROR_IN` is
**active high** like the other `_IN` signals.

What drives it (ND-120 CPU 3202D, chip 3A, sheet 7, and the nd-120 Verilog - see the facts below):
on bus timeout TOUT enables a 74F241; 2Y3 pulls BERROR~ low and 2Y4, fed from the BERROR~ net,
pulls BDRY~ low one gate later. The CPU's own BDRY~ returns through a 50 ns delay line and clears
TOUT, so **BERROR~ is a pulse of about 50 ns that falls before BDRY~** (inferred from the Verilog;
the manuals give no duration). Timeout length in the manuals: 8 µs (ND-06.016.01 p94), 10 µs
(ND-06.015.02 p189), 15 µs (ND-06.015.02 p169, ND-06.026 p155/p165); the ND-120 fires about
19.5-32.6 µs after a stuck cycle starts (refresh watchdog, inferred). Design for 8 µs.

Firmware rules:
- **DMA master:** success = BDRY~ with **no BERROR~ seen during that cycle**. Sample BERROR_IN
  continuously while waiting for BDRY (it falls first and lasts only ~50 ns) and latch it, as the
  3207 does (74LS74 preset by BERROR~ during its own DMA cycle, cleared by software). On BERROR:
  read data are invalid / the write did not happen; abort the transfer, release the bus, report the
  error in the emulated controller's status word; no blind retry.
- The state machine can take it in one instruction with the data and BDRY: `IN PINS, 24` from
  GPIO12 covers GPIO12-31 and wraps to GPIO0-3.
- **IOX slave:** BERROR~ during a cycle addressed to LOKI means LOKI answered too slowly: log it.
  LOKI must answer well inside 8 µs.
- Not known: whether any memory card drives BERROR~ (ND-06.016.01 p215 says "e.g. fatal memory
  error"; no memory-card drawing found).

### 6. OUTIDENT/OUTGRANT: 74AHCT125 on 5V_BUS

The 74LVC125A on +3V3 driving OUTIDENT/OUTGRANT high fed current into +3V3 through R23/R24
(10 k to 5V_BUS) and through the next card's pull-up (the 3207 has 1 k to +5 V on INIDENT:
(5 − 3.3) V / 1 kΩ = 1.7 mA).

**TI SN74AHCT125**: VCC 4.5-5.5 V, VIH 2.0 V / VIL 0.8 V (TTL; the RP2350's 3.3 V /OE drive is
valid), inputs to 5.5 V, IOL/IOH 8 mA (VOL ≤ 0.44 V, VOH ≥ 3.8 V at 8 mA, VCC 4.5 V).

- On **5V_BUS** (ahead of F1), not 5V_LOCAL: 5V_LOCAL sits behind D1's Schottky drop and can fall
  below 4.5 V.
- R1/R2 (4.7 k to GND) hold /OE low, so IDENT and GRANT pass through whenever the backplane +5 V
  is on - also with F1 open, the RP2350 not booted, or the Olimex unplugged. ND warns that an
  empty slot breaks both chains (ND-06.016.01 p75, Fig V.3.1 p137); LOKI only breaks them when the
  crate itself is off.
- Pass-through delay: one AHCT gate (≤ 10 ns class); ND asks for "the smallest possible delay"
  (p126); the 3207 uses one 74S32 gate.

### 7. INIDENT/INGRANT

- INIDENT: 1 kΩ to 5V_BUS + 100 pF to GND, exactly the 3207 (R5, C27; receivers 74LS32/74LS02).
- INGRANT: 1 kΩ to 5V_BUS only. The 3207 has nothing on INGRANT and clocks a 74F112 with it; the
  pull-up only keeps an open input inactive (active low), no capacitor so the edge stays sharp.
- Not terminated on the backplane (1988 sheet). Active low (ND-06.016.01 App. F).

---

### Lines on +5 V standby

BREF, BDRY, BINACK, BMCL, BMEM and BMINH are terminated to **+5 V standby** and sit at 3.4 V while
main +5 V - and therefore LOKI - is off. On LOKI they reach the 74LVC14A inputs U10/U11 (BDRY,
BINACK, BMEM, BMCL) and the BDRY MOSFET. Nexperia rates the 74LVC14A inputs −0.5 to +6.5 V absolute
with no supply condition, but gives no power-off leakage (IOFF) figure; TI removed the Ioff claim
from its SN74LVC14A datasheet. Kept as is (decision 2026-11-30). The guaranteed alternative would
be TI SN74LV14A (Ioff ≤ 5 µA at 0-5.5 V) at the cost of VT+ up to 2.31 V at 3.3 V against ND's
2.4 V minimum high, and tpd ≤ 16 ns.

### Timing notes (ND gives few numbers)

- Setup of BD before the CPU takes it: ND-120 PAL 44401B note "ONLY 15NS SETUP FOR BD BEFORE BIOXE
  ... EIOD FRONT FLANK DELAYED 25NS" → keep BD valid **≥ 40 ns before asserting BDRY~** on an IOX
  read (inferred).
- IOX read order (ND-06.016.01 Fig III.2.5): BIOXE → card BINPUT → CPU BINACK (ND-120: 75 ns
  after BINPUT) → card drives BD and BDRY.
- "Next bus cycle may be initiated as BDRY goes off" (ND-06.016.01 V-4-2). Typical DMA bus
  occupancy 550 ns (ND-06.026 p124).
- Not found: setup/hold specifications, BDRY release time, minimum gap between cycles, per-card
  IDENT/GRANT pass-through delay.

### Board follow-up (not done yet)

- U4-U6 (3 × SOIC-20W) → U4, U5 (2 × TSSOP-48, 0.5 mm pitch): new placement and re-route of the
  BD driver area.
- 9 × SOT-523 MOSFETs near J1, 5 × 100 k, 2 × 1 k, 1 × 100 pF; U13, LED4, R37, J9 removed;
  BERROR route J1 Cb21 → U11 → GPIO39 (GPIO3 until 2026-12-01); U14 and one capacitor move to 5V_BUS.
- The gerbers, placement file and BOM in `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`
  describe the board **before** this change until the board is redone.

### Sources

Datasheets (copies used for this review are in the working drafts, not in the repo): Diodes
DMG1012T DS31783; Nexperia 74LVT16245B/74LVTH16245B Rev. 14; onsemi (Fairchild) 74LVT245/74LVTH245
Rev. 1.4.0; TI SN74LVT245B SCES004H; TI SN74AHCT125; TI SN74F38; TI SN74S240 SDLS144D; Nexperia
74LVC14A; TI SN74LVC14A; TI SN74LV14A. ND documents and drawings as cited above
(ND-06.016.01 NORD-100 I/O System 1980; ND-06.015.02 ND-100 Functional Description; ND-06.026
ND-110 Functional Description; ND-120 CPU 3202 rev D; nd-120 Verilog; 3207 readings in
ND-Schematics).

## DBUS bit order — LOKI rev1 (checked 2026-11-28)

*(Was `hardware/kicad/rev1/vector-rev1/DBUS-BIT-ORDER.md`.)*

Question: can the firmware read or write the 8-bit DBUS (and through it BD0–BD23) as a plain byte,
using the Pico SDK or PIO, **without reversing bits**?

**Answer: yes.** The whole chain is in ascending order with no swaps, and the 8 bits are on 8
consecutive GPIOs.

### Verified chain (from the LOKI netlist and Olimex's own schematic)

| DBUS | J2 pin | Olimex EXT1 pin | RP2350 GPIO | Input latches U1 / U2 / U3 (D → Q) | Output latches U7 / U8 / U9 (D → Q → 74LVT245) | INT latch U16 |
|---|---|---|---|---|---|---|
| DBUS0 | 16 | 16 | **GPIO12** | BD0 / BD8 / BD16 → Q0 | D0 → BD0 / BD8 / BD16 | D0 → BINT10 |
| DBUS1 | 17 | 17 | **GPIO13** | BD1 / BD9 / BD17 → Q1 | D1 → BD1 / BD9 / BD17 | D1 → BINT11 |
| DBUS2 | 18 | 18 | **GPIO14** | BD2 / BD10 / BD18 → Q2 | D2 → BD2 / BD10 / BD18 | D2 → BINT12 |
| DBUS3 | 19 | 19 | **GPIO15** | BD3 / BD11 / BD19 → Q3 | D3 → BD3 / BD11 / BD19 | D3 → BINT13 |
| DBUS4 | 20 | 20 | **GPIO16** | BD4 / BD12 / BD20 → Q4 | D4 → BD4 / BD12 / BD20 | — |
| DBUS5 | 21 | 21 | **GPIO17** | BD5 / BD13 / BD21 → Q5 | D5 → BD5 / BD13 / BD21 | — |
| DBUS6 | 22 | 22 | **GPIO18** | BD6 / BD14 / BD22 → Q6 | D6 → BD6 / BD14 / BD22 | — |
| DBUS7 | 23 | 23 | **GPIO19** | BD7 / BD15 / BD23 → Q7 | D7 → BD7 / BD15 / BD23 | — |

- J2 pins 1–27 = Olimex EXT1 1–27 and J3 pins 28–54 = EXT2 1–27 (the two socket rows are separate
  parts since 2026-11-28; their pads keep the module's pin numbers). This was checked against a netlist
  exported from `docs/olimex/PICO2-BB48_Rev_A.kicad_sch`, in which EXT1.16–23 = GPIO12–19.
- Every latch uses Dn ↔ Qn ↔ bit n; output buffers U4–U6 use An → Bn = BDn. There are no crossings.
- The trigger sniffs follow straight on: GPIO20 = BAPR_IN, GPIO21 = BIOXE_IN, GPIO22 = BDAP_IN,
  GPIO23 = BDRY_IN. This matches `src/hal/rp2350-card/nd_bus_pins.h` (one 12-bit `IN PINS, 12`
  window, GPIO12–23).
- The board matches `nd_bus_pins.h` for every GPIO (OE_IN_0..2 = GPIO26–28, LE_OUT_0..2 = GPIO29–31,
  BD_OE_BUS = 32, BMEM..INIDENT = 33–38, BERROR_IN = 39, LE_INT = 3 (swapped 2026-12-01), BAPR..BREQ_OUT = 41–45, daisy OE = 46/47).
  The one gap: the board also uses **GPIO40 = OE_INT_n** (output enable of the interrupt latch U16),
  which is not yet defined in `nd_bus_pins.h`. Add `#define NDB_PIN_OE_INT 40u`.
- **INT latch:** DBUS bit n = BINT(10+n), matching the firmware comment "bit n = interrupt level 10+n".

### How the firmware uses it

- **SDK, CPU read:** `uint8_t v = (gpio_get_all() >> 12) & 0xFF;` gives bit 0 = DBUS0 = BD0 (or BD8 /
  BD16, depending on which OE_IN is active).
- **SDK, CPU write:** `gpio_put_masked(0xFFu << 12, (uint32_t)v << 12);`
- **PIO read:** `sm_config_set_in_pins(&c, 12);` then `in pins, 8` (or `in pins, 12` with the
  triggers). The IN instruction takes the base pin as its least-significant bit:
  - with **left shift** (`sm_config_set_in_shift(&c, false, …)`) the byte lands in ISR bits 7..0 in
    natural order;
  - with **right shift** it lands in bits 31..24, so use `>> 24` (or autopush at 8 bits and read the
    top byte).
  Either way it is only alignment; no bits need reversing.
- **PIO write:** `sm_config_set_out_pins(&c, 12, 8);` then `out pins, 8`. With right shift, OSR bit 0
  goes to GPIO12.

### One firmware constraint to know about (not a wiring problem)

A PIO block only sees a 32-GPIO window: GPIO0–31 (default) or GPIO16–47 (GPIOBASE = 16).
- The data path is all inside the 0–31 window: DBUS, triggers, OE_IN_0..2 and LE_OUT_0..2 =
  GPIO12–31. One PIO block can therefore read and strobe the latches.
- LE_INT is on GPIO3 since 2026-12-01, so the same block can also write U16 (interrupt mask, CAPTURE).
- BD_OE_BUS (GPIO32), BERROR_IN (39), OE_INT (40) and the bus control outputs (41–45) are outside that
  window. Drive them from the CPU, or from a second PIO block set to GPIOBASE = 16. The RP2350 has
  three PIO blocks, so this works. A GPIOBASE = 16 block cannot see DBUS0–3 (GPIO12–15).
- `gpio_get_all()` returns only GPIO0–31; use `gpio_get_all64()` for 32–47.

## Original controller design: bus interface sections

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### BD 0-23 Bus Interface Architecture (8-bit Latched, PIO-driven)

> **This is the locked-in architecture for the controller card.** Alternative architectures (Direct GPIO, SPI Shift Register, PIO-as-Latch) were evaluated but are not viable on the Olimex BB48R due to GPIO fragmentation. See Appendix A for the rejected alternatives.

A shared 8-bit data bus connects to 6 octal latches: 3 for capturing input from the bus, 3 for driving output to the bus. Chip selects choose which latch the MCU is currently accessing. The MCU reads or writes the 24-bit BD value as **3 sequential 8-bit operations** controlled by a PIO state machine.

#### Block Diagram

```mermaid
flowchart LR
    subgraph BUS["ND-100 Bus"]
        BD["/BD 0-23 (24 lines)"]
    end

    subgraph IN["Input Latches (BAPR clocked)"]
        L1["74LVC573 #1<br/>BD 0-7"]
        L2["74LVC573 #2<br/>BD 8-15"]
        L3["74LVC573 #3<br/>BD 16-23"]
    end

    subgraph OUT["Output Drivers"]
        D1["74LVC245 #1<br/>BD 0-7"]
        D2["74LVC245 #2<br/>BD 8-15"]
        D3["74LVC245 #3<br/>BD 16-23"]
    end

    subgraph MCU["RP2350B"]
        D8["Shared 8-bit bus<br/>GPIO 12-19"]
        CS["3x /OE_IN<br/>3x LATCH_OUT"]
        OE["/BD_OE_BUS"]
    end

    BD --> L1
    BD --> L2
    BD --> L3
    BD <-- D1
    BD <-- D2
    BD <-- D3

    L1 --> D8
    L2 --> D8
    L3 --> D8
    D8 --> D1
    D8 --> D2
    D8 --> D3

    CS --> L1
    CS --> L2
    CS --> L3
    CS --> D1
    CS --> D2
    CS --> D3
    OE --> D1
    OE --> D2
    OE --> D3

    BAPR["/BAPR (clock)"] --> L1
    BAPR --> L2
    BAPR --> L3

    style BUS fill:#FFF3E0,stroke:#E65100,color:#E65100
    style IN fill:#E0F7FA,stroke:#00838F,color:#00838F
    style OUT fill:#E0F7FA,stroke:#00838F,color:#00838F
    style MCU fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
```

#### Pin Allocation

DBUS sits on GPIO12-19 (not GPIO0-7) so the on-module SPI0/I2C/UART pins (GPIO0-7) stay free for the optional Pi Zero header. GPIO8-11 are blocked by the BB48R itself (PSRAM CS, SD CS/CLK/CMD), and GPIO24-25 by the on-module SD_DAT0 / User_LED.

| GPIO | Signal | Direction | Function |
|------|--------|-----------|----------|
| 12-19 | DBUS 0-7 | Bidirectional | Shared 8-bit MCU↔latch bus (single-bank, single-cycle) |
| 26 | /OE_IN_0 | Output | Read input latch 0 (BD 0-7) |
| 27 | /OE_IN_1 | Output | Read input latch 1 (BD 8-15) |
| 28 | /OE_IN_2 | Output | Read input latch 2 (BD 16-23) |
| 29 | LE_OUT_0 | Output | Latch output 0 (BD 0-7) |
| 30 | LE_OUT_1 | Output | Latch output 1 (BD 8-15) |
| 31 | LE_OUT_2 | Output | Latch output 2 (BD 16-23) |
| 32 | /BD_OE_BUS | Output | Enable our card to drive the bus (gates all 3 output drivers) |

**BD pins used: 15** (8 data + 6 latch control + 1 master OE)

> All 15 BD pins are LOW-bank-friendly except `/BD_OE_BUS` on GPIO32. The 8 DBUS lines (GPIO12-19) and the 6 latch-control lines (GPIO26-31) are all in the LOW bank, so the PIO state machine can drive them with a single `out pins` / `in pins` instruction. `/BD_OE_BUS` lives in the HIGH bank because it does not need to switch in lockstep with the data — it changes once at the start of a drive cycle and again at the end.

#### Component List

| IC | Qty | Function | Approx Cost |
|----|-----|----------|-------------|
| 74LVC573 | 3 | Octal D-latch, captures BD on /BAPR | $1.50 |
| 74LVC245 | 3 | Octal bus driver, output to bus | $1.50 |
| 74LVT138 | 1 | 3-to-8 decoder (optional, for CS generation) | $0.40 |
| Bypass caps (0.1uF) | 6 | One per IC | $0.20 |
| **Subtotal BD path** | | | **$3.60** |

#### PIO State Machine Operation

```
Read 24 bits from bus (after /BAPR latched data):
  PIO SM:
    Set /OE_IN_0 = 0     (1 cycle)
    Read DBUS 0-7        (1 cycle)
    Set /OE_IN_0 = 1     (1 cycle)
    Set /OE_IN_1 = 0     (1 cycle)
    Read DBUS 0-7        (1 cycle)
    Set /OE_IN_1 = 1     (1 cycle)
    Set /OE_IN_2 = 0     (1 cycle)
    Read DBUS 0-7        (1 cycle)
    Set /OE_IN_2 = 1     (1 cycle)
  Total: ~9 PIO cycles @ 150 MHz = ~60 ns

Write 24 bits to bus:
  PIO SM:
    Drive DBUS = byte0   (1 cycle)
    Pulse LE_OUT_0       (1 cycle)
    Drive DBUS = byte1   (1 cycle)
    Pulse LE_OUT_1       (1 cycle)
    Drive DBUS = byte2   (1 cycle)
    Pulse LE_OUT_2       (1 cycle)
    Set /BD_OE_BUS = 0   (1 cycle, enable bus drive)
  Total: ~7 PIO cycles @ 150 MHz = ~50 ns + level shifter delay
```

#### Timing Analysis

| Operation | Time | Notes |
|-----------|------|-------|
| 24-bit read (3 chunks) | ~60 ns | PIO @ 150 MHz |
| 24-bit write (3 chunks) | ~50 ns | PIO @ 150 MHz |
| Latch propagation | 3-5 ns | 74LVC573 |
| Level shifter delay | 3-6 ns | 74LVC245 |
| **Total round-trip read** | **~70-80 ns** | Including latch + read chunks |
| **Total round-trip write** | **~60-70 ns** | Including write chunks + latch |

#### Bus Cycle Performance

| Cycle | Time | Margin (8 us) |
|-------|------|---------------|
| IOX response | ~200-400 ns | 20x |
| IDENT decision | ~70-90 ns | within 100 ns window ✓ |
| DMA word cycle | ~400-700 ns | 11x |
| DMA throughput | **~1.5-2 MB/s** | Sufficient for all devices including SMD |

#### Pros

- **Moderate pin count** -- 15 pins for BD interface (vs 26 for Design 1)
- **Frees ~10 LOW bank pins** for other time-critical signals
- **Good throughput** -- meets all device requirements
- **Deterministic** via PIO state machine
- **Hardware latch** decouples MCU from BAPR timing

#### Cons

- **More external components** -- 6 latch/driver chips + optional decoder
- **PIO program complexity** higher than Design 1
- **Three sequential operations** per 24-bit access (vs single op in Design 1)
- IDENT decision time is tighter (~70-90 ns vs 100 ns window)

---

### Common Non-BD Signal Layout

The non-BD signals use the same layout in all three designs:

| Signal | RP2350 GPIO | Direction | Buffer IC |
|--------|-------------|-----------|-----------|
| /BAPR | 1 pin | In | 74LVC14 (Schmitt) |
| /BIOXE | 1 pin | In | 74LVC14 |
| /BINACK | 1 pin | In | 74LVC14 |
| /BMEM | 1 pin | In | 74LVC14 |
| /BMCL | 1 pin | In | 74LVC14 |
| /BDRY | 1 pin | Bidir | 74LVC07 (open-drain) + 74LVC14 (read-back) |
| /BINPUT | 1 pin | Bidir | 74LVC07 + 74LVC14 |
| /BDAP | 1 pin | Bidir | 74LVC07 + 74LVC14 |
| /BREQ | 1 pin | Out | 74LVC07 (open-drain) |
| /INGRANT | 1 pin | In | (via daisy-chain chip) |
| /OUTGRANT | 1 pin | Out | (via daisy-chain chip) |
| /INIDENT | 1 pin | In | (via daisy-chain chip) |
| /OUTIDENT | 1 pin | Out | (via daisy-chain chip) |
| LE_INT (strobes /BINT 10..13) | 1 pin | Out | -- (into 4th 74LVC574) |
| /BINT 10..13 | *(no GPIO)* | Out | N-MOSFETs Q6-Q9 (open drain; was 74LVC06 U13), gates fed by the latch; latch outputs enabled by /OE_INT = GPIO40 — see DESIGN UPDATE banner |

**Common non-BD pins: 16**

For the bidirectional signals (/BDRY, /BINPUT, /BDAP), one approach uses **two GPIO pins** (1 to drive open-drain output, 1 to read state). The simpler approach uses **1 GPIO** in open-drain mode (RP2350 GPIO supports this) plus a separate input buffer reading the same line.

---

### IDENT/GRANT Daisy-Chain Pass-Through Chip (All Designs)

The 100 ns IDENT decision window and the need for fast daisy-chain propagation make a **hardware default pass-through** essential. A single 74LVC125 quad 3-state buffer handles both daisy chains:

#### Operation

```
Default (idle): PIO drives /OE_PASS = LOW
  Buffer enabled
  /INIDENT  --> [LVC125 ch.1] --> /OUTIDENT  (3-5 ns delay)
  /INGRANT  --> [LVC125 ch.2] --> /OUTGRANT  (3-5 ns delay)

Capture (we want this interrupt or DMA cycle): PIO drives /OE_PASS = HIGH
  Buffer high-Z
  /OUTIDENT and /OUTGRANT float HIGH (next slot sees idle)
  Our card drives BD lines + /BDRY for IDENT response
  Or starts DMA cycle for GRANT capture
```

#### IC Selection

| IC | Function | Notes |
|----|----------|-------|
| **74LVC125** | Quad 3-state buffer with independent enables | Recommended -- 3-5 ns delay, simple |
| 74LVC126 | Same with active-high enables | Alternative |
| ATF22V10 PAL | Programmable | Overkill but allows custom logic |
| ATF1502 CPLD | Programmable | If complex pass-through logic needed |

The 74LVC125 is the simplest and fastest option. Two channels handle each daisy-chain pair (in + out), leaving 0 spare. If you need spare buffer channels for other use, a 74LVC126 offers 4 channels.

#### Pin Cost

The pass-through chip needs:
- 1 GPIO for /OE_IDENT_PASS (controls IDENT chain)
- 1 GPIO for /OE_GRANT_PASS (controls GRANT chain)
- Or combine both onto 1 GPIO if they're always controlled together

**Pin cost: 1-2 GPIO** (already counted in non-BD signal table above for INGRANT/OUTGRANT and INIDENT/OUTIDENT)

---

---

### Physical Bus Interface IC Options

The ND-100 bus is **5V TTL**. The RP2350B is **3.3V** with non-5V-tolerant inputs. Level shifters are mandatory for all bus signals.

#### IC Catalog -- Available Options

##### Bidirectional Level Shifters

| IC | Speed | Direction | Best For | Notes |
|----|-------|-----------|----------|-------|
| **TXS0108E** | 2.5-10 ns (slower on direction change) | Auto-sensing | Open-drain, low-speed buses | Auto-direction adds variable delay -- problematic on multiplexed buses |
| **TXB0108** | 1-2 ns | Auto-sensing | Push-pull, high-speed | Fastest, but less robust on long/noisy traces |
| **74LVC245** | 3-6 ns | Manual DIR pin | Push-pull bus, time-critical, **3.3V to 5V** | **Best for 3.3V MCU to 5V bus** -- 1.65-5.5V supply, **5V tolerant inputs at 3.3V**, deterministic, proven |
| **74LC245A** | 3-6 ns | Manual DIR pin | Octal bidirectional transceiver | Non-inverting, 3-state, similar to LVC245. Verify 5V tolerance for your variant before using on bus side |
| **74LVT245** | 3-5 ns | Manual DIR pin | Push-pull, mixed 3.3V/5V | Slightly faster than LVC, higher drive strength, used in ZuluSCSI |
| **SN74LVC8T245** (KS245) | 3-5 ns | Manual DIR pin | High-speed octal | Advanced version of LVC245 |
| **SN74LVCH16T245** | 3-5 ns | Manual DIR pin | 16-bit version | Saves PCB space if many signals |
| **74AS648** | 4-6 ns | Manual DIR pin | 5V TTL only | Advanced Schottky -- 5V system, not for 3.3V interfacing |
| **74LS240** | 10-14 ns | Inverting output | 5V TTL only | Original ND-100 era part -- too slow for 3.3V level shifting |

##### Latches and Buffers

| IC | Function | Notes |
|----|----------|-------|
| **74LVC573** | Octal transparent D-latch with 3-state | Good for input latch (clocked by /BAPR) |
| **74LVC574** | Octal D flip-flop with 3-state | Edge-triggered version of 573 |
| **74LVT245** | Octal bus transceiver | Used in ZuluSCSI -- proven for SCSI bus interfacing |
| **74LVC244** | Octal buffer with 3-state | For non-multiplexed signals only |
| **74LVC125** | Quad buffer with 3-state | Independent enables per channel |
| **74LVTH125** | Low-voltage quad buffer 3-state | Lower power version |
| **74LVC14** | Hex Schmitt-trigger inverter | Clean noisy input signals (good for /BAPR, /BIOXE) |

##### Open-Drain Drivers (for wired-OR signals)

| IC | Function | Notes |
|----|----------|-------|
| **74LVC07** | Hex non-inverting open-drain buffer | 5V tolerant, pulls LOW only -- ideal for /BINT, /BREQ |
| **74LVC1G07** | Single-gate version | When only 1-2 open-drain outputs needed |
| **74LS641** | Octal open-collector transceiver | Used in RaSCSI -- proven for legacy bus driving |
| **SN75138** | Quad bus transceiver | Heavier drive for backplane |

##### Multiplexers (for muxing options)

| IC | Function | Notes |
|----|----------|-------|
| **74CB3T3257** | 4-bit FET mux/demux with voltage translation | Good for multiplexing 24-bit BD onto 8-bit MCU bus |
| **74LC257A** | Quad 2-to-1 mux with 3-state | Lighter alternative |
| **74LVT138** | 3-to-8 line decoder | For chip select generation |

##### Port Expanders (for slow signals)

| IC | Interface | Notes |
|----|-----------|-------|
| **MCP23S08** | SPI, 8-bit | For non-time-critical control signals |
| **74HC595** | SPI shift register | For interrupt latch outputs |
| **74HC165** | SPI shift register | For interrupt status inputs |

#### Primary Recommendation: 74LVC245

> **For interfacing the RP2350B (3.3V) with the ND-100 5V bus, use the 74LVC245** as the default choice for bidirectional level shifting.
>
> Key features:
> - Octal bus transceiver with 3-state outputs
> - **1.65V - 5.5V** supply range
> - **5V-tolerant inputs at 3.3V** -- safe to receive 5V bus signals while powered from 3.3V
> - Deterministic direction control via DIR pin (no auto-sensing surprises)
> - 3-6 ns propagation delay -- comfortable for the 50 ns BAPR window
> - Low-voltage CMOS, very fast
> - Widely available, proven in similar bus interface designs
>
> The 74LVT245 is an acceptable alternative with slightly higher drive strength (better for heavy backplane loading) and used in ZuluSCSI.
>
> The 74LC245A is similar but verify the specific variant supports 5V on the bus side before using.
>
> The TXS0108E is **not recommended** for the BD bus due to auto-direction sensing variability that can cause issues on a multiplexed address/data bus.

#### Propagation Delay Comparison

The 50 ns BAPR address hold window is the tight constraint, but with hardware latches the level shifter delay only matters for:
1. **The latch capture path** (must complete within 50 ns of /BAPR leading edge)
2. **The IDENT pass-through chain** (~100 ns budget total across all daisy-chained cards)

```
  /BAPR window (50 ns):

  74LS240:    10-14 ns -> 36-40 ns left for latch setup    OK
  74LVC245:   3-6 ns   -> 44-47 ns left                    Good
  74LVT245:   3-5 ns   -> 45-47 ns left                    Good
  74AS648:    4-6 ns   -> 44-46 ns left (5V only)          5V system
  TXB0108:    1-2 ns   -> 48-49 ns left                    Best
  TXS0108E:   2.5-10 ns -> 40-47.5 ns left                 Marginal on dir change

  IDENT pass-through (100 ns budget, multiple cards in chain):

  74LVC245:   3-6 ns per card -> 16+ cards in chain         Good
  74LVT245:   3-5 ns per card -> 20+ cards                  Best
  TXS0108E:   up to 10 ns per card -> 10 cards max         Risky
  74LS240:    10-14 ns per card -> 7-10 cards max          Tight
```

#### Recommendations Per Signal Type

##### BD 0-23 (input path -- bus to RP2350)

**Recommended**: **74LVC573** or **74LVC574** (octal latches), 3 chips for 24 bits.

- Clocked directly by /BAPR (inverted via 74LVC14 if needed for clean edge)
- Captures address/data instantly when /BAPR asserts
- 3-state outputs allow MCU to read via 8-bit shared bus with chip selects
- Output enable (/OE) controlled by RP2350 PIO state machine

```
  /BD 0-7  ──> [74LVC573 #1] ──> 8-bit shared bus ──> RP2350 GPIO 12-19
  /BD 8-15 ──> [74LVC573 #2] ──>     ↑
  /BD 16-23 ─> [74LVC573 #3] ──>     ↑
                    ↑
  /BAPR ────────────┘ (clock all three latches)
                                              /OE_0 ──┐
                                              /OE_1 ──┼─> RP2350 PIO
                                              /OE_2 ──┘
```

##### BD 0-23 (output path -- RP2350 to bus)

**Recommended**: **74LVT245** (3 chips for 24 bits), DIR fixed for output.

- Higher drive strength for backplane fan-out
- Proven in ZuluSCSI for similar use cases
- 3-5 ns propagation delay
- Output enable controlled by PIO

```
  RP2350 GPIO 12-19 ──> [74LVT245 #1] ──> /BD 0-7
                    ──> [74LVT245 #2] ──> /BD 8-15
                    ──> [74LVT245 #3] ──> /BD 16-23

  PIO STROBE_0/1/2 controls when each chip drives the bus
  /OE_BUS controls when our card is allowed to drive at all
```

##### Wired-OR signals (/BREQ, /BINT 10/11/12/13, /BINPUT, /BDAP)

**Recommended**: **74LVC07** (hex open-drain buffer)

- Bus pull-ups handle the HIGH state. On a real ND-100 these are the **backplane** termination, 180 ohm to +5V / 390 ohm to GND at both ends, idle 3.4 V (ND "ND-100-BUS termination", 30 June 1988; NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`) - not the CPU card as this line used to say
- Each output must sink about **50 mA** to hold the line LOW (49.1 mA at 0.4 V, 47.4 mA at 0.5 V; see `BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`, "Backplane Termination"). **Settled 2026-11-30:** a 74LVC07 at 3.3 V cannot (24 mA at 0.55 V); rev1 uses N-MOSFETs, see `BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`. (Old text: whether a 74LVC07 at a 3.3 V supply can do that at a valid LOW has not been checked against its datasheet
- Our card pulls LOW to assert
- 5V tolerant input -- safe with /BAPR sniff
- Use 74LVC1G07 single-gate version if only 1-2 outputs needed

##### Input-only signals (/BIOXE, /BINACK, /BMEM, /INGRANT, /INIDENT, /BMCL)

**Recommended**: **74LVC14** (hex Schmitt-trigger inverter) or **74LVC125** (quad buffer 3-state)

- Schmitt trigger cleans up noisy edges from the backplane
- 5V tolerant inputs
- 3-6 ns delay

##### Daisy-chain outputs (/OUTGRANT, /OUTIDENT)

**Recommended**: **74LVT245** (single channel used) or **74LVC125** (quad buffer)

- Push-pull point-to-point (NOT wired-OR)
- 3-5 ns delay critical for IDENT chain accumulation
- Hardware default pass-through preferred (see below)

#### IDENT/GRANT Daisy-Chain Hardware Pass-Through

When the controller does NOT capture INGRANT or INIDENT, it must pass through with **minimal delay**. Software-driven pass-through via PIO would add ~10-20 ns per slot, which accumulates across the chain.

**Recommended hardware bypass approach**:

```
  /INIDENT ──┬──> [74LVC125] ──> /OUTIDENT  (default: pass through, ~3-5 ns)
             │
             └──> RP2350 PIO (sniff)
                  │
                  └─> If capture: assert /OE_BD to drive ident code
                                  assert /BDRY
                                  PIO blocks the pass-through buffer
```

This means INIDENT flows through to OUTIDENT automatically with single-buffer delay (~3-5 ns). The PIO state machine intercepts only when capture is needed by:
1. Disabling the pass-through buffer
2. Driving the ident code on BD via the output transceivers
3. Asserting /BDRY

Same approach for INGRANT/OUTGRANT.

#### Final IC Selection (Architecture B - PIO 8-bit chunked)

| Function | IC | Quantity | Notes |
|----------|----|----------|----|
| BD 0-23 input latches | 74LVC573 | 3 | Clocked by /BAPR, captures address within hardware timing |
| BD 0-23 output drivers | **74LVC245** (or 74LVT245) | 3 | DIR fixed to output, OE controlled by PIO. Primary choice 74LVC245 for 3.3V/5V interfacing |
| Bus phase signals (input) | 74LVC14 | 1 | Schmitt-trigger inverter for /BAPR, /BIOXE, /BINACK, /BMEM, /BMCL |
| Wired-OR outputs | 74LVC07 | 1 | Open-drain for /BREQ, /BINT 10/11/12, /BINPUT, /BDAP |
| Daisy-chain bypass | 74LVC125 | 1 | Hardware default pass-through for INGRANT->OUTGRANT, INIDENT->OUTIDENT |
| Chip select decoder | 74LVT138 | 1 | Optional -- generates /OE_0/1/2 from 2-bit MCU address |

**Total external chips for bus interface**: ~10 ICs (small SOIC-14/16 packages)

> **Note**: The 74LVC245 is the **primary choice** for 3.3V to 5V level shifting in this design. Substitute 74LVT245 only if drive strength is needed for heavy backplane loading. Avoid TXS0108E on the BD bus path due to auto-direction sensing variability.
>
> **Drive strength is needed (2026-11-30):** the real backplane terminates every BD line with two 220 ohm resistors to +5V (one at each end) and two 330 ohm to GND (ND "ND-100-BUS termination", 30 June 1988). Holding one BD line LOW means sinking about **39.4 mA at 0.4 V** (37.9 mA at 0.5 V, 45.5 mA at 0 V). Any BD driver must be checked against that; it is not settled here which part does it.

---

### Interrupt Handling

#### Interrupt assertion (controller -> CPU)

The controller must drive **/BINT 10**, **/BINT 11**, **/BINT 12**, and **/BINT 13** based on which emulated device needs attention. These are **wired-OR** lines with pull-ups on the bus -- the controller drives them LOW via 74LVC07 open-drain buffers and releases (lets the pull-up float HIGH) to deassert. (The pull-ups are the backplane's 180/390 ohm termination at both ends, idle 3.4 V, about 50 mA to pull one line LOW - ND 1988 termination sheet, see `BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`.)

#### Pin Allocation (locked in)

Each /BINT level gets its own dedicated GPIO. There is no shift-register or latch option in the V1 design -- direct drive is simplest, fastest, and the GPIO budget allows it. The chosen GPIOs straddle both banks:

| Signal | GPIO | Bank | Buffer |
|--------|------|------|--------|
| LE_INT (strobes /BINT 10..13 mask into 4th 74LVC574) | GPIO3 (was GPIO39 until 2026-12-01) | LOW | -- |
| /OE_INT (4th latch output enable, active-low, 10K pull-up) | GPIO40 | HIGH | -- |
| /BINT 10..13 bus drive | *(from latch)* | -- | N-MOSFETs Q6-Q9, open drain (was 74LVC06 U13; gates fed by the 74LVC574 latch, not GPIO) |
| *(GPIO2 freed by the LE_INT latch; rev1 uses it for ESP_RESET_n)* | GPIO2 | -- | -- |

**Cost**: 4 GPIO pins, 4 channels of one shared 74LVC07 (the same chip drives /BAPR_OUT, /BDRY_OUT, /BINPUT_OUT, /BDAP_OUT, /BREQ_OUT for the bidirectional control signals -- one 74LVC07 has 6 channels, so we use one full chip plus partial of a second).

GPIO2/GPIO3 are also the I2C1_SDA/SCL pins on the BB48R with 2.2 kΩ pull-ups to 3.3 V always present on the module. That is fine for our open-drain interrupt drive -- the pull-up just helps the input side of the 74LVC07.

#### IDENT PLxx response

When /INIDENT arrives via the daisy-chain, the controller must:

1. Check if any of its emulated devices has an interrupt active on the level currently presented on BD 0-5
2. If **yes**: capture INIDENT (do NOT pass through), place ident code on BD 0-23, assert /BDRY
3. If **no**: pass INIDENT through to /OUTIDENT with minimal delay

The "minimal delay" requirement makes a **hardware default-pass-through** essential. Software-driven pass-through via PIO would add ~10-20 ns delay per slot, which accumulates across the chain.

**Implemented approach**: A **74LVC125 quad 3-state buffer** sits between /INIDENT and /OUTIDENT (and a second channel between /INGRANT and /OUTGRANT). Default state has the buffer **enabled**, propagating /INIDENT → /OUTIDENT in ~3-5 ns -- well inside the 100 ns IDENT window. When the controller wants to capture the IDENT, it asserts /OE_DAISY_IDENT (GPIO47) which puts the buffer in high-Z, breaking the chain. /OUTIDENT then floats HIGH so the next slot sees the chain idle, and our card drives BD 0-23 + /BDRY for the IDENT response.

See the **IDENT/GRANT Daisy-Chain Pass-Through Chip** section earlier in this document for the full implementation details.

---

### Power-Up Safe State and Default Pull Resistors

When the controller card is powered up, the RP2350 takes ~50-200 ms to boot, configure GPIOs, and start the firmware. During this window:

- All RP2350 GPIOs are **inputs (high-Z)** by default
- The card **must not** drive the bus (would corrupt CPU operation)
- The IDENT and GRANT daisy chains **must keep working** (otherwise lower-priority cards lose interrupts and DMA grants)
- All wired-OR outputs **must stay released** (not pulled LOW)

This is achieved by carefully placing **pull-up and pull-down resistors** on the buffer chip enable pins and MCU GPIO lines. The pull resistors ensure the correct default state at power-up before the MCU takes control.

> 🛑 **RP2350-E9 — every "10K" PULL-DOWN in this section must be 4.7 kΩ (not 10 kΩ).**
> The bench board is **A2 silicon, where erratum E9 IS PRESENT** (measured 17-JUL-2026): a
> GPIO input with a pull-down can latch at ~2.0–2.2 V instead of 0 V, so the firmware could
> read a "floating during reset" pin as HIGH and mis-default. There is **no software
> workaround** (pico-sdk #1914); the fix is an external pull-down **≤ 8.2 kΩ — use 4.7 kΩ**.
> This applies to ALL pull-DOWN rows below (daisy-chain /OE_*_PASS, LE_OUT_0/1/2, SPI_SCK,
> LATCH_OUT, BUS_DRIVE_OK). **Pull-UPS are UNAFFECTED — leave them 10 kΩ.** Change this
> before schematic capture. See the board header `boards/olimex_rp2350_pico2_bb48r.h` and
> the `chip` console command (decodes E9 status live).

#### Pull Resistor Strategy by Signal Type

##### Daisy-chain pass-through (74LVC125 /OE pins)

The pass-through must be **enabled by default** so the IDENT and GRANT chains work the moment power is applied -- before the MCU boots. The 74LVC125 has active-LOW enable.

| Pin | Pull | Default State |
|-----|------|---------------|
| /OE_IDENT_PASS (74LVC125 ch.1+2 /OE) | **Pull-DOWN to GND** (10K) | Enabled at power-up: INIDENT passes to OUTIDENT |
| /OE_GRANT_PASS (74LVC125 ch.3+4 /OE) | **Pull-DOWN to GND** (10K) | Enabled at power-up: INGRANT passes to OUTGRANT |

After boot, the MCU drives these pins HIGH only when it wants to capture (block pass-through) for an active IDENT response or DMA cycle. The pull-down keeps them LOW when MCU GPIO floats during reset.

##### BD bus output drivers (74LVC245 /OE in output mode)

The card **must not** drive the bus at power-up. The 74LVC245 has active-LOW output enable.

| Pin | Pull | Default State |
|-----|------|---------------|
| /BD_OE_BUS (74LVC245 /OE for output) | **Pull-UP to 3.3V** (10K) | Disabled at power-up: BD lines high-Z (safe) |

After boot and address decode, the MCU drives this LOW only during the data phase when responding to an IOX cycle directed at us, or during DMA when we're the bus master.

##### Output latch strobes (Design 2: LE_OUT_0/1/2)

The output latches must **not latch garbage data** at power-up. 74LVC573 latch enable is active-HIGH.

| Pin | Pull | Default State |
|-----|------|---------------|
| LE_OUT_0/1/2 (latch enable) | **Pull-DOWN to GND** (10K) | LOW at power-up: latches hold no/old data |

##### Input latch read enables (Design 2: /OE_IN_0/1/2)

The input latches' /OE controls when they drive the shared 8-bit DBUS. Must default to **not driving** to avoid contention.

| Pin | Pull | Default State |
|-----|------|---------------|
| /OE_IN_0/1/2 | **Pull-UP to 3.3V** (10K) | HIGH at power-up: latches are high-Z |

##### Wired-OR open-drain outputs (74LVC07 inputs from MCU)

For signals like /BREQ, /BDRY drive, /BINPUT drive, /BDAP drive, the 74LVC07 input must be HIGH to keep its open-drain output OFF (bus line released). The /BINT levels are now LATCHED (DESIGN UPDATE banner): a 74LVC574 powers up with *undefined* contents, so the fail-safe is its output enable: /OE_INT (GPIO40) has a 10K pull-UP, so the latch outputs are Hi-Z from power-on, the 10K pull-DOWNs on Q0..Q3 hold the 74LVC06 inputs low, and all /BINT lines stay released. LE_INT idles LOW (no capture); firmware init flushes mask 0 and only then drives /OE_INT LOW, so no spurious interrupt is asserted at boot.

| MCU GPIO | Pull | Default State |
|----------|------|---------------|
| /BREQ drive | **Pull-UP to 3.3V** (10K) | HIGH = 74LVC07 OFF = bus line released |
| LE_INT (GPIO3 since 2026-12-01) | R10 4.7K to GND **against the Olimex module's 2.2K pull-up** | 2.25 V = HIGH while not driven. The pull-down no longer holds it low: open item, `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "Pin swap" |
| /OE_INT (GPIO40) | **Pull-UP to 3.3V** (10K, R11) | HIGH = latch outputs Hi-Z -> Q pull-downs -> 74LVC06 OFF -> all /BINT released |
| /BDRY drive | **Pull-UP to 3.3V** (10K) | Same -- not asserting BDRY |
| /BINPUT drive | **Pull-UP to 3.3V** (10K) | Same |
| /BDAP drive | **Pull-UP to 3.3V** (10K) | Same |

##### SPI shift register strobes (Design 3)

| Pin | Pull | Default State |
|-----|------|---------------|
| /PL_LOAD (74LVC165) | **Pull-UP to 3.3V** (10K) | HIGH = no parallel load |
| LATCH_OUT (74LVC595) | **Pull-DOWN to GND** (10K) | LOW = no output update |
| SPI_SCK | **Pull-DOWN to GND** (10K) | LOW = clock idle |
| /BD_OE_BUS | **Pull-UP to 3.3V** (10K) | Same as Design 1/2 |

##### SD card SPI

| Pin | Pull | Default State |
|-----|------|---------------|
| /SD_CS | **Pull-UP to 3.3V** (10K) | HIGH = SD card not selected |

#### Master Bus Drive Enable (Optional Safety Feature)

A single **BUS_DRIVE_OK** signal can gate ALL bus output drivers. This adds belt-and-suspenders safety:

```
  Pull-down to GND (default LOW = drivers disabled)
  RP2350 GPIO drives HIGH after firmware completes initialization
  /BMCL (active LOW) AND'd in to force LOW during bus reset

  BUS_DRIVE_OK = (RP2350_READY) AND (not /BMCL_active)
```

This signal feeds the /OE pins of:
- 74LVC245 BD output drivers
- 74LVC07 wired-OR drivers (via series gate or AND logic)

When `BUS_DRIVE_OK` is LOW, all card outputs are isolated from the bus.

> **Implementation note**: The simplest version is just a pull-down on a single GPIO that enables all output stages. The MCU drives it HIGH only after firmware boot is complete and address decoding is configured. /BMCL can be wire-OR'd via diode to force the line LOW during bus reset.

#### Reset Behavior

When /BMCL is asserted on the bus:

1. The RP2350 should detect /BMCL via a GPIO interrupt
2. Firmware should:
   - Disable all bus drivers (drive BUS_DRIVE_OK LOW or rely on pull-up on /BD_OE_BUS)
   - Release all wired-OR outputs (set GPIO floating, pull-up handles HIGH state)
   - Reset all device emulation state machines
   - Re-enable bus drivers when /BMCL releases

The pull resistors automatically achieve safe state during the brief window when GPIOs may be reconfigured. **The pull resistor design means even a hardware fault that crashes the MCU still leaves the card in a safe state** -- the bus pull-ups and our pull-resistor defaults bring everything back to released.

#### Pull Resistor Summary Table

> 🛑 **RP2350-E9: every Pull-DOWN value below is 4.7 kΩ, NOT 10 kΩ** (see the E9 banner at
> the top of this section). Pull-UPS stay 10 kΩ. "Mixed" SPI strobes: the pull-DOWN member
> (SPI_SCK, LATCH_OUT) is 4.7 kΩ, the pull-UP member stays 10 kΩ.

| Signal Group | Pull Type | Value | Quantity | Total |
|--------------|-----------|-------|----------|-------|
| Daisy-chain enables | Pull-down | **4.7K (E9)** | 2 | 2 |
| BD output enable | Pull-up | 10K | 1 | 1 |
| Output latch strobes (D2) | Pull-down | **4.7K (E9)** | 3 | 3 |
| Input latch /OE (D2) | Pull-up | 10K | 3 | 3 |
| Wired-OR drivers | Pull-up | 10K | 7 | 7 |
| SPI strobes (D3 only) | Mixed | 10K / **4.7K (E9)** | 4 | 4 |
| SD card /CS | Pull-up | 10K | 1 | 1 |
| BUS_DRIVE_OK (master) | Pull-down | **4.7K (E9)** | 1 | 1 |

**Total pull resistors per design**:
- Design 1 (Direct GPIO): ~12 resistors
- Design 2 (8-bit Latched): ~18 resistors
- Design 3 (SPI Shift): ~16 resistors

> **PCB tip**: Use 4-resistor SMD networks (e.g., 0603 4x10K array) to save board space. A single chip can hold 4 pull-up resistors.

---
