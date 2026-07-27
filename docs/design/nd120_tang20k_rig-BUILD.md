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
   pins used (32 bus + clk + rst_n); everything else is default.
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

- **220 Ω series** in each of the 8 `io_dbus` cables (cables 1–8) — the only bidirectional
  wires; protects both chips on a direction-bug contention.
- **2–3 GND jumpers** between the boards (mandatory common return).
- Both sides are **3.3 V** — no level shifters.

## Alternative: skip the wires (Tier 1 simPico)

Before touching dupont, the **same** `nd_bus_gpio.c` can be co-simulated against this latch
model in Verilator via a DPI-C `gpio_get/put` shim (`TANG-LATCH-EMULATION.md` §4.1). That
proves the sequencing with no hardware; the Tang rig then re-uses the identical top. The
simPico harness lands in the **nd-120** repo (deferred).
