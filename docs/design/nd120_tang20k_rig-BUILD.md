# ND-120 Tang Nano 20K bring-up rig — Gowin build notes

**Status: skeleton / not yet built or validated.** These notes describe how to stand
up the Gowin FPGA project for the ND-120 bus bring-up rig from the two source files in
this folder. The rig lets the Olimex RP2350 run the **real `card` firmware**
(`nd_bus_gpio.c`) against an FPGA that **models the board's 74LVC574/245 latch glue** and
(eventually) the ND-120 CPU — no ND hardware, dupont wiring only.

> Anything marked **[confirm]** is my best read, not verified — check it against your
> board/toolchain (and the existing `fpga/tang-nano-20k/` projects in the **nd-120** repo,
> which are the precedent) before relying on it.

## Files

| File | Role |
|---|---|
| `nd120_tang20k_rig.v` | FPGA **top module** — the emulated latch layer + the pin interface. Ports match the `.cst` one-for-one. |
| `nd120_tang20k_rig.cst` | **Gowin physical constraints** — every signal → real Tang ball + `LVCMOS33`. |
| `rig-wiring` diagram (artifact) | the dupont map these two were generated from (Tang ball ↔ Pico GPIO, cable numbers). |
| `TANG-LATCH-EMULATION.md` | the fidelity ladder + latch-model spec this rig implements (Tier 1 simPico → Tier 2 Tang). |

**One source of truth:** the wiring diagram, the `.cst`, and the `.v` must agree. If you
change a pin assignment, change it in all three.

## Device

- Tang Nano 20K FPGA: **GW2AR-LV18QN88C8/I7** [confirm the exact speed/temp suffix]. The
  `.cst` header currently says `GW2AR-LV18QN88`.
- 27 MHz oscillator on **ball 4** (`clk`); reset mapped to the **S1** button on **ball 88**
  (`rst_n`, active-low) [confirm S1 = ball 88 against the datasheet].

## Build — Gowin EDA (GUI or Tcl)

1. **New project** → pick the device above.
2. **Add sources**: `nd120_tang20k_rig.v` (set as top), `nd120_tang20k_rig.cst`.
3. **Synthesize** → **Place & Route**. Expect P&R to succeed with only the 34 constrained
   pins used (33 bus + clk + rst_n); everything else is default.
4. **Program**:
   - **SRAM** (volatile, fast iterate) for bring-up, or
   - **Flash** (embedded) once stable.

Open-source alternative flow (in `oss-cad-suite`, already on this machine): Yosys +
`nextpnr-himbaechel` (gowin) + `apicula` (`gowin_pack`). [confirm] the existing nd-120 Tang
projects show which flow is actually used here — match that.

## Bring-up order (Tier 2 of the ladder)

Do **not** jump to the full bus. Walk it, mirroring the firmware's Phase-E rungs
(`PHASE-E-PIO-BACKEND.md`) and the validation ladder:

1. **Sniff only** — Pico samples `o_*`; confirm the 6 LED-mapped sniffs light and the
   atomic `IN PINS,12` window reads sane. FPGA drives idle levels (current skeleton).
2. **IOX read** — the input-latch path: Pico asserts `/OE_IN_k`, reads a known
   `emu_bd` pattern back through `io_dbus`.
3. **IOX write** — the output-latch path: Pico drives `io_dbus`, pulses `LE_OUT_k`;
   check `emu_bd_out` captured it (**LE edge polarity is `TODO(hw)`** — resolve here).
4. **IDENT / interrupt / DMA** — only after 1–3, and only once the CPU model is wired in.

## The two things this skeleton does NOT do yet

1. **No ND-120 CPU.** `emu_bd`, the sniff levels, and consumption of the Pico's outbound
   word + control lines (`BREQ`/`BINT`/DMA strobes) are stubbed behind `TODO(cpu)`. Wiring
   this top to the real ND-120 core is the **deferred** step and happens in the **nd-120
   repo** (owned separately — not touched from here). Until then, steps 1–3 above are
   exercisable against a hand-driven `emu_bd`.
2. **`LE_OUT` edge polarity** (`TODO(hw)`) — modelled rising-edge; confirm against the
   `nd_bus_gpio.c` pulse and the 74LVC574 datasheet on the rig.

## Wiring reminders (from the diagram)

- **220 Ω series** in each of the 8 `io_dbus` cables (cables 18–25 in RetroWire's
  `wiredef.json`) — the only bidirectional wires; protects both chips on a direction-bug
  contention.

## Pull-ups, open drain and idle levels on the rig (checked 2026-11-30)

The rig has no backplane, so none of ND's bus termination is there, and it is not wanted.
**No ND bus line is shared on a wire.** Each wired-OR line (BAPR, BDRY, BINPUT, BDAP, BREQ)
is split into two one-way wires - `/X_IN` (Tang drives, Pico reads) and `/X_OUT` (Pico
drives, Tang reads) - the same split the card makes between its receiver and its
open-drain driver. Each wire has ONE driver and both ends are push-pull, so nothing can
fight on them. The wired-OR itself (CPU + memory + time-out + this card all pulling one
line) has to happen INSIDE the Tang, with `ND_BUS_TERMINATOR` (nd-120
`Verilog/Shared/support`), and the merged line goes back out on `/X_IN`. Today it does not:
`nd120_tang20k_rig.v` holds every bus line released (so every sniff wire is 0, see
"Polarity" below) and ignores every `i_*_out` (`TODO(cpu)`).

Pull-ups that exist today: none on the wires. `nd120_tang20k_rig.cst` has `PULL_MODE=NONE`
on every rig ball; the card firmware (`nd_bus_gpio.c`) turns on no pulls; the only
resistors are the 220 Ω in series on DBUS. (RetroWire's wiring-test firmware pulls up
both ends - RetroWire commit 6edbdb9.)

What is missing, and why it matters:

- **The five control drives `/BAPR_OUT` `/BDRY_OUT` `/BINPUT_OUT` `/BDAP_OUT` `/BREQ_OUT`
  (Pico GPIO41-45) and the active-low enables `/OE_IN_0..2`, `/BD_OE_BUS`.** An RP2350 pad
  leaves reset with its pull-DOWN on and the pad isolated (pico-sdk 2.0.0
  `pads_bank0.h`: `PDE_RESET 1`, `PUE_RESET 0`, `ISO_RESET 1`). Until the firmware runs
  `nd_bus_gpio_init()` the Tang sees these wires LOW = asserted (BREQ, BDRY ... asserted,
  DBUS drive enabled) - or, with RP2350 erratum E9 on A2 silicon, a level near 2.1 V that
  is neither. On the card a 10 k pull-up on each pin covers this. On the rig: set
  `PULL_MODE=UP` on those Tang inputs. Whether the Gowin pull-up wins against the RP2350
  pull-down in that window has NOT been measured; if it does not, a 10 k resistor to the
  Pico's 3.3 V per wire is the fix (3.3 V only, never 5 V).
- **The sniffs (Pico GPIO20-23, 33-38)** are Tang push-pull outputs, so they need no pull
  once the Tang is configured. While the Tang is unconfigured their level is not known
  (not measured).

Polarity (decided, corrected here 2026-12-02): **the Tang has to drive every `_IN` wire
inverted: idle 0, 1 = asserted.** On the card every bus input reaches its GPIO through a
74LVC14A inverter (U10/U11), and the firmware reads the pins that way since commit `040b748`
("read control inputs through the inverters"): `trig_active()` in `src/bus/nd_bus_gpio.c`,
and the PIO bus engine the same (`src/bus/nd_bus_engine.pio`). That is all eleven inputs:
BAPR, BIOXE, BDAP, BDRY (GPIO20-23), BMEM, BINACK, BMCL, BINPUT, INGRANT, INIDENT
(GPIO33-38) and BERROR (GPIO39). BERROR is taken from a RISING edge at the pin.
`nd120_tang20k_rig.v` does this since 2026-12-02: each bus line is a wire `emu_x_n` (bus
level, 1 = released) and each sniff is `o_x = ~emu_x_n`, so an idle bus puts 0 on all eleven
wires. Wiring the CPU in means replacing the `emu_x_n` constants, never the inversion.

The other direction is NOT inverted: on the five `_OUT` wires (GPIO41-45) pin LOW = line
asserted, HIGH = released, as on the card (GPIO, 74LVC14, MOSFET). The enables keep their
sense too: `/OE_IN_0..2` and `/BD_OE_BUS` active low, `LE_OUT_0..2` and `LE_INT` rising edge.

BERROR~ is on the rig since 2026-12-02: port `o_berror`, Tang ball 85, to Pico GPIO39
(the card's `NDB_PIN_BERROR_IN` since 2026-12-01; it was GPIO3), driven inverted like the
other `_IN` wires (1 = bus error, idle 0). It is cable 32 in nd-120's `wiredef.json` and
wiring plan (nd-120 commit `04241377`); all 32 ball/GPIO pairs there were compared with
`nd120_tang20k_rig.cst` by script and agree.

Ball 85 and the SD card: ball 85 is the microSD slot's DAT1. It is also on the header and
has a 10 k pull-up on the Tang board (Tang Nano 20K schematic: R53-R57 on the SD lines).
- The ND-120 top places `sd_dat1` on ball 85 (nd-120 `src/nd120_tang20k.cst`) and never
  drives it: its SD reader is 1-bit. A rig top with the CPU in it must not ALSO place
  `sd_dat1` there.
- An SD memory card keeps DAT1 as an input unless the host switches it to the 4-bit bus
  (SD Physical Layer Simplified Specification: DAT1-DAT3 are in input mode after power-up;
  DAT1 is an interrupt output only on SDIO cards). So a memory card in the slot does not
  drive the BERROR wire; it only adds its pin's load. A card may stay in. Not measured on
  the board.

`LE_INT` (ball 30) is on Pico GPIO3 in the `.cst`, the top and `wiredef.json` (it was
GPIO39 until the pin swap of 2026-12-01). **On a rig that is already wired: first move the
Pico end of cable 12 from GPIO39 to GPIO3, then add cable 32 from ball 85 to GPIO39.**

The Olimex module has a fixed 2.2 k pull-up on GPIO3. While the Pico is in reset the
`LE_INT` wire goes high, which is a rising edge, and the Tang's interrupt latch loads
whatever is on DBUS. Handled as on the card: **cable 33 carries `/OE_INT` from Pico GPIO40
to ball 80** (pull-up, idle 1). While it is high every BINT is released (and, in nd-120's
card model, CAP_STROBE is held low); `nd_bus_gpio.c` drives it low only after it has
flushed a cleared mask. nd-120 `rig/nd120_rig_card.v` models it and its unit test checks it.
- **2–3 GND jumpers** between the boards (mandatory common return).
- Both sides are **3.3 V** — no level shifters.

## Alternative: skip the wires (Tier 1 simPico)

Before touching dupont, the **same** `nd_bus_gpio.c` can be co-simulated against this latch
model in Verilator via a DPI-C `gpio_get/put` shim (`TANG-LATCH-EMULATION.md` §4.1). That
proves the sequencing with no hardware; the Tang rig then re-uses the identical top. The
simPico harness lands in the **nd-120** repo (deferred).
