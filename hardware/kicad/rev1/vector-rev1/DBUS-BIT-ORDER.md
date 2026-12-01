# DBUS bit order — LOKI rev1 (checked 2026-11-28)

Question: can the firmware read or write the 8-bit DBUS (and through it BD0–BD23) as a plain byte,
using the Pico SDK or PIO, **without reversing bits**?

**Answer: yes.** The whole chain is in ascending order with no swaps, and the 8 bits are on 8
consecutive GPIOs.

## Verified chain (from the LOKI netlist and Olimex's own schematic)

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

## How the firmware uses it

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

## One firmware constraint to know about (not a wiring problem)

A PIO block only sees a 32-GPIO window: GPIO0–31 (default) or GPIO16–47 (GPIOBASE = 16).
- The data path is all inside the 0–31 window: DBUS, triggers, OE_IN_0..2 and LE_OUT_0..2 =
  GPIO12–31. One PIO block can therefore read and strobe the latches.
- LE_INT is on GPIO3 since 2026-12-01, so the same block can also write U16 (interrupt mask, CAPTURE).
- BD_OE_BUS (GPIO32), BERROR_IN (39), OE_INT (40) and the bus control outputs (41–45) are outside that
  window. Drive them from the CPU, or from a second PIO block set to GPIOBASE = 16. The RP2350 has
  three PIO blocks, so this works. A GPIOBASE = 16 block cannot see DBUS0–3 (GPIO12–15).
- `gpio_get_all()` returns only GPIO0–31; use `gpio_get_all64()` for 32–47.
