# Bus interface hardware

The card's bus interface: glue logic, the drive review, DBUS bit order, the IDENT and RP2350-E9
decisions, and the pull resistors that keep the card safe at power-up.


## IDENT: no CPLD, BD drive, RP2350-E9 (moved from the README's open issues)

*Moved from the README's "Open issues". "The old controller design" below is
`docs/design/CONTROLLER-DESIGN.md`, deleted in commit `e11eda8`; read it with
`git show e11eda8^:docs/design/CONTROLLER-DESIGN.md`. What still holds of it is summarised in
`ARCHITECTURE.md` §1.8 and `HARDWARE.md`. Each item now starts with its current
state, checked against the files named in it.*

### The three items — do not silently resolve these

1. **IDENT — RESOLVED 17-JUL-2026. No CPLD. And there is no 100 ns deadline.**

   *Now:* the "Critical Issues Summary" in `ARCHITECTURE.md` §1.8 carries the CPLD row struck
   through and marked superseded. In the old controller design (git history, see above) the
   table and its "Updated Architecture Recommendation" were struck the same way.

   The table used to say *"IDENT 100 ns timing | CRITICAL | Add CPLD comparator"*. **That text
   was a trap** — it was superseded twice before it was marked. `git log -S` on the doc proves the order (all
   2026-04-10): `beddab3` added the CPLD position → `2b5ed6d` added the no-CPLD
   solutions → `47f30d6` **"Reframe IDENT as a normal 8us bus cycle, not a 100ns hard
   deadline"**. The current truth is §"IDENT Cycle Reality Check: It's Just a Bus Cycle"
   (old controller design): *"the 100 ns 'be ready' window is a design target, not a hard deadline…
   bounded by the 8 us total cycle limit, and the bus is fully asynchronous."* The
   "Decision Matrix" (old controller design) concludes: *"Avoid CPLD unless future flexibility is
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
   R1 `OE_DAISY_IDENT_n`, R2 `OE_DAISY_GRANT_n`, R4–R6 `LE_OUT_0..2` (R10 on `LE_INT` was removed
   on 2026-12-15, see "Pin swap"). Rev1 has no
   master drive-enable line held by a pull-down; the bus drivers are held off by R3, a 4.7 kΩ
   pull-UP on `BD_OE_BUS_n`. The full list is "Power-up safe state" at the end of this file.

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
   | the old design's master drive-enable line (not in rev1) | LOW = drivers off | may latch HIGH → **bus drivers enabled before firmware boots** |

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

**Status 2026-12-15: in the schematic (ERC clean), on the PCB (re-placed and re-routed, DRC clean) and in
the manufacturing files.**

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
| **U19** 74LVC1G86 (single XOR, SC-70-5; TI SN74LVC1G86DCKR, C52350), C30, R46 | Latch clock for U1–U3 becomes `LATCH_CLK` = `BAPR_IN` XOR `CAP_STROBE` |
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

**R10 removed (2026-12-15).** The Olimex module has a fixed 2.2 kΩ pull-up to 3.3 V on GPIO3 (its
R17, the I2C1_SCL position; read from Olimex's PICO2-BB48 rev A board file). LOKI's R10 (4.7 kΩ to
GND) was meant to hold `LE_INT` low while the RP2350 is in reset. Against the pull-up it could not:
the level with the pin not driven was 3.3 V × 4.7/6.9 = 2.25 V, a HIGH for U16 (threshold 2.0 V)
with only 0.25 V of margin. R10 is gone from the schematic (`MCU_BB48R.kicad_sch`); `LE_INT` now
rests at a clean 3.3 V whenever the RP2350 does not drive it. ERC is unchanged (0 errors) and the
net `LE_INT` joins J2 pin 7 and U16 pin 11 only. The PCB still carries R10 until it is updated
from the schematic.

**The firmware rests `LE_INT` high too (2026-12-15).** U16 is loaded with a LOW pulse: the byte
goes onto DBUS together with the falling edge, and U16 takes it on the rising edge that ends the
pulse. In `ndb_dbus` (`src/bus/nd_bus_engine.pio`) that is the same two instructions per byte as
before with the side-set levels swapped (`out pins, 8 side 0`, then `nop side 1`), so the byte is
on DBUS one PIO cycle before the rising edge and one cycle after it, as before. The polled back end
does the same (`int_latch_flush()`, `capture_strobe()` in `src/bus/nd_bus_gpio.c`).

What a reset does now: nothing. The pin rests high, a reset lets it go to the level the pull-up
gives it, which is the same, so there is no edge and U16 is not clocked. When the firmware takes
the pin it drives it high first (`pio_sm_set_pins` before the pin is handed to the PIO; `init_out`
in the polled back end), again no edge. A restart of `ndb_dbus` carries side 1 in its JMP for the
same reason. `OE_INT_n` (R11) still keeps U16's outputs off until "no interrupt" has been written.
Checked in the host tests: the PIO engine test (`host_pio_bus`) fails if `LE_INT` ever rises while
DBUS is not driven, and its idle check now expects `LE_INT` high; a version that rested `LE_INT`
low again failed it. Not run on hardware.

## What firmware does, and what it costs

| Finding | Firmware solution | Risk that remains |
|---|---|---|
| BD drivers have no hardware interlock | A PIO program owns the BD enable: it opens only inside the BINACK~ window (never on BIOXE~ alone), closes when BIOXE~ goes high, and needs a fresh "go" from the C code for every cycle. A hung C program leaves nothing driven. | A bug in the PIO program itself |
| BMCL~ (master clear) | Done in firmware (2026-12-15), both back ends: the top of every bus-loop pass, and in the PIO back end an interrupt, looks at `BMCL_IN` - the level and the pad's rising-edge latch, so a pulse between two passes is not lost - and on a new one takes everything of ours off the bus, drops the DMA word in flight and resets every emulated device. The RP2350 is **not** restarted: the USB console and the ESP32 link stay up. Details: `docs/PIO-BUS-ENGINE.md`, "Master clear". A watchdog is planned, not in the code. | A hung core 1 does not see BMCL~: what it left on the bus (BREQ~, a BINT line) stays until the RP2350 is reset. An answer script still ends by itself. |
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
`NDB_PIN_BERROR_IN` moved to GPIO39 and `NDB_PIN_LE_INT` to GPIO3, see `BUS-INTERFACE-HW.md` "Pin swap"). Nothing else in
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

### Board follow-up (done 2026-12-15)

- U4-U6 (3 × SOIC-20W) → U4, U5 (2 × TSSOP-48, 0.5 mm pitch): new placement and re-route of the
  BD driver area.
- 9 × SOT-523 MOSFETs near J1, 5 × 100 k, 2 × 1 k, 1 × 100 pF; U13, LED4, R37, J9 removed;
  BERROR route J1 Cb21 → U11 → GPIO39 (GPIO3 until 2026-12-01); U14 and one capacitor move to 5V_BUS.
- The gerbers, placement file and BOM in `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`
  were regenerated from the 2026-12-15 board.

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

## Power-up safe state: the pull resistors (rev1)

From power-on until the firmware has set up its pins (the RP2350 starts in some 50–200 ms; all its
GPIOs are inputs until then), the card must not drive the bus, must not assert any line, and must
let the IDENT and GRANT chains pass. The resistors below hold every enable in its safe state while
the RP2350's pins float. Values read from the rev1 schematic (netlist exported with `kicad-cli`):

| Line (GPIO) | Resistor | Safe state it holds |
|---|---|---|
| `OE_DAISY_IDENT_n` (47), `OE_DAISY_GRANT_n` (46) | R1, R2 4.7 k to GND | U14 enabled: INIDENT → OUTIDENT and INGRANT → OUTGRANT pass |
| `BD_OE_BUS_n` (32) | R3 4.7 k to +3V3 | U4/U5 off: BD0–23 not driven |
| `LE_OUT_0..2` (29–31) | R4–R6 4.7 k to GND | output latches not clocked |
| `OE_IN_0..2_n` (26–28) | R7–R9 4.7 k to +3V3 | input latches do not drive DBUS |
| `LE_INT` (3) | none on LOKI (R10 removed 2026-12-15); the module's 2.2 k to 3.3 V | rests HIGH, as the firmware rests it: a reset makes no edge and does not clock U16. See "Pin swap" above |
| `OE_INT_n` (40) | R11 10 k to +3V3 | U16 outputs off; R17–R20 (10 k) hold the gates of Q6–Q9 low: BINT10–13 released |
| `BAPR/BDRY/BINPUT/BDAP/BREQ_OUT_n` (41–45) | R12–R16 10 k to +3V3 | U12 outputs low: Q1–Q5 off, lines released |
| `CAP_STROBE` (U16 Q5) | R46 10 k to GND | `LATCH_CLK` follows `BAPR_IN` only |

- Every pull-**down** on an RP2350 pin is 4.7 kΩ because of erratum E9 (item 3 at the top of this
  file). Pull-ups are not affected by E9.
- R17–R20 and R46 sit on outputs of U16, not on RP2350 pins, so E9 does not apply to them.
- **Master clear (BMCL), the rule from the original design:** on BMCL, turn every driver off
  (`BD_OE_BUS_n` high, GPIO41–45 high, mask 0 into U16), reset the device state, and drive again only
  after BMCL is released. Implemented 2026-12-15 in both back ends (`src/bus/nd_bus_pio.c`,
  `src/bus/nd_bus_gpio.c`) and the device layer (`src/bus/nd_master_clear.c`); the firmware keeps
  running. See `docs/PIO-BUS-ENGINE.md`, "Master clear (BMCL~)". Host-tested, not run on hardware.
- Because every enable has a resistor holding it off, an RP2350 that has crashed or is held in
  reset leaves the bus released, as long as `LE_INT` is not strobed (see its row above).
