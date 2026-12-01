# LOKI rev1 KiCad vs. design spec — gap analysis (2026-11-27)

Sources: `docs/design/CONTROLLER-DESIGN.md` (architecture, "why"), `docs/design/SCHEMATIC-CAPTURE.md`
(bill-of-pins), `src/hal/rp2350-card/nd_bus_pins.h` (firmware pin authority), `docs/VERIFIED-FACTS.md`,
`docs/design/ND-100-BUS-C-CONNECTOR.md`, README open issues. Compared against the saved rev1 files
(`LOKI.kicad_sch` hierarchy, `LOKI.kicad_pcb`).

## What the card is

ND-100/110/120 backplane peripheral emulator (TAPE-400, floppy DMA, SMD disk; later terminal/HDLC).
Olimex RP2350-PICO2-BB48R socketed module (A2 silicon, E9 erratum) on a 2-layer ~100x100 mm card
with a DIN 41612 3x32 C-connector. BD0-23 is multiplexed through an 8-bit DBUS (GPIO12-19) with
GPIO20-23 trigger sniffs contiguous for a single `IN PINS,12`. Bus side 5 V TTL, active low,
wired-OR control lines with pull-ups on the CPU card/backplane. (ND's 1988 "ND-100-BUS termination"
sheet settles where: on the backplane, at both ends - BD 220/330 Ω, control 180/390 Ω, idle
3.0 V / 3.4 V; a driver sinks about 40 mA per BD line and 50 mA per control line. See
`docs/design/ND-100-BUS-C-CONNECTOR.md`, "Backplane Termination".)

## Target block list (current spec, with stale-doc corrections applied)

| Block | Spec part | Qty | Key nets / pins |
|---|---|---|---|
| Input latches BD0-23 | 74LVC574 @3V3, CLK = buffered BAPR, /OE = GPIO26/27/28 | 3 | Q -> DBUS0-7 |
| Output latches BD0-23 | 74LVC574, CLK = LE_OUT_0/1/2 (GPIO29/30/31), /OE = GND | 3 | D <- DBUS |
| Interrupt latch | 74LVC574, CLK = LE_INT (GPIO3; GPIO39 until 2026-12-01) | 1 | Q0-3 -> /BINT10-13 via open-drain |
| BD output drivers | 74LVT245, DIR = 3V3, /OE = BD_OE_BUS (GPIO32) | 3 | B -> BD0-23 |
| Input sniff | 74LVC14 Schmitt inverter | 2 | BAPR/BIOXE/BDAP/BDRY -> GPIO20-23; BMEM/BINACK/BMCL/BINPUT/INGRANT/INIDENT -> GPIO33-38 |
| Open-drain drive | **74LVC07** (non-inverting; SCHEMATIC-CAPTURE's 74LVC06 is stale) | 1-2 | GPIO41-45 BAPR/BDRY/BINPUT/BDAP/BREQ + 4 BINT from int latch |
| Daisy chain | 74LVC125, /OE = GPIO46 (GRANT), GPIO47 (IDENT) | 1 | INIDENT->OUTIDENT, INGRANT->OUTGRANT |
| Power | Bus 5 V (pins 2/31) + BB48R VBUS Schottky-OR -> VSYS; polyfuse; TVS; BB48R 3V3 powers all logic | | no on-card regulator |
| Pi Zero (optional) | 2x20 header + LTC4412/PMOS ideal diode | | SPI0 GPIO4-7, INT GPIO0/1 |
| Fail-safe pulls | pull-DOWNs 4.7 k (E9): OE_DAISY_*, LE_OUT_*, LE_INT; pull-UPs 10 k: BD_OE_BUS, OE_IN_*, GPIO41-45 drive inputs | | |

## Where rev1 differs

| Area | rev1 today | Spec |
|---|---|---|
| Hierarchy | Sheets BusInputLatch/BusOutput/BusDriveOD unwired, malformed embedded `extends` symbols -> fail to load; instance paths broken | wired, loadable |
| Latches/drivers | 74HCT574 x5, 74LS10, 74HC138, 74HC245 x3, 74LS07 x2 placeholders | LVC574 x7, LVT245 x3, LVC07 |
| DMA / Interrupt sheets | 2x TXS0108E auto-direction translators | doc says avoid TXS0108E; signals go through LVC14/LVC07/latch |
| MCU | U8 placed, no pin connected; labels ID0-23 / IB* not in spec naming | DBUS0-7 + named control GPIOs per nd_bus_pins.h |
| Power | ZuluSCSI-derived: own micro-USB, LM3674 buck set to 5.0 V (out of range), PH1 pin1/pin2 jumper | Schottky OR into BB48R VSYS, no buck |
| DIN pin 1 | net NDGND_EURO5V to jumper, not card GND | ND C-connector pin 1 = GND |
| Pi Zero header, LEDs, MODE jumper, TVS | absent | present (Pi Zero optional) |
| PCB | old TXS0108E design (U1-U4), 190x100 mm, no ground pour | rebuilt from schematic, ~100x100, bottom ground pour |

## Doc conflicts to resolve before capture

1. BB48R EXT1 pin order: `fabrication/gen_bb48.py` + CONTROLLER-DESIGN power section say pin 1 = +3.3 V,
   pin 3 = 3V3_EN; SCHEMATIC-CAPTURE says pin 1 = 3V3_EN, pin 3 = +3.3 V. Verify on the module
   (continuity / Olimex KiCad source) — swapping these feeds 3V3 into the EN pin or vice versa.
2. Open-drain buffer: 74LVC07 (CONTROLLER-DESIGN, firmware, VERIFIED-FACTS) vs 74LVC06 (SCHEMATIC-CAPTURE).
   Polarity and reset-safe pull direction depend on it.
3. /BINT drive: latched via LE_INT (current) vs direct GPIO39/40/2/3 (SCHEMATIC-CAPTURE rows, stale).
4. Pull-down values: SCHEMATIC-CAPTURE 10 k vs E9 requirement <= 8.2 k (use 4.7 k).
5. SCHEMATIC-CAPTURE internal refdes drift (e.g. "U7" used for the 74LVC14 in CLK notes, "U8/U9/U10"
   in J2/J3 tables) vs its own allocation table (U10-U14).
