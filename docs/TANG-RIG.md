# The Tang Nano 20K rig

A test set-up without an ND-100: the Olimex RP2350 module runs LOKI's `card` firmware and is joined with
dupont wires to a Tang Nano 20K, an FPGA board that holds an ND-120 CPU and a model of LOKI's own glue
chips (latches, drivers, daisy-chain gates). The firmware drives the same pins in the same order as on
the board. **Nothing of it has been wired or run yet.**

## What each kind of test proves

| Test | What runs | What it proves | What it cannot show |
|---|---|---|---|
| Host tests (`test/host`) | the firmware's own C files on a PC, against models of the latches and the bus | device logic, bus protocol, the order of the latch strobes | the chip, real wires |
| ND-120 simulation (the [nd-120](https://github.com/RetroCoreLabs/nd-120) repository) | the same device cores against the ND-120's Verilog | the device cores against a real CPU's bus logic | LOKI's pins |
| **The rig** | the real module, 33 wires, the FPGA | the firmware's pins against a CPU, at 3.3 V | 5 V, the bus drivers, the termination, the backplane |
| A real ND-100 | the board in a backplane | all of it | – |

## The pin model in the host tests

`host_bus_gpio` compiles the polled back end (`src/bus/nd_bus_gpio.c`) unchanged on a PC. A folder of
stand-in headers (`test/host/shim/`) comes first on the include path, so `hardware/gpio.h` and
`pico/stdlib.h` are ours; the firmware's own build never sees that folder. `test/host/gpio_model.c` is
the model behind it.

### 7.1 What the back end uses of the SDK

`gpio_init`, `gpio_set_dir`, `gpio_put`, `gpio_put_masked`, `gpio_get`, `gpio_get_all`, `busy_wait_us`,
the constants `GPIO_IN` and `GPIO_OUT`, and `__not_in_flash_func`. No PIO and no DMA channel: that is why
this back end can run on a PC. The PIO engine has a simulator of its own ([Testing](TESTING.md) §7.7).

### 7.3 What the model is

A plain array of pins and a model of the input and output latches (74LVC574) with their enables and
clocks. It has no propagation delays: it shows a wrong order of strobes, not a wrong time.

### 7.4 What the stand-ins provide

The `gpio_*` functions are real functions, not inline, so the same compiled back end links against the
SDK or the model. `__not_in_flash_func(f)` is just `f`.

### 7.5 Rules the model keeps

1. **DBUS has one driver.** GPIO12–19 change direction. The module drives them only while they are
   outputs; otherwise a read shows what the enabled input latch drives.
2. **`gpio_get_all()` is a read of the whole bank.** Each pin stands at its own bit, not packed in a byte.
3. **Control and interrupt lines are open drain.** Released means pulled up, not driven high.
4. **`busy_wait_us()` takes no time** in the model.
5. **A pin gets its level before it becomes an output**, so it never makes a pulse at start.

## The FPGA side

The FPGA design with the CPU in it is in the nd-120 repository, `Verilog/fpga/tang-nano-20k/`. Its
`README.md`, "Bring-up rig build", has the build commands (`gowin_build.ps1 -Rig`, or `make RIG=1`), and
`rig/WIRING-AND-BRINGUP-PLAN.md` has the wire list.

| File | What it is |
|---|---|
| nd-120 `Verilog/fpga/tang-nano-20k/rig/nd120_rig_card.v` | the model of LOKI's glue chips behind the wires |
| nd-120 `Verilog/fpga/tang-nano-20k/rig/wiredef.json` | the 33 wires: cable number, Tang ball, module GPIO |
| [`design/nd120_tang20k_rig.cst`](design/nd120_tang20k_rig.cst) | the same balls as Gowin constraints, with the reason for each choice |
| [`design/nd120_tang20k_rig.v`](design/nd120_tang20k_rig.v) | a top module with the latches only and no CPU, for the wires alone |

The wire list, the `.cst` and the module's pins in `src/hal/rp2350-card/nd_bus_pins.h` must agree.

- FPGA: GW2AR-LV18QN88 on the Tang Nano 20K. 27 MHz oscillator on ball 4 (`clk`), reset on button S1,
  ball 88 (`rst_n`, active low).
- The board has 34 signal balls on its headers. That is why the four interrupt lines go over DBUS and one
  strobe, and why the two chain enables (GPIO46, 47) are not wired: with one card there is no chain.

### Order of the first tests

1. **Inputs only:** the module reads the eleven bus lines; on an idle bus all are 0 at the pins.
2. **IOX read:** the module enables one input latch at a time and reads a known word over DBUS.
3. **IOX write:** the module loads the output latches; the FPGA side shows the word.
4. **Interrupt and IDENT, then DMA.**

What to look at in each step: [Testing](TESTING.md) §7.8, step 2.

### Wires

- **220 Ω in series** in each of the eight DBUS wires (cables 18–25): the only wires both ends can drive.
- **2–3 ground wires** between the boards.
- Both boards are 3.3 V: no level shifters. **Never** join a 5 V pin of either board to a signal.

### Pull-ups, open drain and idle levels

The rig has no backplane, so none of ND's bus termination is there, and it is not wanted.
**No ND bus line is shared on a wire.** Each wired-OR line (BAPR, BDRY, BINPUT, BDAP, BREQ)
is split into two one-way wires - `/X_IN` (Tang drives, Pico reads) and `/X_OUT` (Pico
drives, Tang reads) - the same split the card makes between its receiver and its
open-drain driver. Each wire has ONE driver and both ends are push-pull, so nothing can
fight on them. The wired-OR itself (CPU + memory + time-out + this card all pulling one
line) has to happen INSIDE the Tang, with `ND_BUS_TERMINATOR` (nd-120
`Verilog/Shared/support`), and the merged line goes back out on `/X_IN`. The top without a CPU
(`nd120_tang20k_rig.v`) does not: it holds every bus line released and ignores every `i_*_out`.

The wires have no pull-ups: `nd120_tang20k_rig.cst` has `PULL_MODE=NONE` on the rig balls, the card
firmware (`nd_bus_gpio.c`) turns on no pulls, and the only resistors are the 220 Ω in series on DBUS.
What to know about that:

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

**Polarity: the Tang drives every `_IN` wire inverted: idle 0, 1 = asserted.** On the card every bus input reaches its GPIO through a
74LVC14A inverter (U10/U11), and the firmware reads the pins that way: `trig_active()` in `src/bus/nd_bus_gpio.c`,
and the PIO bus engine the same (`src/bus/nd_bus_engine.pio`). That is all eleven inputs:
BAPR, BIOXE, BDAP, BDRY (GPIO20-23), BMEM, BINACK, BMCL, BINPUT, INGRANT, INIDENT
(GPIO33-38) and BERROR (GPIO39). BERROR is taken from a RISING edge at the pin.
In `nd120_tang20k_rig.v` each bus line is a wire `emu_x_n` (bus
level, 1 = released) and each sniff is `o_x = ~emu_x_n`, so an idle bus puts 0 on all eleven
wires.

The other direction is NOT inverted: on the five `_OUT` wires (GPIO41-45) pin LOW = line
asserted, HIGH = released, as on the card (GPIO, 74LVC14, MOSFET). The enables keep their
sense too: `/OE_IN_0..2` and `/BD_OE_BUS` active low, `LE_OUT_0..2` and `LE_INT` rising edge.
`LE_INT` rests HIGH and is pulsed low; the rising edge at the end of the pulse
loads the latch. `LE_OUT_0..2` rest low and are pulsed high.

BERROR~ is port `o_berror`, Tang ball 85, to Pico GPIO39 (`NDB_PIN_BERROR_IN`), cable 32, driven
inverted like the other `_IN` wires (1 = bus error, idle 0).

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

`LE_INT` (ball 30, cable 12) goes to Pico GPIO3. The Olimex module has a fixed 2.2 k pull-up on that
pin. The firmware rests `LE_INT` high too, so a Pico reset makes no edge on the wire. The first power-up still can (the
wire rises with the Pico's supply), and DBUS is not driven then. So, as on the card, **cable 33 carries `/OE_INT` from Pico GPIO40
to ball 80** (pull-up, idle 1). While it is high every BINT is released (and, in nd-120's
card model, CAP_STROBE is held low); `nd_bus_gpio.c` drives it low only after it has
flushed a cleared mask. nd-120 `rig/nd120_rig_card.v` models it and its unit test checks it.

The pull-up that matters on that wire is on the Tang board: ball 80 is the microSD slot's DAT2 and has
a 10 k pull-up to 3.3 V there (R53, Tang Nano 20K schematic), like the card's R11. Against
the RP2350's pull-down during reset (about 50 k) that gives roughly 2.75 V, a valid high,
so no extra resistor is needed on the wire. The Gowin `PULL_MODE=UP` only adds to it. Read
from the schematic, not measured; if the wire reads low while the Pico is in reset, add
10 k from the wire to the Pico's 3.3 V. Like ball 85: a rig top with the CPU in it must not
also place `sd_dat2` on ball 80.
