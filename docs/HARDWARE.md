# LOKI hardware — board rev1

The board: interactive BOM and manufacturing files, the chips and why, the schematic pin list,
connectors, the logic-analyser header, mechanics, open gaps, future card ideas, and the board
sections of the original controller design.

## Board documents

Made 2026-11-28 from `hardware/kicad/rev1/LOKI.kicad_pcb` (routed; both modules on sockets: Olimex on J2 and J3, ESP32-S3 mini on J4 and J5; planes 1 mm inside
the edges; silkscreen text 1.0 mm) with KiCad 9.0.

> **⚠ Do not order from these files yet (2026-11-30).** The schematic has changed after the board below was
> made: the bus drivers were too weak for the backplane's termination and were replaced (control lines and
> BINT10-13 by N-MOSFETs Q1-Q9, BD0-23 by two 74LVT16245B, U14 by a 74AHCT125 on 5V_BUS), BERROR is now read
> on GPIO39 (LE_INT moved to GPIO3), and LED4/R37/J9 and U6/U13 are gone. The PCB, gerbers, placement file and BOM in this folder are
> from **before** that change and must be redone. Details: `docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`.

| Document | What it is |
|---|---|
| [`loki-rev1-ibom.html`](hardware/loki-rev1-ibom.html) | **Interactive HTML BOM**: the board front and back with every part, track and net; click a row to light up its parts, tick off "Sourced" and "Placed". Download it and open it in a browser; GitHub shows only its source. |
| [`hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing) | Gerbers, drill files, placement file and bill of materials for JLCPCB |
| [`docs/HARDWARE.md (was LOKI-MECHANICAL.md)`](HARDWARE.md) | Orientation in the crate, edge distances, routing |
| [`HARDWARE.md (was CHIP-SELECTION.md)`](HARDWARE.md) | Every chip on the board: what it does, why it was chosen, and the alternatives |

![Interactive BOM](hardware/loki-rev1-ibom.png)

## Interactive HTML BOM

Made with the KiCad plugin *Interactive Html BOM* 2.12.0 (`org_openscopeproject_InteractiveHtmlBom`),
run from the command line so that it can be repeated:

```
"C:\Program Files\KiCad\9.0\bin\python.exe" ^
  "%USERPROFILE%\OneDrive\Documents\KiCad\9.0\3rdparty\plugins\org_openscopeproject_InteractiveHtmlBom\generate_interactive_bom.py" ^
  --no-browser --dest-dir <repo>\docs\hardware --name-format loki-rev1-ibom ^
  --include-tracks --include-nets --highlight-pin1 all ^
  --extra-data-file <repo>\hardware\kicad\rev1\vector-rev1\LOKI-manufacturing\LOKI.net ^
  --show-fields "Value,Footprint,MPN,LCSC" --group-fields "Value,Footprint,MPN,LCSC" ^
  --blacklist "LOGO*,MOD*" <repo>\hardware\kicad\rev1\LOKI.kicad_pcb
```

The part numbers are read from the schematic's netlist (`--extra-data-file`); the board's footprints carry
the same numbers. The logo and the two module outlines (MOD1 Olimex, MOD2 ESP32-S3 mini) are left out of
the list.

**github.io:** this folder, and only this folder, is published at
<https://retrocorelabs.github.io/LOKI/> by `.github/workflows/pages.yml` on every push that changes it.
The interactive BOM is at <https://retrocorelabs.github.io/LOKI/loki-rev1-ibom.html>.

## Manufacturing files

Folder `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`:

| File | For |
|---|---|
| `LOKI-gerbers.zip` | The upload for the bare board: 4 copper layers, paste, silkscreen and mask for both sides, the outline, and the two drill files (plated, not plated) |
| `gerbers/` | The same files unzipped, plus a drill map of each drill file |
| `positions.csv` | Placement file in JLCPCB's columns (Designator, Mid X, Mid Y, Layer, Rotation), 95 parts, all on the top side |
| `bom-jlcpcb.csv` | Bill of materials in JLCPCB's columns (Comment, Designator, Footprint, LCSC Part #), 27 rows: the parts that have a row in `positions.csv` |
| `LOKI.net` | The schematic's netlist the lists were made from |
| `design-rules-check.json` | KiCad's check of the board the files were plotted from |

- **Check:** KiCad's design rules check with schematic parity: 0 unconnected, 0 errors, 0 warnings. Both
  planes are filled.
- **Plotted as JLCPCB's KiCad guide asks:** Protel file extensions, soldermask subtracted from the
  silkscreen, Gerber X2, Excellon drill files in mm with absolute origin, plated and unplated holes separate.
- **Against JLCPCB's limits** (multilayer, 1 oz, from `jlcpcb.com/capabilities/pcb-capabilities`, read 2026-11-28):

| Feature | LOKI rev1 | JLCPCB minimum |
|---|---|---|
| Track width | 0.15 mm | 0.09 mm |
| Clearance | 0.15 mm | 0.09 mm |
| Via drill / diameter | 0.35 / 0.6 mm (502 vias) | 0.15 / 0.25 mm; no surcharge from 0.3 mm drill |
| Via ring | 0.125 mm | 0.05 mm |
| Plated pad ring | 0.275 mm (J1) | 0.15 mm |
| Hole to hole | 0.44 mm | 0.2 mm |
| Copper to board edge | 1.0 mm (inner planes, on all four sides) | 0.2 mm |
| Silkscreen text height / line | 1.0 / 0.15 mm (all 123 texts) | 1.0 / 0.15 mm |

  Holes: 502 of 0.35 mm, 217 of 1.0 mm, 2 of 2.85 mm (not plated).

## Before ordering

1. **Order form** (not in the files): 4 layers, 1.6 mm, and the choice of copper weight, surface finish and
   mask colour. The backplane connector is a soldered DIN 41612, so no gold fingers and no bevel.
2. **JLCPCB fits every part except the two modules.** Both modules plug into sockets that JLCPCB solders:
   - **Olimex RP2350-PICO2-BB48R**: **J2** (row EXT1, module pins 1–27) and **J3** (row EXT2, module pins
     28–54), two 1×27 sockets.
   - **LOLIN S3 mini**: **J4** (rows A+B, the side with EN and 3V3) and **J5** (rows C+D, the side with
     VBUS and GND), two 2×8 sockets. The module needs its two 2×8 pin headers soldered on, pins down.
   - Each socket has its own row in the placement file, at the middle of its body, and each pair is one
     line of two in `bom-jlcpcb.csv`. They are through-hole: JLCPCB charges for those separately.
   - The modules themselves (outlines MOD1 and MOD2 on the board) are bought separately and are in no list.
   - **J10**: holes only, no part (J9 is removed in the 2026-11-30 schematic). **J8** (logic analyser header) is fitted; untick it at JLCPCB to
     leave it off.
3. **Rotation and position are not checked against JLCPCB's own part models.** `positions.csv` is KiCad's
   placement with JLCPCB's column names; no correction table is applied. Confirm in JLCPCB's placement
   preview, package by package: SOIC-20W (U1–U9, U16), SOIC-14 (U10–U14), SOT-23-6 (U17, U18), the diodes
   D1, D3, D4, D5, the LEDs LED1–LED4, J6 (placed 0.6 mm off the middle of its pads), J7, J1, J2–J5 and J8.
4. **Stock**, read from JLCPCB's parts list on 2026-11-28: all 27 lines of `bom-jlcpcb.csv` are in stock
   for 5 boards. Stock moves; the order page has the last word. The parts that were short were swapped
   the same day:

   | Part | Was | Now | JLCPCB stock |
   |---|---|---|---|
   | U12 74LVC07A | Nexperia 74LVC07AD,118 (C6049) | TI SN74LVC07ADR (**C7659**) | 2748 |
   | U1–U3, U7–U9, U16 74LVC574A | Nexperia 74LVC574AD,118 (C6097) | TI SN74LVC574ADWR (**C2677739**) | 5410 |
   | J2, J3 socket 1×27 | XKB X6511FV-27-C85D32 (C2883744) | YIXINYING YXY-PM2.54-1X27PIN-DIP-H8.5Y (**C56435451**) | 115 |
   | J6 UART header 1.25 mm | Molex 53261-0471 (C240847) | Megastar ZX-MX1.25-4PWT (**C7430470**) | 57755 |
   | J4, J5 socket 2×8 (new) | – | BOOMELE 2.54-2*8P (**C30734**) | 38228 |

   - Same packages and pinouts, so no footprint changed for U12, the 574s, J2 and J3 (the new 1×27 socket:
     2.54 mm pitch, 8.5 mm high, 0.64 × 0.40 mm pins in our 1.0 mm holes).
   - J6 keeps the Molex PicoBlade 53261-0471 footprint. The Megastar datasheet's layout against it: pitch
     1.25 mm both, signal pads 0.70 × 1.70 mm on our 0.8 × 1.6 mm, mounting pads 1.8 × 2.5 mm inside ours
     along the row and 94 % covered across it. Compared on paper, not test-fitted.
   - Thinnest stock: the 1×27 socket (115, 10 needed) and F2 (C315893: 552, 5 needed).
5. **JLCPCB's own KiCad plugins** (Fabrication Toolkit and JLCPCB Tools are installed for KiCad 9) make the
   same set of files and apply their rotation corrections. They read the LCSC number from the board's
   footprints; every footprint now carries the same number as its symbol.

## J1: the backplane connector

J1 is the HCTL `HC-CZ254-3-32-W-12.89-G0-M` (LCSC C53054908, DIN 41612 type C, 96 pins, male, right-angle,
brass contacts with gold flash, 3 A), chosen 2026-11-28 in place of the TE 5650473-5 (C305950) at under a
third of the price ($1.72 each at LCSC's list price for five, against $6.04 each on JLCPCB's order page).
Its datasheet's recommended board layout against our footprint `DIN41612_R_3x32_Male_Horizontal_THT`:

| Dimension | HCTL datasheet | LOKI footprint |
|---|---|---|
| Pin pitch along the rows | 2.54 mm | 2.54 mm |
| Row a – b – c | 2.54 mm each, 5.08 mm a to c | 2.54 mm each |
| First to last pin, 2.54 × 31 | 78.74 mm | 78.74 mm |
| Mounting holes apart, 2.54 × 32 + 7.62 | 88.90 mm | 88.90 mm |
| Mounting hole to row a | 2.55 mm | 2.54 mm |
| Mounting hole to pin 1, along the rows | 5.08 mm | 5.08 mm |
| Pin hole | Ø 1.0 mm | 1.0 mm |
| Mounting hole | Ø 2.8 mm | 2.85 mm |
| Row nearest the board edge | a | A |
| Pin 1 end, seen from the component side with the edge on the right | top | top (pin 1 at y 60.60) |

- The datasheet does not dimension where the board edge may be. Scaled from its side view, the body's step
  is about 2.95 mm beyond the mounting holes; LOKI's edge is 2.76 mm beyond them, so the board stops about
  0.2 mm short of the step. That figure is read off the drawing, not a stated dimension.
- Not checked: the length and shape of the mating pins against the ND backplane's sockets. Both parts claim
  DIN 41612; try one connector in the backplane before soldering the rest.

## LOKI rev1 — the chips, why each was chosen, and the options

*(Was `docs/hardware/CHIP-SELECTION.md`.)*

Every active part on the LOKI rev1 schematic (`hardware/kicad/rev1`, state of 2026-11-30): what it
does, why this part, the numbers that decided it, and what else could do the job. Passive parts,
connectors and LEDs are not covered.

- The bus drive changes of 2026-11-30 are argued in detail, with sources, in
  [`docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`](BUS-INTERFACE-HW.md). This document summarises them.
- **"Datasheet"** after a number means it was read from the maker's datasheet during the review
  (every chip in sections 1–11 was checked on 2026-11-30; the datasheet and revision are named
  above each table);
  everything else is stated as general knowledge of the part family and should be checked before it
  is relied on.
- **In KiCad:** every chip symbol (and the module sockets J2–J5) carries the same figures in hidden fields:
  `Ratings` (the key datasheet limits, with the datasheet revision), `Chip_Doc` (the section here) and a
  corrected `Datasheet` link; J2–J5 also have `Chip_Datasheet` for the RP2350 / ESP32-S3. Open a symbol's
  properties (E) to see them.
- **Stock** is JLCPCB's parts list on the date given, for 5 boards. It moves; the order page decides.
- **Drop-in** = same footprint and pinout, only the part number changes. **Redesign** = schematic and
  board change.

The ND-100 bus facts everything below is measured against:

| What | Value | Source |
|---|---|---|
| Logic levels | "1" (asserted) 0–0.5 V, "0" 2.4–5.0 V, TTL margins, hysteresis recommended, ≤ 0.8 mA input load per slot | ND-06.016.01 App. F p213 |
| Control line, as seen by a driver | 61.6 Ω to 3.42 V → 49 mA at 0.4 V, 56 mA at 0 V | ND bus termination sheet, 1988 |
| BD line, as seen by a driver | 66 Ω to 3.0 V → 38 mA at 0.5 V | same |
| Lines on +5 V standby | BREF, BDRY, BINACK, BMCL, BMEM, BMINH sit at 3.4 V while main +5 V (and LOKI) is off | same |

---

### Summary

| Ref | Function | Part (maker) | LCSC | Package | Supply |
|---|---|---|---|---|---|
| J2, J3 + module | MCU: RP2350B module, plugged into two 1×27 sockets | Olimex RP2350-PICO2-BB48R | (module bought separately) | module | 5 V in, own 3.3 V |
| J4, J5 + module | Wi-Fi companion, plugged into two 2×8 sockets | WEMOS/LOLIN S3 mini (ESP32-S3) | (module bought separately) | module | 5 V in, own 3.3 V |
| U1–U3 | BD0–23 input latches | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U7–U9 | BD0–23 output latches | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U16 | BINT10–13 interrupt-mask latch | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U4, U5 | BD0–23 bus drivers | Nexperia 74LVT16245BDGG,118 | C458772 | TSSOP-48 | +3V3 |
| U10, U11 | Bus receivers (Schmitt inverters) | Nexperia 74LVC14AD,118 | C6065 | SOIC-14 | +3V3 |
| U12 | Gate driver for Q1–Q5 | Nexperia 74LVC14AD,118 | C6065 | SOIC-14 | +3V3 |
| Q1–Q9 | Open-drain drivers: BAPR, BDRY, BINPUT, BDAP, BREQ, BINT10–13 | Diodes DMG1012T-7 | C20512 | SOT-523 | – |
| U19 | Latch clock gate: BAPR_IN XOR CAP_STROBE | Nexperia 74LVC1G86GW,125 | C12513 | SOT-353 | +3V3 |
| U14 | IDENT/GRANT daisy-chain pass-through | TI SN74AHCT125DR | C155176 | SOIC-14 | 5V_BUS |
| U17 | ESD protection, J6 UART | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| U18 | ESD protection, J7 Qwiic | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| D1 | Bus 5 V → 5V_LOCAL, blocks back-feed into the backplane | MDD SS34 | C8678 | SMA | – |
| D4 | 5V_LOCAL → S3 mini VBUS, blocks back-feed from the S3's USB | MDD SS34 | C8678 | SMA | – |
| D5 | 5V_LOCAL → J6 pin 1 (UART 5 V out), blocks back-feed from the cable | MDD SS34 | C8678 | SMA | – |
| D3 | Surge/ESD clamp on 5V_LOCAL | MDD SMBJ5.0A | C113974 | SMB | – |

---

### 1. MCU module — Olimex RP2350-PICO2-BB48R (on J2/J3)

**Does:** runs the ND bus protocol (PIO state machines), the device emulation and the storage.

**Why this one**
- **RP2350B: 48 GPIO.** LOKI uses 42 of them, and the module itself takes 6 (PSRAM CS, SD card ×4,
  user LED). The RP2350A (Pico 2) has 30 GPIO — not enough.
- **PIO** gives cycle-exact bus timing in hardware, which is what the asynchronous ND handshake needs.
- On the module already: 16 MB flash, **8 MB PSRAM**, microSD slot, USB-C, buttons, industrial
  temperature grade.
- **Socketed:** JLCPCB does not have to place an RP2350 and its support parts, and the module can be
  replaced. Two 1×27 2.54 mm sockets (J2/J3, YIXINYING YXY-PM2.54-1X27PIN-DIP-H8.5Y, C56435451).

Datasheet numbers (Raspberry Pi RP2350 datasheet, release 9, §14.9 tables 1680–1684 and appendix C)
and what they mean on LOKI. The module (flash, PSRAM, 3.3 V regulator) is Olimex's; LOKI only sees the
RP2350's pins and the module's 3.3 V output.

| Rating | Value | On LOKI |
|---|---|---|
| IOVDD | 3.63 V abs. max. | the module's own 3.3 V regulator; LOKI's +3V3 logic runs from the same rail, so the RP2350 and the latches/receivers power up together |
| Pin voltage, fault-tolerant (FT) pins, GPIO0–39 | 5.5 V abs. max. **only while IOVDD is 3.3 V**; 3.63 V with IOVDD = 0 ("very little current flows") | no GPIO sees 5 V: every bus line reaches the RP2350 through U10/U11 or the 74LVC574A latches, all on 3.3 V. Matters only for the S3 link when one module is powered and the other is not (R31/R32 470 Ω, R30 1 k in series) |
| Pin voltage, standard pins (GPIO40–47, the ADC pins) | −0.5 to IOVDD + 0.5 V | LOKI uses them only as outputs into 3.3 V logic: OE_INT_n (U16), BAPR/BDRY/BINPUT/BDAP/BREQ_OUT (U12), the two U14 /OE inputs |
| VIH / VIL at IOVDD 3.3 V | ≥ 2.0 V / ≤ 0.8 V; hysteresis ≥ 0.2 V with the Schmitt trigger on | inputs come from push-pull LVC outputs (≥ VCC − 0.2 V / ≤ 0.2 V at light load): wide margin |
| Input leakage | ≤ 1 µA | |
| Output | VOH ≥ 2.62 V, VOL ≤ 0.5 V at the selected drive (2/4/8/12 mA; default 4 mA) | loads are CMOS inputs plus the 10 k pull-ups on the OE/strobe lines (0.33 mA) |
| Total GPIO current | 100 mA sourced and 100 mA sunk, all pins together | far under; the heartbeat LED is the module's own (GPIO25) |
| Internal pull-up / pull-down | 32–86 kΩ / 36–113 kΩ | too weak to hold power-up states on their own: LOKI uses 10 k external pull-ups on every enable |
| ESD | HBM 2 kV (FT pins 4 kV), CDM 500 V | handling only; no GPIO goes to a connector directly |
| Ambient temperature | −40 to 85 °C | |
| Erratum RP2350-E9 (A2 stepping) | "increased leakage current on Bank 0 GPIO when pad input is enabled"; fixed from A3 | a pin held only by the internal pull-down can float up. LOKI's inputs are driven push-pull; DBUS (GPIO12–19) floats between transfers, so firmware must not rely on internal pull-downs there. Check the stepping printed on the module's chip |

**Options**

| Option | For | Against |
|---|---|---|
| Bare RP2350B (QFN-80) on the board, assembled by JLCPCB | Lowest height and cost per board; no sockets | Flash, PSRAM, crystal, 1.1 V regulator, USB and SD to design and route; the project already has `RP2350_80QFN_minimal` footprints |
| Pimoroni PGA2350 (RP2350B + flash + PSRAM on a small PGA module) | Much smaller than the BB48R | Different footprint and pin map; check its PSRAM/flash sizes and availability |
| Raspberry Pi Pico 2 / Pico 2 W | Cheap, everywhere | RP2350A, 30 GPIO — does not fit the 42-pin map |
| FPGA (e.g. the Tang Nano used for the rig) | Bus logic in gates, could absorb all the latches | Different toolchain; the firmware model is built around the RP2350 |

---

### 2. Companion module — WEMOS/LOLIN S3 mini (on J4/J5)

**Does:** Wi-Fi/Bluetooth link and the host-side services; talks to the RP2350 over SPI (plus INT,
reset on GPIO2), has the J6 UART and J7 Qwiic connectors.

**Why this one**
- **ESP32-S3**, the same chip and module as the HDLC gateway project, so firmware and tools carry over.
- Small (34 × 25 mm), USB-C on board, its own 3.3 V regulator, cheap and widely sold.
- **Socketed** on two 2×8 2.54 mm sockets (J4/J5, BOOMELE 2.54-2*8P, C30734): JLCPCB fits the sockets,
  the module is plugged in.

Datasheet numbers (Espressif ESP32-S3 Series Datasheet v2.2, §5.1–5.4) and what they mean on LOKI.
LOKI connects to the S3 mini's pins, so these are the chip's limits; the LOLIN board adds its regulator
and USB.

| Rating | Value | On LOKI |
|---|---|---|
| Supply pins | −0.3 to 3.6 V abs. max., 3.0–3.6 V recommended; supply should deliver ≥ 500 mA | the S3 mini's own regulator from its VBUS (5V_LOCAL through D4, or its USB) |
| Input voltage | VIH ≥ 0.75 × VDD (2.48 V) up to **VDD + 0.3 V (3.6 V)**; VIL ≤ 0.25 × VDD (0.83 V) | **not 5 V tolerant**: nothing from the ND bus reaches the S3. Its inputs come from the RP2350 (3.3 V) and from J6/J7 through U17/U18 and R33/R34 |
| Input current | ≤ 50 nA | |
| Output | VOH ≥ 0.8 × VDD, VOL ≤ 0.1 × VDD (light load); typ. 40 mA source at 2.64 V, 28 mA sink at 0.495 V (drive setting 3) | MISO and INT_FROM_ESP go to the RP2350 through R31/R32 (470 Ω): with the RP2350 unpowered, at most 3.3 V / 470 Ω ≈ 7 mA into its pin |
| Cumulative I/O current | 1 500 mA (abs. max.) | far under |
| Internal pull-up / pull-down | typ. 45 kΩ | EN is driven by RP2350 GPIO2 through R30 (1 k); the S3 mini has its own EN pull-up and capacitor |
| Strapping | GPIO0 and GPIO46 select boot mode at reset (GPIO0 high = normal SPI boot) | keep GPIO0 free of anything that pulls it low at reset |

**Options**

| Option | For | Against |
|---|---|---|
| ESP32-S3-WROOM-1 / MINI-1 module soldered by JLCPCB | No sockets, lower profile, one less hand-assembled part | USB, boot/reset circuit and antenna keep-out to design; JLCPCB stock of the module to check |
| Seeed XIAO ESP32-S3 | Smaller | Fewer pins; castellated, different footprint |
| ESP32-C3 / C6 mini boards | Cheaper; C6 has Wi-Fi 6 | Fewer GPIO, slower; different firmware target from the HDLC gateway |
| No companion | Fewer parts, no 5 V back-feed questions | Loses network/host access |

---

### 3. Latches — 74LVC574A (U1–U3 in, U7–U9 out, U16 interrupt mask)

**Does:**
- **U1–U3:** capture BD0–23 on the rising edge of BAPR_IN (from U10A) and put one byte at a time on
  the shared 8-bit DBUS (GPIO12–19), selected by OE_IN_0..2_n.
- **U7–U9:** are loaded byte by byte from DBUS (LE_OUT_0..2) and hold the 24-bit word that U4/U5
  drive onto BD.
- **U16:** holds the 4-bit BINT10–13 mask (LE_INT); its /OE (OE_INT_n, 10 k pull-up) keeps the outputs
  Hi-Z at power-up, and R17–R20 hold the MOSFET gates low.

**Why this part**
- The whole design moves 24-bit bus words over 8 GPIO lines; edge-triggered octal registers with
  3-state outputs are the textbook way and keep the pin count at 42.
- LVC at 3.3 V: inputs accept 5 V (the BD lines are 5 V TTL levels), outputs at 3.3 V straight into
  the RP2350.
- Flow-through pinout (D on one side, Q on the other) routes cleanly.
- **TI SN74LVC574ADWR** instead of Nexperia 74LVC574AD (C6097) because Nexperia stock was short
  (2026-11-28: 20 of the 35 needed; TI 5 410).

Datasheet numbers (TI SCAS301R) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Input voltage | −0.5 to 6.5 V abs. max., 0–5.5 V recommended, at any VCC | BD lines rest at 3.0 V and are driven to TTL highs: inside |
| Input leakage II | ±5 µA (VI = 5.5 V or GND, VCC 3.6 V) | U1–U3 load each BD line with ≤ 5 µA, ND allows 0.8 mA per slot |
| Power-off leakage Ioff | ±10 µA (VCC = 0, VI or VO = 5.5 V); "Ioff supports partial power-down" | U1–U3 tolerate bus voltage with LOKI off |
| Output | 24 mA at VOL ≤ 0.55 V / VOH ≥ 2.2 V (VCC 3 V) | Loads are only RP2350 inputs, LVT16245 inputs and the U16 → MOSFET gates with 10 k pull-downs (0.33 mA) |
| Current through VCC or GND | ±100 mA continuous | far above the loads above |
| Timing at 3.3 V | setup 2 ns, hold 2 ns, CLK→Q ≤ 7 ns, OE→Q ≤ 7.5 ns, fmax 150 MHz | The CPU holds the address about 50 ns after BAPR (ND-06.016.01 III-2-8), well over the 2 ns hold plus U10A's delay in the clock path |
| Supply | 1.65–3.6 V operating | +3V3 |

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVC574AD,118 (C6097), onsemi/Diodes 74LVC574A | Drop-in | Same part from another maker; pick by stock |
| 74LVC374A | Redesign (pinout) | Same function, older non-flow-through pinout |
| 74LVC16374 (16-bit, TSSOP-48) | Redesign | 7 chips → about 4; finer pitch |
| 74LVC573A (transparent latch) | Redesign | Works only if the latch-enable timing is held exactly; edge-triggered is more forgiving |
| 74LVC646 (registered transceiver) | Redesign | Input and output registers and the bus driver in one chip (6–9 chips → 3); drive strength must then meet the bus (see §4) |
| CPLD/FPGA | Redesign | All latches and drivers' logic in one part; bus drive still needs external parts |

---

### 4. BD bus drivers — Nexperia 74LVT16245B (U4 BD0–15, U5 BD16–23)

**Does:** drives BD0–23 from the output latches, direction fixed A→B, enabled by BD_OE_BUS_n
(10 k pull-up = off at power-up).

**Why this part** (datasheet, Nexperia Rev. 14)
- **Strength:** VOL ≤ 0.5 V at 32 mA, ≤ 0.55 V at 64 mA (VCC 3.0 V). A BD line needs 38 mA at
  0.5 V; worst case ≈ 0.51 V, typical ≈ 0.32 V. ND's own 3207 uses 74S240, guaranteed 0.55 V at 64 mA.
- **Ground current:** 8 GND pins for 16 outputs (≈ 75 mA per pin with all lines low). An octal part
  has one GND pin; onsemi's 74LVT245 sheet limits that to ±128 mA, and 8 × 38 mA = 302 mA.
- **5 V safe and off when it should be:** pins tolerate 5.5 V (7 V abs. max.), IOFF ±100 µA at
  VCC = 0, power-up 3-state.
- No bus hold (the B version, not LVTH), so the receive side does not eat into the 0.8 mA per slot.
- **Limit to respect:** 32 mA continuous, 64 mA only at ≤ 50 % duty — BD is driven only during
  LOKI's own cycles.
- Stock 2026-11-30: 2 074 (C458772).

Datasheet numbers (Nexperia 74LVT16245B Rev. 14) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 2.7–3.6 V operating | +3V3 |
| Input / output voltage | −0.5 to 7 V abs. max. (outputs in Hi-Z or off) | BD lines rest at 3.0 V, other cards drive them to TTL highs up to 5 V |
| VIH / VIL | ≥ 2.0 V / ≤ 0.8 V | A side is fed by the 74LVC574A latches (3.3 V) |
| Output low | VOL ≤ 0.5 V at 32 mA (typ. 0.3 V), ≤ 0.55 V at 64 mA (typ. 0.4 V), VCC 3.0 V | a BD line needs 38 mA at 0.5 V: worst case ≈ 0.51 V, typical ≈ 0.32 V, inside ND's 0–0.5 V |
| Output current, recommended | IOL 32 mA continuous; 64 mA at ≤ 50 % duty and ≥ 1 kHz; IOH −32 mA (VOH ≥ 2.0 V) | 38 mA only while LOKI drives its own cycle: well under 50 % duty |
| Output current, abs. max. | 128 mA low, −64 mA high per pin | 38 mA per line |
| Ground pins | 8 GND, 4 VCC for 16 outputs | U4 with all 16 lines low: 16 × 38 mA = 608 mA, ≈ 76 mA per GND pin |
| Power | Ptot 500 mW (TSSOP-48) | U4 with all 16 lines low: 16 × 38 mA × 0.51 V ≈ 0.31 W, only for the length of a cycle |
| Power-off leakage | IOFF ±100 µA (VCC = 0, pins 0–4.5 V) | with LOKI off, at most 0.1 mA per BD line against ND's 0.8 mA per slot |
| Power-up | outputs 3-state while VCC ramps | plus /OE pulled up (10 k): no glitch onto BD at power-up |
| Bus hold | none on the 74LVT16245B (the LVTH version has it: 75 µA hold, 500 µA overdrive) | the receive side does not load BD |
| Propagation delay | A→B 1.0–3.3 ns, /OE→B (enable) ≤ 4.5 ns at 3.0–3.6 V | negligible next to the ~40 ns BD set-up ND's CPU needs |

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVTH16245B (C549074) | Drop-in | Bus hold adds up to 500 µA per line; works, uses most of the 0.8 mA load budget |
| TI SN74LVTH16245A (C44028) | Drop-in | Same family, bus hold, small stock |
| 3 × 74LVT245 (SOIC-20) | Redesign | One GND pin per 8 lines: over onsemi's 128 mA rating (TI gives no figure) |
| 74LVC245A / 74LVC16245 | – | 24 mA at 0.55 V: too weak (this was rev1's original part) |
| 74ABT16245 on 5 V | Redesign | Same 64 mA class; needs a 5 V domain and its /OE must be held off while 3.3 V is still rising |
| 74F244 / 74S240 on 5 V (ND's own choice) | Redesign | 64 mA; 5 V domain, TTL input currents from 3.3 V logic |

---

### 5. Bus receivers — Nexperia 74LVC14A (U10, U11)

**Does:** Schmitt-trigger inverters from the bus (BAPR, BIOXE, BDAP, BDRY, BMEM, BINACK, BMCL,
BINPUT, INGRANT, INIDENT, BERROR) to the RP2350. Inverting, so every `_IN` GPIO is **active high**.
U10A's output also clocks the input latches.

**Why this part**
- **Hysteresis**, which ND recommends for bus inputs (ND-06.016.01 App. F).
- Inputs rated −0.5 to +6.5 V with no supply condition (datasheet, Nexperia), so 5 V bus levels and
  the 3.4 V standby-terminated lines while LOKI is off do not exceed the rating.
- Input leakage ±5 µA (datasheet): nothing against the 0.8 mA per slot.
- Fast (a few ns), so the input latches see BAPR promptly.

Datasheet numbers (Nexperia 74LVC14A Rev. 11, February 2024) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 1.65–3.6 V | +3V3 |
| Input voltage | −0.5 to 6.5 V abs. max., 0–5.5 V recommended, no VCC condition | 5 V bus highs and the 3.4 V standby-terminated lines with LOKI off: inside |
| Thresholds at VCC 3.0–3.6 V | VT+ 1.2–2.0 V, VT− 0.8–1.5 V, hysteresis 0.3–1.2 V | ND "0" ≥ 2.4 V is above the highest VT+ (2.0 V); ND "1" ≤ 0.5 V is below the lowest VT− (0.8 V). At least 0.3 V of noise is rejected |
| Input leakage | ±5 µA | against ND's 0.8 mA per slot |
| Power-off leakage | **not specified** | the known gap above |
| Output | VOH ≥ VCC − 0.2 V at 100 µA, ≥ 2.2 V at −24 mA; VOL ≤ 0.2 V at 100 µA, ≤ 0.55 V at 24 mA (VCC 3.0 V) | loads are RP2350 inputs and the latch clock: CMOS |
| Propagation delay | 1.0–6.4 ns (typ. 3.2 ns) at 3.0–3.6 V | BAPR → latch clock within 6.4 ns; the CPU holds the address ~50 ns after BAPR |
| Abs. max. currents | ±50 mA per output, 100 mA through VCC or GND, Ptot 500 mW (SO14) | far under |

**Known gap:** neither Nexperia nor TI (which removed the claim) specifies a power-off leakage (IOFF)
for the 74LVC14A. Accepted 2026-11-30.

**Options**

| Option | Kind | For / against |
|---|---|---|
| TI SN74LVC14ADR (C133541) | Drop-in | Second source, 53 520 in stock |
| TI SN74LV14A (C475503) | Drop-in | IOFF ≤ 5 µA specified; but VT+ up to 2.31 V at 3.3 V against ND's 2.4 V minimum high, and tpd ≤ 16 ns |
| 74LVC1G14 / 2G14 singles | Redesign | Place each receiver at its pin; more parts |
| 74LVC244 / 74LVC245 as receivers | Redesign | No hysteresis, non-inverting |
| TXS0108E / TXB0108 auto-direction translators | – | Not for this bus: their one-shot edge accelerators and weak drive fight the 61 Ω terminations |

---

### 6. Gate driver — Nexperia 74LVC14A (U12)

**Does:** inverts GPIO41–45 (BAPR_OUT … BREQ_OUT) and drives the gates of Q1–Q5.

**Why this part**
- The inversion keeps the firmware polarity of the old 74LVC07 design: GPIO LOW = line asserted;
  during boot the 10 k pull-ups (R12–R16) hold the inputs high, so the gates are low.
- Push-pull 3.3 V output (≥ 3.1 V at light load) is above the 2.5 V at which the MOSFET's
  on-resistance is specified.
- Same pinout and footprint as the 74LVC07A it replaced, and the same part as U10/U11: one BOM line.

Datasheet numbers (Nexperia 74LVC14A Rev. 11; Diodes DMG1012T DS31783) and what they mean here:

| Rating | Value | On LOKI |
|---|---|---|
| Output high | ≥ VCC − 0.2 V at 100 µA (≥ 3.1 V at 3.3 V) | gate load: R38–R42 100 k (33 µA) plus the gate charge; VGS ≥ 3.1 V against the 2.5 V at which RDS(on) ≤ 0.5 Ω is specified, and well under the MOSFET's ±6 V VGS limit |
| Output low | ≤ 0.2 V at 100 µA | below the MOSFET's lowest VGS(th) of 0.5 V: off |
| Input thresholds | VT+ ≤ 2.0 V, VT− ≥ 0.8 V | driven by RP2350 GPIO41–45 (VOH ≥ 2.62 V, VOL ≤ 0.5 V) |
| Propagation delay | ≤ 6.4 ns | plus ~5 + 7 ns MOSFET turn-on |
| Gate charging | DMG1012T Qg 0.74 nC | at the rated 24 mA: 0.74 nC / 24 mA ≈ 31 ns at most; less in practice |

**Options:** 74LVC04A (inverter without hysteresis, also drop-in); drive the gates straight from the
RP2350 (one chip less, but inverted firmware polarity and the boot state then rests on the gate
pull-downs alone).

---

### 7. Open-drain bus drivers — Diodes DMG1012T (Q1–Q9)

**Does:** pulls BAPR, BDRY, BINPUT, BDAP, BREQ (Q1–Q5, gates from U12) and BINT10–13 (Q6–Q9, gates
from U16) low; releases them to the backplane terminations otherwise. BMEM has no driver: only the
CPU's bus control unit drives it, LOKI reads it.

**Why this part** (datasheet DS31783)
- RDS(on) ≤ 0.5 Ω at VGS 2.5 V → **VOL ≤ 28 mV** at the worst-case 55 mA. The requirement is 0.5 V.
- VDSS 20 V, ID 0.63 A continuous, IDSS ≤ 100 nA: nothing flows when off, also with LOKI unpowered.
- Small gate (Ciss 61 pF, Qg 0.74 nC), so a logic gate drives it directly. Typical switching at
  4.5 V/10 Ω: on 5 + 7 ns, off 27 + 12 ns. Release (~40 ns) is slower than the old buffer; ND gives
  no limit.
- No shared ground pin: each MOSFET has its own source to the plane.
- Stock 2026-11-30: 14 350 (C20512).

Datasheet numbers (Diodes DMG1012T, DS31783 Rev. 8-2) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| VDSS | 20 V | drain sees at most the 5 V termination rail |
| VGSS | ±6 V | gate driven 0–3.3 V |
| ID continuous | 0.63 A at 25 °C, 0.45 A at 85 °C; IDM 3 A pulsed | worst case 56 mA (control line pulled to 0 V) |
| PD / RθJA | 0.28 W / 452 °C/W | 55 mA × 55 mA × 0.5 Ω ≈ 1.5 mW → under 1 °C rise |
| VGS(th) | 0.5–1.0 V | gate pull-downs (R38–R42 100 k, R17–R20 10 k) hold it at 0 V: off |
| RDS(on) | ≤ 0.4 Ω at VGS 4.5 V, ≤ 0.5 Ω at 2.5 V, ≤ 0.7 Ω at 1.8 V | at VGS ≥ 3.1 V: VOL ≤ 55 mA × 0.5 Ω ≈ 28 mV, against ND's 0.5 V |
| IDSS (off) | ≤ 100 nA at 20 V | no load on the line when released, also with LOKI unpowered |
| IGSS | ±1 µA | |
| Capacitance | Ciss 61 pF, Coss 9.7 pF, Crss 5.4 pF | Coss adds ~10 pF per bus line |
| Gate charge | Qg 0.74 nC | |
| Switching (4.5 V, 10 Ω test) | td(on) 5.1 ns, tr 7.4 ns, td(off) 26.7 ns, tf 12.3 ns | release ≈ 40 ns, then the line rises through the terminations |
| ESD (gate) | 2 kV HBM | the gates are on-board only |
| Pinout (SOT-523) | 1 G, 2 S, 3 D | matches the footprint used |

**Options**

| Option | Kind | For / against |
|---|---|---|
| DMG1012UW (SOT-323, same die) | Redesign (footprint) | Bigger pads, easier by hand |
| Other SOT-523 logic-level N-MOSFETs (FS1012ET, HXY1012CI, KUU DMG1012T-7) | Drop-in | Second sources; check their RDS(on) at 2.5 V |
| BSS138 / 2N7002 | Drop-in at SOT-23 | Several ohms on-resistance at 3.3 V gate: VOL of a few hundred mV; check the specific datasheet |
| AO3400A-class (tens of mΩ) | Redesign | Very low VOL but Qg several nC: slow edges from a logic gate |
| Dual MOSFET (DMN2004DMK, SOT-26) | Redesign | Half the parts; small stock (133) |
| 74F38 / 7438 open collector on 5 V | Redesign | 64 mA at 0.5 V, but TTL inputs float high = bus asserted whenever the 3.3 V side is off or booting; 5 V domain; 3 chips |
| 74LVC07A / 74LVC06A (rev1 original) | – | 24 mA at 0.55 V: too weak |
| ULN2003LV / TPL7407L low-side arrays | – | Slow (relay drivers) and their clamp diodes go to a supply pin |

---

### 8. Daisy-chain pass-through — TI SN74AHCT125 (U14)

**Does:** passes INIDENT → OUTIDENT and INGRANT → OUTGRANT; the RP2350 breaks the chain (/OE high)
to answer an IDENT or take a DMA grant itself. R1/R2 (4.7 k to GND) hold /OE low = pass.

**Why this part** (datasheet)
- On **5V_BUS**: outputs swing to 5 V, so R23/R24 and a downstream card's 1 k pull-up (the 3207 has
  one) no longer feed current into LOKI's 3.3 V rail.
- TTL inputs (VIH 2.0 V), so the RP2350's 3.3 V /OE signals work.
- Powered from the backplane: the chains pass even with F1 open, the RP2350 not booted or the Olimex
  unplugged. ND: an empty slot breaks both chains.
- VCC 4.5–5.5 V, so it cannot run from 5V_LOCAL (behind D1's drop); IOL/IOH 8 mA, VOL ≤ 0.44 V.
- Same pinout and footprint as the 74LVC125A it replaced. Stock 2026-11-30: 5 259.

Datasheet numbers (TI SN74AHCT125) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 4.5–5.5 V operating, 7 V abs. max. | 5V_BUS (backplane +5 V before F1/D1) |
| Input voltage | −0.5 to 7 V abs. max., 0–5.5 V recommended; II ±1 µA, also specified at VCC = 0 | INIDENT/INGRANT from the bus (R43/R44 1 k to 5V_BUS), /OE from the RP2350 at 3.3 V |
| VIH / VIL | ≥ 2.0 V / ≤ 0.8 V (TTL) | the RP2350's 3.3 V /OE drive is a valid high |
| Extra supply current, input at 3.4 V | ΔICC ≤ 1.5 mA per input | a 3.3 V /OE high costs about 1.5 mA from 5V_BUS: negligible |
| Output | VOH ≥ 3.8 V at −8 mA, VOL ≤ 0.44 V at 8 mA (VCC 4.5 V); ±25 mA abs. max. | sinking R23/R24 (10 k, 0.5 mA) plus a downstream 1 k pull-up (5 mA) = 5.5 mA: VOL ≤ 0.44 V, inside ND's 0.5 V |
| Output voltage | −0.5 to VCC + 0.5 V abs. max.; no Ioff | outputs never see more than 5V_BUS; the chip is powered whenever the backplane is |
| Hi-Z leakage | IOZ ±2.5 µA | |
| Supply current | ICC ≤ 20 µA static | |
| Propagation delay | A→Y ≤ 8.5 ns (50 pF), /OE enable ≤ 8 ns, disable ≤ 10 ns | added to the chain once per LOKI card; ND gives no limit, the 3207 uses one S/F gate (~5 ns) |

**Options**

| Option | Kind | For / against |
|---|---|---|
| 74LVC125A on 3.3 V (rev1 original) | – | Up to 1.7 mA back-feed into 3.3 V from a downstream pull-up |
| 74HCT125 on 5 V | Drop-in | Slower, 4 mA |
| SN74LV4T125 (1.6–5.5 V, translating inputs) | Redesign (TSSOP at JLCPCB) | Its outputs in Hi-Z are rated only to 4.6 V: R23/R24 to 5 V exceed that |
| 74AHCT1G125 singles | Redesign | One per chain, placed at J1 |
| Bus switch / relay that conducts unpowered | Redesign | Would keep the chain closed even with the crate's LOKI dead; not needed since U14 runs on backplane power |

---

### 9. ESD protection — ST USBLC6-2SC6 (U17 on J6 UART, U18 on J7 Qwiic)

**Does:** clamps the two signal lines of each cable connector to its supply and ground.

**Why this part:** a two-line TVS array with a rail clamp in SOT-23-6, a JLCPCB stock part, the usual
choice for lines that leave the board on a cable.

Datasheet numbers (ST DS4260 Rev 7) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| ESD | IEC 61000-4-2 level 4: 8 kV contact, 15 kV air | cable plugged in by hand |
| Stand-off VRM / leakage IRM | 5.25 V / ≤ 150 nA | U17's VBUS pin is on UART_5V (5V_LOCAL behind D5, about 4.3–4.6 V); U18's on ESP_3V3: both under 5.25 V |
| Breakdown VBUS–GND | ≥ 6 V at 1 mA | |
| Clamping VCL, I/O to GND | ≤ 12 V at 1 A, ≤ 17 V at 5 A (8/20 µs) | the ESP32-S3 pins are also behind R33/R34 (1 k) on the UART |
| Capacitance I/O–GND | 2.5 typ / 3.5 pF max | negligible at UART and I²C speeds |
| Forward voltage | ≤ 1.1 V at 10 mA | an I/O line is clamped to about VBUS + 1.1 V |

Note: the I/O lines clamp to the VBUS pin, so a signal can never rise above that rail: on U17 the UART
lines are 3.3 V signals against a ~4.5 V rail, on U18 the Qwiic lines against 3.3 V. Both are as intended.

**Options:** TI TPD2E2U06, Nexperia PESD-series dual diodes, Littelfuse SP0502; or series resistors
only (R33/R34 are already in the UART lines).

---

### 10. Power diodes — MDD SS34 (D1, D4, D5) and SMBJ5.0A (D3)

**Does:**
- **D1:** 5V_BUS → F1 → D1 → 5V_LOCAL. When the Olimex is powered from its own USB, nothing flows back
  into the backplane.
- **D4:** 5V_LOCAL → the S3 mini's VBUS (J5 D8). The S3's own USB cannot feed LOKI.
- **D5:** 5V_LOCAL → F2 → D5 → J6 pin 1 (5 V for a UART device). A powered cable cannot feed LOKI.
- **D3:** TVS clamp on 5V_LOCAL against surges and ESD from the backplane.

**Why these parts:** SS34 is a 3 A / 40 V Schottky in SMA, far above the currents here, a JLCPCB
basic-library part. SMBJ5.0A is the standard 5 V-standoff TVS in SMB.

SS34 datasheet numbers (MDD SS32 thru SS3200, Rev 2024A5) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Reverse voltage VRRM / VDC | 40 V | the highest reverse voltage here is ~5 V |
| Average forward current | 3.0 A | D1 carries the whole card (the 5 V path is sized for 1 A, F1 holds 2 A) |
| Forward voltage | ≤ 0.55 V at 3.0 A (SS32–SS34) | at the card's ≤ 1 A, roughly 0.35–0.45 V from the typical curve: this is why 5V_LOCAL is below 4.5 V at times and U14 runs from 5V_BUS |
| Reverse leakage IR | ≤ 0.5 mA at 40 V, 25 °C; ≤ 5 mA at 125 °C | at the ~5 V seen here far less (typical curve); the back-feed it allows is negligible |
| Surge IFSM | 80 A (8.3 ms half sine) | inrush into C1 and the module capacitors |
| Thermal | RθJA 70 °C/W (5 × 5 mm pads), TJ ≤ 125 °C | D1 at 1 A ≈ 0.4 W → about 28 °C rise |

SMBJ5.0A datasheet numbers (MDD SMBJ5.0(C)A thru SMBJ440(C)A, Rev 2025A7) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Stand-off VRWM | 5.0 V | 5V_LOCAL is the bus 5 V minus D1, about 4.3–4.6 V: under the stand-off |
| Leakage IR at VRWM | ≤ 800 µA at 5.0 V | at 4.3–4.6 V much less; even 0.8 mA is 4 mW and nothing to the 5 V budget |
| Breakdown VBR | 6.40–7.00 V at 10 mA | starts conducting only above ~6.4 V: a slow over-voltage on the bus is clamped there (F1 then trips) |
| Clamping VC | ≤ 9.2 V at IPP 65.3 A (10/1000 µs) | during a full-rated surge the modules' 5 V inputs see up to ~9 V for microseconds; that is the limit of what a TVS can do |
| Peak pulse power | 600 W (10/1000 µs) | backplane transients and ESD on J1 |
| Steady-state power | 5.0 W at TA 50 °C | |
| Surge IFSM | 100 A (8.3 ms half sine), forward direction | a reversed supply is shorted through D3 until F1 trips |
| Thermal | RθJA 100 °C/W, RθJL 20 °C/W, TJ −65 to 150 °C | |

Note: D3 is on 5V_LOCAL, so U14 on 5V_BUS (ahead of F1 and D1) is not behind it; U14's own limits (7 V abs. max.) apply there.

**Options**

| Option | For / against |
|---|---|
| SS14 / SS24 (1–2 A) | Smaller rating, same footprint class; D1 carries the whole card |
| Ideal-diode / power-mux ICs (e.g. TI LM66100, TPS2116) | No 0.3–0.4 V drop, so 5V_LOCAL stays near 5 V; more parts and a chip to source |
| SMAJ5.0A | Smaller TVS (400 W class) for D3 |

---

### 11. Latch clock gate — Nexperia 74LVC1G86 (U19)

**Does:** makes the clock of the input latches U1–U3: `LATCH_CLK` = `BAPR_IN` XOR `CAP_STROBE`.
With `CAP_STROBE` low (R46 pull-down) it is plain `BAPR_IN`, so the address is captured in hardware
on the BAPR falling edge. Firmware pulses `CAP_STROBE` (U16 bit 5) in the data phase to re-clock the
same latches with the data word. Background and firmware rules:
[`docs/BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)`](BUS-INTERFACE-HW.md).

**Why this part**
- U1–U3 were clocked by BAPR only, so the data word could never be read. One gate fixes that without
  a second set of latches and without a GPIO.
- XOR, not OR, as a margin: a pulse on one XOR input always gives one rising edge at the output,
  whether BAPR is asserted or released. BAPR is never active in the data phase, so an OR would also
  work; the XOR costs nothing more and does not depend on that.
- A single gate in a 5-pin package, fast enough to sit in the one time-critical path on the board.

Datasheet numbers (TI SN74LVC1G86, SCES222R; the Nexperia part fitted has the same function and the
standard single-gate pinout, its own sheet could not be downloaded) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 1.65–5.5 V | +3V3 |
| Input voltage | −0.5 to 6.5 V abs. max., 5.5 V tolerant | both inputs are 3.3 V signals (U10 output, U16 output) |
| Power-off leakage Ioff | ±10 µA | – |
| Output | ±24 mA drive, ±50 mA abs. max. | three latch clock inputs |
| Supply current | ≤ 10 µA | – |
| Propagation delay at 3.3 V | 1.3–5 ns at 50 pF (0.6–4 ns at 15 pF) | Address path: U10 ≤ 6.4 ns + U19 ≤ 5 ns + 2 ns latch hold = 13.4 ns after BAPR falls; the CPU holds the address about 25 ns |
| Pinout (5-pin) | 1 A, 2 B, 3 GND, 4 Y, 5 VCC | A and B are interchangeable for an XOR |

Stock 2026-11-30: 3 313 as reported on JLCPCB's part page (C12513, extended part); confirm on the
order page.

**Options**

| Option | Kind | For / against |
|---|---|---|
| TI SN74LVC1G86DCKR | Drop-in (same SC-70-5 footprint) | Second source |
| TI SN74LVC1G86DBVR (C402161, SOT-23-5) | Redesign (footprint) | Bigger, easier by hand; no stock figure shown |
| 74LVC1G32 (OR) | Drop-in | Also works, because BAPR is always released before the data phase; no margin if it ever were not |
| 3 × 74LVC16374 + 74LVC138 + clock mux | Redesign | Address and data in separate registers, data captured on the strobe edge in hardware; about four more packages. See the "not built" section of BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md) |

---

### Not chips, but chosen for the same reasons

- **F1** 2 A PTC (JDT ASMD1812-200-30V) on the bus 5 V, **F2** 500 mA PTC on the J6 5 V output.
- **J1** HCTL HC-CZ254-3-32-W-12.89-G0-M DIN 41612 type C; **J2–J5** module sockets; **J6–J8** — see
  [`README.md`](HARDWARE.md) and the connector notes in `hardware/kicad/rev1/vector-rev1/`.

## Schematic Capture Quick Reference

*(Was `docs/design/SCHEMATIC-CAPTURE.md`.)*

> **Purpose**: Single-page lookup for drawing the controller card schematic in KiCad. Every IC pin, every connector pin, every net name, every reference designator is fixed here so the schematic can be drawn top-to-bottom without flipping back through `HARDWARE.md (was CONTROLLER-DESIGN.md)`.

> **Companion file**: `HARDWARE.md (was CONTROLLER-DESIGN.md)` is the architecture and reasoning. **This** file is the practical bill-of-pins.

### Table of Contents

1. [PCB Stackup (2-layer)](#pcb-stackup-2-layer)
2. [Reference Designator Allocation](#reference-designator-allocation)
3. [Polarity Convention (CRITICAL)](#polarity-convention-critical)
4. [Net Naming Convention](#net-naming-convention)
5. [Olimex BB48R Header Pin Map (J2 = EXT1, J3 = EXT2)](#olimex-bb48r-header-pin-map-j2--ext1-j3--ext2)
6. [DIN 41612 Bus Connector (J1)](#din-41612-bus-connector-j1)
7. [Per-IC Pin Connection Tables](#per-ic-pin-connection-tables)
8. [Pi Zero Header (J4)](#pi-zero-header-j4)
9. [Power Section](#power-section)
10. [Pull Resistors and Decoupling](#pull-resistors-and-decoupling)
11. [Bill of Materials with Verified LCSC Numbers](#bill-of-materials-with-verified-lcsc-numbers)
12. [KiCad Library Setup](#kicad-library-setup)
13. [Schematic Capture Order (Suggested)](#schematic-capture-order-suggested)

---

### PCB Stackup (2-layer)

| Layer | Use |
|-------|-----|
| **Top (component side)** | All SMD components, primary signal routing, VCC traces |
| **Bottom (solder side)** | Continuous ground pour, a few crossover signal traces, power-rail traces where they cannot run on top |

**Strategy**:

- **Ground pour on the bottom layer** = continuous reference plane for all signals
- Star ground at the BB48R 3.3 V output (the BB48R has its own DCDC; everything downstream references its ground)
- **Power traces** (5V_BUS, 5V_USB, 5V_LOCAL, 3V3) run as wide top-layer traces (≥0.8 mm) — never as a thin trace through a sea of vias
- **DBUS 0-7** (8 lines, GPIO12-19 → latch chips) routed as a tight parallel bundle on top, all 8 traces same length, shortest possible (<30 mm)
- **BD 0-23** routed between latches and DIN 41612 connector on top, ≤50 mm each
- **Decoupling caps** placed within 2 mm of each IC's VCC pin on top, ground pad straight to the bottom plane via stitching vias
- **Avoid** running signals on the bottom layer except when crossing — keep the ground pour as continuous as possible
- **Trace widths**: 0.25 mm for signals (default), 0.5 mm for VCC/3V3, 1.0+ mm for 5V power
- **Drill / via**: 0.3 mm via, 0.6 mm pad — JLCPCB minimum

**JLCPCB order spec for the controller card**:

| Setting | Value |
|---------|-------|
| Layers | **2** |
| Dimensions | ~100 × 100 mm (final) |
| Material | FR-4 |
| Thickness | 1.6 mm |
| Surface finish | HASL (lead-free is fine) — ENIG is not needed for 2-layer |
| Min trace/space | 6/6 mil = 0.15 mm (JLCPCB stock) |
| Min hole | 0.3 mm |
| Solder mask | Green (cheapest) — any colour works |
| Silkscreen | White |
| Quantity | 5 or 10 |
| Assembly | SMT only (top side). Through-hole connectors hand-soldered. |

---

> **⚠ The LOKI rev1 schematic (`hardware/kicad/rev1`) differs from the allocation below** (2026-11-30, see
> `BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`): BD drivers are **2× 74LVT16245B** (U4 = BD0-15, U5 = BD16-23; no U6); the control
> lines are driven by **N-MOSFETs Q1-Q5** (DMG1012T) with **U12 = 74LVC14** as gate driver (GPIO LOW = asserted),
> BINT10-13 by **Q6-Q9** from the U16 latch (**no U13**); **U14 = 74AHCT125 on 5V_BUS**; INIDENT/INGRANT 1k
> pull-ups (R43, R44) + 100 pF (C28); BERROR (Cb21) → U11 → GPIO39 (GPIO3 until 2026-12-01). The schematic is the authority.

### Reference Designator Allocation

Fix these names in KiCad **before** placing any components. Once they are stable, the BOM, CPL, and PCB silkscreen all line up.

#### Connectors (J)

| RefDes | Part | Function |
|--------|------|----------|
| **J1** | DIN 41612 Type C, 96-pin male, right-angle (3 rows × 32) | ND-100 backplane bus connector |
| **J2** | 2x27 female header, 0.1" pitch (sockets the BB48R **EXT1** side) | BB48R EXT1 (GPIO0-23 + power) |
| **J3** | 2x27 female header, 0.1" pitch (sockets the BB48R **EXT2** side) | BB48R EXT2 (GPIO24-47 + VBUS/VSYS) |
| **J4** | 2x20 male header, 0.1" pitch | Pi Zero 40-pin GPIO header |
| **J5** | 1x3 male header, 0.1" (2-pin shunt) | MODE_SELECT jumper (CPU mode / device mode) |
| **J6** | 1x4 male header, 0.1" (optional) | SWD breakout (BB48R has SWD on its top — only needed if you want SWD off-module) |

#### Integrated Circuits (U)

| RefDes | Part | Package | Function |
|--------|------|---------|----------|
| **U1** | 74LVC574 | SOIC-20 | **Input latch** BD0-7 (CLK = /BAPR via U10 ch.1; per-chip OE = OE_IN_0_n) |
| **U2** | 74LVC574 | SOIC-20 | **Input latch** BD8-15 (per-chip OE = OE_IN_1_n) |
| **U3** | 74LVC574 | SOIC-20 | **Input latch** BD16-23 (per-chip OE = OE_IN_2_n) |
| **U4** | 74LVT245 | SOIC-20 | **Output driver** BD0-7 (3.3 V → 5 V; DIR fixed HIGH; OE = BD_OE_BUS_n) |
| **U5** | 74LVT245 | SOIC-20 | **Output driver** BD8-15 |
| **U6** | 74LVT245 | SOIC-20 | **Output driver** BD16-23 |
| **U7** | 74LVC574 | SOIC-20 | **Output latch** BD0-7 (CLK = LATCH0; OE tied LOW = always-driving into U4 A-side) |
| **U8** | 74LVC574 | SOIC-20 | **Output latch** BD8-15 (CLK = LATCH1) |
| **U9** | 74LVC574 | SOIC-20 | **Output latch** BD16-23 (CLK = LATCH2) |
| **U10** | 74LVC14 | SOIC-14 | Schmitt **inverter** for input sniffs (ch 1: /BAPR + latch CLK; ch 2-6: /BIOXE, /BDAP, /BDRY, /BMEM, /BINACK) |
| **U11** | 74LVC14 | SOIC-14 | Schmitt **inverter** for input sniffs (ch 1-2: /BMCL, /BINPUT; ch 3-6 spare) |
| **U12** | 74LVC06 | SOIC-14 | Open-drain **inverter** for output drive (ch 1-6: BAPR_OUT, BDRY_OUT, BINPUT_OUT, BDAP_OUT, BREQ, BINT 10) |
| **U13** | 74LVC06 | SOIC-14 | Open-drain **inverter** for output drive (ch 1-3: BINT 11, BINT 12, BINT 13; ch 4-6 spare) |
| **U14** | 74LVC125 | SOIC-14 | IDENT/GRANT daisy-chain pass-through (**non-inverting**, 2 channels of 4 used) |
| **U15** | LTC4412 | SOT-23-6 | Ideal diode controller for Pi Zero +5 V source-OR |

#### IC count: 15 chips total

| Group | Count | Parts |
|-------|-------|-------|
| BD input latches | 3 | 74LVC574 (U1-U3) |
| BD output drivers | 3 | 74LVT245 (U4-U6) |
| BD output latches | 3 | 74LVC574 (U7-U9) |
| Control signal level shifters (input) | 2 | 74LVC14 (U10-U11) |
| Control signal level shifters (output) | 2 | 74LVC06 (U12-U13) |
| Daisy-chain pass-through | 1 | 74LVC125 (U14) |
| Pi Zero power management | 1 | LTC4412 (U15) |

> **Note**: The Olimex BB48R itself is a *module*, not a chip on this PCB. It plugs into J2/J3 sockets. The BB48R does not get a U-number — it is treated as a daughterboard.

#### Diodes (D)

| RefDes | Part | Package | Function |
|--------|------|---------|----------|
| **D1** | SS14 Schottky | SMA (DO-214AC) | Source OR-ing for BB48R VBUS (USB-C OR bus 5 V) |
| **D2** | (LTC4412 + external PMOS) | -- | Pi Zero ideal diode (managed by U15) |
| **D3** | SMBJ5.0A TVS | SMB | Transient suppressor on +5V_LOCAL |
| **D4** | (slot for second TVS if needed) | SMB | Reserved |

#### Polyfuses / Resistors / Caps (F, R, C)

| Range | Function |
|-------|----------|
| **F1** | 2 A polyfuse on bus 5 V input (1812 SMD) |
| **F2** | 2 A polyfuse on +5 V to Pi Zero (1812 SMD) |
| **R1-R20** | Pull-up / pull-down resistors (see [Pull Resistors](#pull-resistors-and-decoupling)) |
| **R21-R40** | LED current limiters (1 kΩ 0603) |
| **C1-C2** | Bus 5 V input bulk (47 µF 1210 + 0.1 µF 0603) |
| **C3** | +5V_LOCAL TVS node (10 µF 0805) |
| **C4-C5** | BB48R 3 V3 output bulk (10 µF + 0.1 µF) |
| **C6** | Pi Zero bulk 1000 µF aluminum polymer |
| **C7** | Pi Zero 470 µF tantalum |
| **C8** | Pi Zero 10 µF mid-frequency |
| **C9** | Pi Zero 0.1 µF HF |
| **C10-C25** | Per-IC decoupling (0.1 µF 0603, one per IC) |
| **C26-C30** | Distributed bulk decoupling (10 µF 0805) |

#### LEDs

| RefDes | Colour | Function |
|--------|--------|----------|
| **LED1** | Green | +3.3 V present (BB48R DCDC output) |
| **LED2** | Yellow | Bus +5 V present |
| **LED3** | Yellow | USB +5 V present |
| **LED4** | Yellow | Pi Zero +5 V present (downstream of U15) |
| **LED5** | Blue | Status / heartbeat (driven by BB48R GPIO -- pulse 1 Hz) |
| **LED6-9** | Red | /BINT 10, 11, 12, 13 activity (optional, populate only on debug boards) |

---

### Polarity Convention (CRITICAL)

> **Read this section before drawing anything.** Getting polarity wrong will silently break the bus.

The ND-100 bus is **active LOW**: signals idle HIGH and assert LOW (~0 V). (Idle HIGH is about **3.0 V on BD0-23 and 3.4 V on the control lines**, not 5 V: the backplane terminates every line with a 220/330 or 180/390 ohm divider at both ends - ND "ND-100-BUS termination", 30 June 1988, typed out in NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`. Corrected 2026-11-30 from "~5 V".) All level shifters on this card **invert** as they cross the 5 V ↔ 3 V3 boundary so the BB48R sees a clean **active-HIGH** world. This is intentional and uniform across **every** signal:

| Side | Voltage | Polarity | "Asserted" means |
|------|---------|----------|------------------|
| **Bus side** (5 V, faces J1) | 5 V CMOS | Active LOW | Voltage is LOW |
| **BB48R side** (3.3 V, GPIO) | 3.3 V CMOS | **Active HIGH** | Bit value is **1** |

#### Why inversion is mandatory

1. **74LVC574 latch CLK**: needs a **rising** edge on the CLK pin to capture data. Bus /BAPR *falls* when an address is presented. The inverter is **structurally required** to give the latch a rising edge at the right moment.
2. **PIO `WAIT 1 PIN`** instructions are idiomatic and natural with active-high signals.
3. **Mask compare** in PIO: any non-zero bit in the trigger group means "something is asserted" -- trivial to test.
4. **Firmware reads** as `if (gpio & MASK)` rather than `if (!(gpio & MASK))`.
5. **Output drives** are simpler: BB48R writes **1** to assert, **0** to release. Open-drain inverter (74LVC06) handles the inversion automatically.
6. **Reset-safe state**: BB48R GPIOs reset to inputs with internal pull-down. The 74LVC06 input then sees 0, output is high-Z, bus floats HIGH (idle). Safe.

#### Polarity rules

| Net suffix | Side | Polarity |
|------------|------|----------|
| `*_BUS` | 5 V | Active LOW (matches bus) |
| `*_3V3`, `*_IN_3V3`, `*_OUT_3V3` | 3.3 V (BB48R GPIO) | **Active HIGH** (1 = asserted) |
| `OE_*_n`, `BD_OE_BUS_n` | 3.3 V (internal control) | Active LOW (the `_n` suffix marks them) |

> The `_n` suffix is **only** used for internal control signals where active-LOW makes more sense (output enable pins, latch enables that are asserted-LOW). Bus signals after inversion drop the `_n` because they are active-HIGH after the level shifter.

#### What about timing diagrams?

ASCII timing diagrams in this document and `HARDWARE.md (was CONTROLLER-DESIGN.md)` show **bus-side** signals (5 V) with the active-LOW convention -- HIGH idle, drop LOW to assert. This matches the ND reference manuals and the physical bus. The BB48R GPIO state is **inverted** from the bus state and should be drawn separately if needed.

---

### Net Naming Convention

Every signal that crosses a level shifter has **two distinct nets** -- one on the 5 V bus side and one on the 3.3 V MCU side. Use the suffix to disambiguate. **Polarity is given by the side, per the table above.**

#### Suffix convention

| Suffix | Meaning |
|--------|---------|
| `_BUS` | 5 V side, faces the DIN 41612 connector |
| `_3V3` | 3.3 V side, faces the BB48R |
| `_IN` | "Sniff" net entering the BB48R (read-only path) |
| `_OUT` | Net leaving the BB48R toward the bus (drive path) |
| (no suffix) | Power, ground, or signals that exist only on one voltage |

#### Bus data lines

| 5 V net | 3.3 V net | Notes |
|---------|-----------|-------|
| `BD0_BUS` … `BD23_BUS` | `BD0_3V3` … `BD23_3V3` | The latch chips (U1-U6) cross the level boundary |

#### Bus control signals

| 5 V net | 3.3 V net | Direction |
|---------|-----------|-----------|
| `BAPR_BUS` | `BAPR_IN_3V3` (sniff) and `BAPR_OUT_3V3` (drive) | Bidir |
| `BIOXE_BUS` | `BIOXE_IN_3V3` | In only |
| `BDAP_BUS` | `BDAP_IN_3V3` and `BDAP_OUT_3V3` | Bidir |
| `BDRY_BUS` | `BDRY_IN_3V3` and `BDRY_OUT_3V3` | Bidir |
| `BMEM_BUS` | `BMEM_IN_3V3` | In only |
| `BINPUT_BUS` | `BINPUT_IN_3V3` and `BINPUT_OUT_3V3` | Bidir |
| `BINACK_BUS` | `BINACK_IN_3V3` | In only |
| `BMCL_BUS` | `BMCL_IN_3V3` | In only |
| `BREQ_BUS` | `BREQ_OUT_3V3` | Out only |

#### Interrupts

| 5 V net | 3.3 V net |
|---------|-----------|
| `BINT10_BUS` | `BINT10_OUT_3V3` |
| `BINT11_BUS` | `BINT11_OUT_3V3` |
| `BINT12_BUS` | `BINT12_OUT_3V3` |
| `BINT13_BUS` | `BINT13_OUT_3V3` |

#### Daisy chains

| 5 V net | 3.3 V net |
|---------|-----------|
| `INIDENT_BUS` | `INIDENT_3V3` |
| `OUTIDENT_BUS` | `OUTIDENT_3V3` |
| `INGRANT_BUS` | `INGRANT_3V3` |
| `OUTGRANT_BUS` | `OUTGRANT_3V3` |
| `INCONTR_BUS` | (not used in V1 -- pad it through to OUTCONTR with a 0 Ω) |
| `OUTCONTR_BUS` | (not used in V1) |

#### MCU-internal control signals (3.3 V only, no level shifter)

| Net | Function |
|-----|----------|
| `OE_IN_0_n`, `OE_IN_1_n`, `OE_IN_2_n` | Read-enable for input latches U1, U2, U3 (active LOW; per-chip select for the read path) |
| `LATCH0`, `LATCH1`, `LATCH2` | CLK for output latches U7, U8, U9 (rising-edge captures the byte from DBUS) |
| `BD_OE_BUS_n` | Master output enable for U4, U5, U6 output drivers (active LOW = drive bus) |
| `OBUF{0,1,2}_{0..7}` | Internal nets between output latch Q outputs (U7/U8/U9) and output driver A inputs (U4/U5/U6) |
| `OE_DAISY_IDENT_n` | Disable U14 IDENT pass-through (active LOW = high-Z, capture mode) |
| `OE_DAISY_GRANT_n` | Disable U14 GRANT pass-through (active LOW = high-Z, capture mode) |
| `INT_BB48R` | Pi Zero handshake out (active HIGH = "I have data") |
| `INT_FROM_ZERO` | Pi Zero handshake in (active HIGH = "I have data") |
| `MODE_SELECT` | CPU mode jumper (HIGH = device mode, LOW = CPU mode) |

#### Power nets

| Net | Voltage | Source |
|-----|---------|--------|
| `5V_BUS` | +5 V | DIN 41612 J1 (rows A/B/C pin 2 and 31) |
| `5V_USB` | +5 V | BB48R VBUS (J3 pin 1) -- present only when USB-C is plugged in |
| `5V_LOCAL` | +5 V | Output of D1 (Schottky OR) -- powers BB48R, latches, level shifters |
| `5V_PIZERO` | +5 V | Output of U15 (LTC4412 ideal diode) -- powers Pi Zero only |
| `3V3` | +3.3 V | BB48R J2 pin 3 -- powers all 3.3 V logic on the controller card |
| `GND` | 0 V | All ground returns |

---

### Olimex BB48R Header Pin Map (J2 = EXT1, J3 = EXT2)

The BB48R is a daughterboard. It plugs into **two female sockets** on the controller PCB. **J2 sockets EXT1 (left edge of the module)** and **J3 sockets EXT2 (right edge)**. Each socket is a **2x27 female header** at 0.1" pitch (single-row by single-row, 27 pins per row, 0.6" row spacing). The pin numbering below matches the Olimex user manual.

#### J2 = BB48R EXT1 socket (left edge)

| J2 Pin | BB48R label | GPIO | Controller use | Net name |
|--------|-------------|------|----------------|----------|
| 1 | 3V3_EN | -- | Tie HIGH (default on) | `3V3_EN` (or leave floating, has internal pull-up) |
| 2 | GND | -- | Ground | `GND` |
| 3 | +3.3V | -- | **3.3 V output from BB48R DCDC -- powers all 3.3 V logic** | `3V3` |
| 4 | GPIO0 (UART0_TX) | GPIO0 | Pi Zero handshake → Pi Zero | `INT_BB48R` |
| 5 | GPIO1 (UART0_RX) | GPIO1 | Pi Zero handshake ← Pi Zero | `INT_FROM_ZERO` |
| 6 | GPIO2 (I2C1_SDA) | GPIO2 | /BINT 12 drive (open-drain via U9) | `BINT12_OUT_3V3` |
| 7 | GPIO3 (I2C1_SCL) | GPIO3 | /BINT 13 drive (open-drain via U9) | `BINT13_OUT_3V3` |
| 8 | GPIO4 (SPI0_RX/MISO) | GPIO4 | Pi Zero SPI MISO | `SPI_MISO` |
| 9 | GPIO5 (SPI0_CSn) | GPIO5 | Pi Zero SPI CS | `SPI_CSn` |
| 10 | GPIO6 (SPI0_SCK) | GPIO6 | Pi Zero SPI SCK | `SPI_SCK` |
| 11 | GPIO7 (SPI0_TX/MOSI) | GPIO7 | Pi Zero SPI MOSI | `SPI_MOSI` |
| 12 | GPIO8 (QMI_CS1n) | GPIO8 | **MODULE-RESERVED PSRAM CS** | (no connect) |
| 13 | GPIO9 (SPI1_CSn) | GPIO9 | **MODULE-RESERVED SD CS** | (no connect) |
| 14 | GPIO10 (SPI1_SCK) | GPIO10 | **MODULE-RESERVED SD CLK** | (no connect) |
| 15 | GPIO11 (SPI1_TX) | GPIO11 | **MODULE-RESERVED SD CMD** | (no connect) |
| 16 | GPIO12 | GPIO12 | DBUS 0 (shared 8-bit MCU↔latch bus) | `DBUS0` |
| 17 | GPIO13 | GPIO13 | DBUS 1 | `DBUS1` |
| 18 | GPIO14 | GPIO14 | DBUS 2 | `DBUS2` |
| 19 | GPIO15 | GPIO15 | DBUS 3 | `DBUS3` |
| 20 | GPIO16 | GPIO16 | DBUS 4 | `DBUS4` |
| 21 | GPIO17 | GPIO17 | DBUS 5 | `DBUS5` |
| 22 | GPIO18 | GPIO18 | DBUS 6 | `DBUS6` |
| 23 | GPIO19 | GPIO19 | DBUS 7 | `DBUS7` |
| 24 | GPIO20 | GPIO20 | /BAPR sniff (PIO trigger bit 8) | `BAPR_IN_3V3` |
| 25 | GPIO21 | GPIO21 | /BIOXE sniff (PIO trigger bit 9) | `BIOXE_IN_3V3` |
| 26 | GPIO22 | GPIO22 | /BDAP sniff (PIO trigger bit 10) | `BDAP_IN_3V3` |
| 27 | GPIO23 | GPIO23 | /BDRY sniff (PIO trigger bit 11) | `BDRY_IN_3V3` |

#### J3 = BB48R EXT2 socket (right edge)

> **⚠ DESIGN UPDATE — /BINT drive is LATCHED via LE_INT (stale rows below).** No PCB has been
> fabricated yet (design phase). The /BINT 10/11/12/13 rows in this capture (GPIO39/40 below,
> GPIO2/3 above) show the **superseded direct-drive** scheme (each level open-drain through
> U8/U9). **Current design:** the 4 levels are LATCHED — a 4-bit mask is written onto DBUS and
> strobed by **LE_INT** (GPIO39 then; GPIO3 since 2026-12-01) into a 4th 74LVC574 that drives /BINT 10..13 through the
> open-drain buffers, freeing GPIO40/2/3. Firmware authority `src/hal/rp2350-card/nd_bus_pins.h`;
> behaviour in `BUS-SCENARIOS.md` §6; rationale + pin-map in `HARDWARE.md (was CONTROLLER-DESIGN.md)` (matching
> DESIGN UPDATE banner). The schematic capture must add the 4th latch + LE_INT strobe.

| J3 Pin | BB48R label | GPIO | Controller use | Net name |
|--------|-------------|------|----------------|----------|
| 1 | VBUS | -- | +5 V from BB48R USB-C (output when USB plugged in) | `5V_USB` |
| 2 | VSYS | -- | BB48R DCDC input (5V_LOCAL → BB48R via D1) | `5V_LOCAL` |
| 3 | GND | -- | Ground | `GND` |
| 4 | GPIO24 (SPI1_RX) | GPIO24 | **MODULE-RESERVED SD DAT0** | (no connect) |
| 5 | GPIO25 (User_Led) | GPIO25 | **MODULE-RESERVED on-board LED** -- can still be driven as status output | (BB48R-internal) |
| 6 | GPIO26 | GPIO26 | /OE_IN_0 (read-enable input latch U1) | `OE_IN_0_n` |
| 7 | GPIO27 | GPIO27 | /OE_IN_1 (read-enable input latch U2) | `OE_IN_1_n` |
| 8 | GPIO28 | GPIO28 | /OE_IN_2 (read-enable input latch U3) | `OE_IN_2_n` |
| 9 | GPIO29 | GPIO29 | LATCH0 (CLK for output latch U7, BD0-7) | `LATCH0` |
| 10 | GPIO30 | GPIO30 | LATCH1 (CLK for output latch U8, BD8-15) | `LATCH1` |
| 11 | GPIO31 | GPIO31 | LATCH2 (CLK for output latch U9, BD16-23) | `LATCH2` |
| 12 | GPIO32 | GPIO32 | /BD_OE_BUS (master OE for U4/U5/U6 output drivers) | `BD_OE_BUS_n` |
| 13 | GPIO33 | GPIO33 | /BMEM sniff (via U7) | `BMEM_IN_3V3` |
| 14 | GPIO34 | GPIO34 | /BINACK sniff (via U7) | `BINACK_IN_3V3` |
| 15 | GPIO35 | GPIO35 | /BMCL sniff (via U7) | `BMCL_IN_3V3` |
| 16 | GPIO36 | GPIO36 | /BINPUT sniff (via U7) | `BINPUT_IN_3V3` |
| 17 | GPIO37 | GPIO37 | /INGRANT sniff (via U7) | `INGRANT_IN_3V3` |
| 18 | GPIO38 | GPIO38 | /INIDENT sniff (via U7) | `INIDENT_IN_3V3` |
| 19 | GPIO39 | GPIO39 | /BINT 10 drive (open-drain via U8) | `BINT10_OUT_3V3` |
| 20 | GPIO40 | GPIO40 | /BINT 11 drive (open-drain via U8) | `BINT11_OUT_3V3` |
| 21 | GPIO41 | GPIO41 | /BAPR_OUT drive (open-drain via U8) | `BAPR_OUT_3V3` |
| 22 | GPIO42 | GPIO42 | /BDRY_OUT drive (open-drain via U8) | `BDRY_OUT_3V3` |
| 23 | GPIO43 | GPIO43 | /BINPUT_OUT drive (open-drain via U8) | `BINPUT_OUT_3V3` |
| 24 | GPIO44 | GPIO44 | /BDAP_OUT drive (open-drain via U8) | `BDAP_OUT_3V3` |
| 25 | GPIO45 | GPIO45 | /BREQ drive (open-drain via U8) | `BREQ_OUT_3V3` |
| 26 | GPIO46 | GPIO46 | /OE_DAISY_GRANT (controls U10) | `OE_DAISY_GRANT_n` |
| 27 | GPIO47 | GPIO47 | /OE_DAISY_IDENT (controls U10) | `OE_DAISY_IDENT_n` |

#### SWD (top of BB48R, separate 3-pin header)

The BB48R exposes SWDIO/SWCLK on a 3-pin header on top of the module (SWD1). You normally do **not** need to wire this on the controller card -- you can attach a SWD probe directly to the BB48R while it sits in the socket. Only add J6 if you want SWD permanently routed.

| SWD pin | Signal | Net |
|---------|--------|-----|
| 1 | SWDIO | (only if J6 populated) |
| 2 | SWCLK | (only if J6 populated) |
| 3 | GND | `GND` |

---

### DIN 41612 Bus Connector (J1)

96 pins total: 3 rows (A, B, C) × 32 pins per row. **Right-angle male, vertical THT** so the controller card plugs horizontally into the backplane sockets.

#### Row A (32 pins)

| Pin | Signal | Net | Notes |
|-----|--------|-----|-------|
| 1 | GND | `GND` | |
| 2 | +5V | `5V_BUS` | Bus power |
| 3 | BD 1 | `BD1_BUS` | |
| 4 | BD 3 | `BD3_BUS` | |
| 5 | BD 5 | `BD5_BUS` | |
| 6 | BD 7 | `BD7_BUS` | |
| 7 | BD 9 | `BD9_BUS` | |
| 8 | BD 11 | `BD11_BUS` | |
| 9 | BD 13 | `BD13_BUS` | |
| 10 | BD 15 | `BD15_BUS` | |
| 11 | GND | `GND` | |
| 12 | BREF | `BREF_BUS` | Memory refresh -- input only on a controller card (not used by us) |
| 13 | PA 1 | `PA1` | Slot position bit 1 (read by BB48R via U7 sniff if needed) |
| 14 | PA 3 | `PA3` | Slot position bit 3 |
| 15 | BINT 10 | `BINT10_BUS` | Wired-OR interrupt level 10 |
| 16 | BINT 12 | `BINT12_BUS` | Wired-OR interrupt level 12 |
| 17 | PANREQ (1988 sheet: SEMRQ) | `PANREQ_BUS` | Panel request -- not used on a device card. ND's 1988 termination sheet names this pin SEMRQ (CPU to memory); the name is an open disagreement, see `BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)` |
| 18 | BINPUT | `BINPUT_BUS` | Bidir |
| 19 | BDRY | `BDRY_BUS` | Bidir |
| 20 | BAPR | `BAPR_BUS` | Bidir |
| 21 | INCONTR | `INCONTR_BUS` | Daisy-chain in (future) |
| 22 | INIDENT | `INIDENT_BUS` | Daisy-chain in |
| 23 | INGRANT | `INGRANT_BUS` | Daisy-chain in |
| 24 | GND | `GND` | |
| 25 | +15V | (not used on a digital card) | |
| 26 | An.Return | (not used) | |
| 27 | -15V | (not used) | |
| 28 | +12V | (not used on most digital cards) | |
| 29 | POW.SENSE | (not used) | |
| 30 | 5V St.by | (not used) | |
| 31 | +5V | `5V_BUS` | |
| 32 | GND | `GND` | |

#### Row B (32 pins)

| Pin | Signal | Net | Notes |
|-----|--------|-----|-------|
| 1 | GND | `GND` | |
| 2 | +5V | `5V_BUS` | |
| 3 | BD 16 | `BD16_BUS` | |
| 4 | BD 17 | `BD17_BUS` | |
| 5 | BD 18 | `BD18_BUS` | |
| 6 | BD 19 | `BD19_BUS` | |
| 7 | BD 20 | `BD20_BUS` | |
| 8 | BD 21 | `BD21_BUS` | |
| 9 | BD 22 | `BD22_BUS` | |
| 10 | BD 23 | `BD23_BUS` | |
| 11 | GND | `GND` | |
| 12 | LOAD | `LOAD_BUS` | CPU-crate-only -- not used on a device card |
| 13 | RESTART | `RESTART_BUS` | CPU-crate-only |
| 14 | RUN | `RUN_BUS` | CPU-crate-only |
| 15 | CONTINUE | `CONTINUE_BUS` | CPU-crate-only |
| 16 | STOP | `STOP_BUS` | CPU-crate-only |
| 17 | BLANK | (not used) | |
| 18 | BPERR (1988 sheet: BPARERR) | (memory cards only) | |
| 19 | BINACK | `BINACK_BUS` | In only |
| 20 | BMCL | `BMCL_BUS` | In only -- master clear |
| 21 | BERROR | (future) | |
| 22 | BCRQ | (future) | |
| 23 | BMINH | (memory only) | |
| 24 | GND | `GND` | |
| 25-30 | (analog rails / power sense / standby) | (not used) | |
| 31 | +5V | `5V_BUS` | |
| 32 | GND | `GND` | |

#### Row C (32 pins)

| Pin | Signal | Net | Notes |
|-----|--------|-----|-------|
| 1 | GND | `GND` | |
| 2 | +5V | `5V_BUS` | |
| 3 | BD 0 | `BD0_BUS` | |
| 4 | BD 2 | `BD2_BUS` | |
| 5 | BD 4 | `BD4_BUS` | |
| 6 | BD 6 | `BD6_BUS` | |
| 7 | BD 8 | `BD8_BUS` | |
| 8 | BD 10 | `BD10_BUS` | |
| 9 | BD 12 | `BD12_BUS` | |
| 10 | BD 14 | `BD14_BUS` | |
| 11 | GND | `GND` | |
| 12 | BREQ | `BREQ_BUS` | Wired-OR DMA request |
| 13 | PA 0 | `PA0` | Slot position bit 0 |
| 14 | PA 2 | `PA2` | Slot position bit 2 |
| 15 | BINT 11 | `BINT11_BUS` | |
| 16 | BINT 13 | `BINT13_BUS` | |
| 17 | BINT 15 | (highest priority -- not used by our cards) | |
| 18 | BDAP | `BDAP_BUS` | Bidir |
| 19 | BIOXE | `BIOXE_BUS` | In only -- IO execute strobe |
| 20 | BMEM | `BMEM_BUS` | In only -- memory cycle indicator |
| 21 | OUTCONTR | `OUTCONTR_BUS` | Daisy-chain out (future) |
| 22 | OUTIDENT | `OUTIDENT_BUS` | Daisy-chain out |
| 23 | OUTGRANT | `OUTGRANT_BUS` | Daisy-chain out |
| 24 | GND | `GND` | |
| 25-30 | (analog rails / power sense / standby) | (not used) | |
| 31 | +5V | `5V_BUS` | |
| 32 | GND | `GND` | |

---

### Per-IC Pin Connection Tables

#### U1, U2, U3 — 74LVC574 Input Latch (×3, SOIC-20)

The 74LVC574 is an octal positive-edge-triggered D flip-flop with 3-state outputs. **Inputs are 5 V tolerant** at 3.3 V VCC. CLK is shared (driven by /BAPR buffered through U7), OE is the per-chip read enable.

Pinout (SOIC-20 standard):

| Pin | Name | U1 (BD0-7) | U2 (BD8-15) | U3 (BD16-23) |
|-----|------|------------|-------------|--------------|
| 1 | OE (active LOW) | `OE_IN_0_n` | `OE_IN_1_n` | `OE_IN_2_n` |
| 2 | D0 | `BD0_BUS` | `BD8_BUS` | `BD16_BUS` |
| 3 | D1 | `BD1_BUS` | `BD9_BUS` | `BD17_BUS` |
| 4 | D2 | `BD2_BUS` | `BD10_BUS` | `BD18_BUS` |
| 5 | D3 | `BD3_BUS` | `BD11_BUS` | `BD19_BUS` |
| 6 | D4 | `BD4_BUS` | `BD12_BUS` | `BD20_BUS` |
| 7 | D5 | `BD5_BUS` | `BD13_BUS` | `BD21_BUS` |
| 8 | D6 | `BD6_BUS` | `BD14_BUS` | `BD22_BUS` |
| 9 | D7 | `BD7_BUS` | `BD15_BUS` | `BD23_BUS` |
| 10 | GND | `GND` | `GND` | `GND` |
| 11 | CLK | `BAPR_BUS` (via U7 buffered) | `BAPR_BUS` (via U7 buffered) | `BAPR_BUS` (via U7 buffered) |
| 12 | Q7 | `DBUS7` | `DBUS7` | `DBUS7` |
| 13 | Q6 | `DBUS6` | `DBUS6` | `DBUS6` |
| 14 | Q5 | `DBUS5` | `DBUS5` | `DBUS5` |
| 15 | Q4 | `DBUS4` | `DBUS4` | `DBUS4` |
| 16 | Q3 | `DBUS3` | `DBUS3` | `DBUS3` |
| 17 | Q2 | `DBUS2` | `DBUS2` | `DBUS2` |
| 18 | Q1 | `DBUS1` | `DBUS1` | `DBUS1` |
| 19 | Q0 | `DBUS0` | `DBUS0` | `DBUS0` |
| 20 | VCC | `3V3` | `3V3` | `3V3` |

> **CLK input**: All 3 latches share the same /BAPR clock. Wire `BAPR_BUS` from J1 pin A20 → into U7 (74LVC14) for clean 5V→3V3 buffering, then the 74LVC14 output (`BAPR_3V3_BUFFERED`) goes to pin 11 of U1, U2, **and** U3 in parallel.

> **Data outputs (Q0-Q7)**: All three latches share the same DBUS0-7 net. Only one /OE_IN_n is asserted at a time, so only one latch drives the shared bus -- this is by design.

> **Decoupling**: One 0.1 µF cap (C10, C11, C12) per chip, between pin 20 (VCC) and pin 10 (GND), placed within 2 mm of the chip.

#### U4, U5, U6 — 74LVT245 Output Driver (×3, SOIC-20)

74LVT245 is an octal bus transceiver with **3.3 V → 5 V level translation** and high drive (32 mA per pin). **DIR is fixed HIGH** (tied to 3V3) so the chip is one-way A → B (latch outputs → bus). All three OE pins are tied to a single net `BD_OE_BUS_n` so all 24 BD lines drive simultaneously.

> **Load each pin must sink (2026-11-30):** every BD line is terminated on the backplane with 220 ohm to +5V and 330 ohm to GND at **both** ends (ND 1988 termination sheet). Holding a line LOW takes about **39.4 mA at 0.4 V** (37.9 mA at 0.5 V, 45.5 mA at 0 V). The "32 mA per pin" figure above is less than that; whether the 74LVT245's real output-low rating covers 40 mA at a valid LOW is **open** - check the datasheet before trusting this stage on a real backplane.

The A-side is **NOT** driven directly from DBUS — it is fed by the output latches U7/U8/U9 (see below). This lets us load all 24 bits into the latches first (3 sequential byte writes), then drop `BD_OE_BUS_n` to put the full 24-bit value on the bus in one atomic step.

Pinout (SOIC-20):

| Pin | Name | U4 (BD0-7) | U5 (BD8-15) | U6 (BD16-23) |
|-----|------|------------|-------------|--------------|
| 1 | DIR | `3V3` (tied HIGH = A→B) | `3V3` | `3V3` |
| 2 | A0 | `OBUF0_0` (Q0 of U7) | `OBUF1_0` (Q0 of U8) | `OBUF2_0` (Q0 of U9) |
| 3 | A1 | `OBUF0_1` | `OBUF1_1` | `OBUF2_1` |
| 4 | A2 | `OBUF0_2` | `OBUF1_2` | `OBUF2_2` |
| 5 | A3 | `OBUF0_3` | `OBUF1_3` | `OBUF2_3` |
| 6 | A4 | `OBUF0_4` | `OBUF1_4` | `OBUF2_4` |
| 7 | A5 | `OBUF0_5` | `OBUF1_5` | `OBUF2_5` |
| 8 | A6 | `OBUF0_6` | `OBUF1_6` | `OBUF2_6` |
| 9 | A7 | `OBUF0_7` | `OBUF1_7` | `OBUF2_7` |
| 10 | GND | `GND` | `GND` | `GND` |
| 11 | B7 | `BD7_BUS` | `BD15_BUS` | `BD23_BUS` |
| 12 | B6 | `BD6_BUS` | `BD14_BUS` | `BD22_BUS` |
| 13 | B5 | `BD5_BUS` | `BD13_BUS` | `BD21_BUS` |
| 14 | B4 | `BD4_BUS` | `BD12_BUS` | `BD20_BUS` |
| 15 | B3 | `BD3_BUS` | `BD11_BUS` | `BD19_BUS` |
| 16 | B2 | `BD2_BUS` | `BD10_BUS` | `BD18_BUS` |
| 17 | B1 | `BD1_BUS` | `BD9_BUS` | `BD17_BUS` |
| 18 | B0 | `BD0_BUS` | `BD8_BUS` | `BD16_BUS` |
| 19 | OE (active LOW) | `BD_OE_BUS_n` | `BD_OE_BUS_n` | `BD_OE_BUS_n` |
| 20 | VCC | `3V3` | `3V3` | `3V3` |

> **DIR**: tied permanently to `3V3` via a 0 Ω jumper or direct trace. Never bring DIR out as a controllable signal -- the latches always feed the bus, never the other way around.

> **Default state**: pull-up R3 (10 kΩ to 3V3) keeps `BD_OE_BUS_n` HIGH = U4/U5/U6 high-Z = controller card does not drive the bus. Reset-safe.

> **Polarity**: 74LVT245 is **non-inverting**. The data on the A side is what appears on the B side (5 V level). The PIO pre-inverts the BD data (XOR with 0xFF) before writing to the output latches, so the bus sees the correct negative-logic representation. See the **Polarity Convention** section.

> **Decoupling**: One 0.1 µF cap (C13, C14, C15) per chip, between pin 20 (VCC) and pin 10 (GND).

#### U7, U8, U9 — 74LVC574 Output Latch (×3, SOIC-20)

Three octal D flip-flops sitting between the shared 8-bit DBUS and the A-side inputs of the output drivers (U4/U5/U6). Each latch captures one byte on the rising edge of its individual `LATCHn` clock. After all three latches are loaded, the BB48R drops `BD_OE_BUS_n` and U4/U5/U6 drive all 24 bits onto the bus simultaneously.

OE is **tied LOW** (always enabled) -- the latch outputs are always active and feeding the 74LVT245 A-side. The "drive vs no-drive" decision is made at the 74LVT245 OE, not here.

Pinout (SOIC-20):

| Pin | Name | U7 (BD0-7) | U8 (BD8-15) | U9 (BD16-23) |
|-----|------|------------|-------------|--------------|
| 1 | OE (active LOW) | `GND` (tied LOW = always enabled) | `GND` | `GND` |
| 2 | D0 | `DBUS0` | `DBUS0` | `DBUS0` |
| 3 | D1 | `DBUS1` | `DBUS1` | `DBUS1` |
| 4 | D2 | `DBUS2` | `DBUS2` | `DBUS2` |
| 5 | D3 | `DBUS3` | `DBUS3` | `DBUS3` |
| 6 | D4 | `DBUS4` | `DBUS4` | `DBUS4` |
| 7 | D5 | `DBUS5` | `DBUS5` | `DBUS5` |
| 8 | D6 | `DBUS6` | `DBUS6` | `DBUS6` |
| 9 | D7 | `DBUS7` | `DBUS7` | `DBUS7` |
| 10 | GND | `GND` | `GND` | `GND` |
| 11 | CLK | `LATCH0` (BB48R GPIO29) | `LATCH1` (GPIO30) | `LATCH2` (GPIO31) |
| 12 | Q7 | `OBUF0_7` → U4 pin 9 | `OBUF1_7` → U5 pin 9 | `OBUF2_7` → U6 pin 9 |
| 13 | Q6 | `OBUF0_6` → U4 pin 8 | `OBUF1_6` → U5 pin 8 | `OBUF2_6` → U6 pin 8 |
| 14 | Q5 | `OBUF0_5` → U4 pin 7 | `OBUF1_5` → U5 pin 7 | `OBUF2_5` → U6 pin 7 |
| 15 | Q4 | `OBUF0_4` → U4 pin 6 | `OBUF1_4` → U5 pin 6 | `OBUF2_4` → U6 pin 6 |
| 16 | Q3 | `OBUF0_3` → U4 pin 5 | `OBUF1_3` → U5 pin 5 | `OBUF2_3` → U6 pin 5 |
| 17 | Q2 | `OBUF0_2` → U4 pin 4 | `OBUF1_2` → U5 pin 4 | `OBUF2_2` → U6 pin 4 |
| 18 | Q1 | `OBUF0_1` → U4 pin 3 | `OBUF1_1` → U5 pin 3 | `OBUF2_1` → U6 pin 3 |
| 19 | Q0 | `OBUF0_0` → U4 pin 2 | `OBUF1_0` → U5 pin 2 | `OBUF2_0` → U6 pin 2 |
| 20 | VCC | `3V3` | `3V3` | `3V3` |

> **CLK pulse**: PIO writes a byte to DBUS, then pulses LATCHn HIGH (briefly), capturing the byte on the rising edge. Width can be a single PIO cycle (~7 ns) -- the 74LVC574 needs ~3 ns minimum CLK width.

> **Default state**: pull-downs R4/R5/R6 (10 kΩ to GND) keep LATCH0/1/2 LOW so no spurious clock pulse occurs at power-up. Q outputs hold whatever was latched last, which on first power-up is undefined -- but `BD_OE_BUS_n` is HIGH (R3 pull-up), so U4/U5/U6 are high-Z and the undefined value never reaches the bus.

> **Decoupling**: One 0.1 µF cap (C22, C23, C24) per chip.

#### Output write sequence (PIO)

```
1. PIO sets DBUS = byte0       (1 cycle, GPIO12-19 = pre-inverted byte0)
2. PIO pulses LATCH0 HIGH      (1 cycle) → U7 captures byte0
3. PIO drops LATCH0            (1 cycle)
4. PIO sets DBUS = byte1       (1 cycle)
5. PIO pulses LATCH1 HIGH      (1 cycle) → U8 captures byte1
6. PIO drops LATCH1            (1 cycle)
7. PIO sets DBUS = byte2       (1 cycle)
8. PIO pulses LATCH2 HIGH      (1 cycle) → U9 captures byte2
9. PIO drops LATCH2            (1 cycle)
10. PIO drops BD_OE_BUS_n      (1 cycle) → U4/U5/U6 drive all 24 bits to the bus simultaneously
... (bus cycle proceeds, BDRY etc.)
11. PIO raises BD_OE_BUS_n     (1 cycle) → U4/U5/U6 high-Z, bus released

Total: ~10 PIO cycles to load all three latches and start driving = ~67 ns @ 150 MHz
```

> The C code MUST pre-invert each byte (XOR with 0xFF) before pushing it to the PIO TX FIFO, because the bus uses negative logic for data and the 74LVT245 is non-inverting.

#### U10, U11 — 74LVC14 Schmitt Inverter (×2, SOIC-14)

Hex Schmitt-trigger **inverter**. Inputs are 5 V tolerant at 3.3 V VCC. We use it to clean up incoming bus control signals AND to invert the polarity so the BB48R reads "1 = asserted". Schmitt trigger gives ~1 V hysteresis which is excellent for noisy bus edges.

**U10 channel 1 also produces the rising-edge clock for the input latches U1/U2/U3.** Bus /BAPR falls when an address is presented; after inversion, BAPR_3V3 rises -- which is exactly the rising edge the 74LVC574 needs to capture the data. U10 ch.1 drives both the BB48R sniff GPIO **and** the CLK pins of U1/U2/U3 in parallel.

We need to invert 8 input signals, and 74LVC14 has 6 channels per chip, so two chips: U10 (6 channels used) + U11 (2 channels used, 4 spare).

##### U10 channel allocation (6 channels)

| Channel | Source (5 V, active LOW) | Sink (3.3 V, active HIGH) |
|---------|--------------------------|---------------------------|
| 1 | `BAPR_BUS` (J1 A20) | `BAPR_IN_3V3` → BB48R GPIO20 (J2.24) **AND** U1/U2/U3 pin 11 (CLK) |
| 2 | `BIOXE_BUS` (J1 C19) | `BIOXE_IN_3V3` → GPIO21 (J2.25) |
| 3 | `BDAP_BUS` (J1 C18) | `BDAP_IN_3V3` → GPIO22 (J2.26) |
| 4 | `BDRY_BUS` (J1 A19) | `BDRY_IN_3V3` → GPIO23 (J2.27) |
| 5 | `BMEM_BUS` (J1 C20) | `BMEM_IN_3V3` → GPIO33 (J3.13) |
| 6 | `BINACK_BUS` (J1 B19) | `BINACK_IN_3V3` → GPIO34 (J3.14) |

##### U11 channel allocation (2 channels used, 4 spare)

| Channel | Source (5 V, active LOW) | Sink (3.3 V, active HIGH) |
|---------|--------------------------|---------------------------|
| 1 | `BMCL_BUS` (J1 B20) | `BMCL_IN_3V3` → BB48R GPIO35 (J3.15) |
| 2 | `BINPUT_BUS` (J1 A18) | `BINPUT_IN_3V3` → GPIO36 (J3.16) |
| 3-6 | (spare -- leave inputs tied to GND through 10 kΩ to keep them defined) | (no connect) |

74LVC14 pinout (SOIC-14):

| Pin | Function |
|-----|----------|
| 1 | 1A (input) |
| 2 | 1Y (output) |
| 3 | 2A |
| 4 | 2Y |
| 5 | 3A |
| 6 | 3Y |
| 7 | GND |
| 8 | 4Y |
| 9 | 4A |
| 10 | 5Y |
| 11 | 5A |
| 12 | 6Y |
| 13 | 6A |
| 14 | VCC = `3V3` |

> **Polarity**: bus /BAPR LOW (asserted) → U10 pin 2 (1Y) HIGH → BB48R reads 1. Exactly what we want. PIO `WAIT 1 PIN BAPR_PIN` reads natural.

> **Decoupling**: 0.1 µF (C16, C17) per chip.

#### U12, U13 — 74LVC06 Open-Drain Inverter (×2, SOIC-14)

Hex **inverting** open-drain buffer. Inputs are 3.3 V CMOS (from BB48R). Outputs are open-drain, **5 V tolerant** -- they can be pulled up to 5 V on the bus side. We use it for two purposes simultaneously:

1. **Invert the polarity** so the BB48R writes `1` to mean "assert this bus signal"
2. **Open-drain to 5 V** so we can wire-OR with other cards on the same bus signal

We need 9 inverting open-drain channels (5 bidirectional bus drives + 4 BINTs), so two 74LVC06 chips (12 channels total, 3 spare).

74LVC06 pinout (SOIC-14):

| Pin | Function |
|-----|----------|
| 1 | 1A (input) |
| 2 | 1Y (open-drain inverted output) |
| 3 | 2A |
| 4 | 2Y |
| 5 | 3A |
| 6 | 3Y |
| 7 | GND |
| 8 | 4Y |
| 9 | 4A |
| 10 | 5Y |
| 11 | 5A |
| 12 | 6Y |
| 13 | 6A |
| 14 | VCC = `3V3` |

##### U12 channel allocation (6 channels)

| Channel | Input (3.3 V, active HIGH from BB48R) | Output (5 V open-drain, active LOW to bus) |
|---------|---------------------------------------|--------------------------------------------|
| 1 | `BAPR_OUT_3V3` (GPIO41) | `BAPR_BUS` (J1 A20) |
| 2 | `BDRY_OUT_3V3` (GPIO42) | `BDRY_BUS` (J1 A19) |
| 3 | `BINPUT_OUT_3V3` (GPIO43) | `BINPUT_BUS` (J1 A18) |
| 4 | `BDAP_OUT_3V3` (GPIO44) | `BDAP_BUS` (J1 C18) |
| 5 | `BREQ_OUT_3V3` (GPIO45) | `BREQ_BUS` (J1 C12) |
| 6 | `BINT10_OUT_3V3` (GPIO39) | `BINT10_BUS` (J1 A15) |

##### U13 channel allocation (6 channels, only 3 used)

| Channel | Input (3.3 V, active HIGH from BB48R) | Output (5 V open-drain, active LOW to bus) |
|---------|---------------------------------------|--------------------------------------------|
| 1 | `BINT11_OUT_3V3` (GPIO40) | `BINT11_BUS` (J1 C15) |
| 2 | `BINT12_OUT_3V3` (GPIO2) | `BINT12_BUS` (J1 A16) |
| 3 | `BINT13_OUT_3V3` (GPIO3) | `BINT13_BUS` (J1 C16) |
| 4-6 | (spare) | (no connect) |

> **Polarity behavior**: BB48R writes `1` to GPIO → 74LVC06 input HIGH → output transistor turns ON → output pulled to 0 V → bus signal asserted (LOW). BB48R writes `0` → 74LVC06 input LOW → output transistor OFF → output high-Z → bus pull-up takes over → bus signal idle (HIGH). Exactly the convention we want.

> **Reset-safe**: BB48R GPIOs power up as inputs (high-Z with internal pull-down). 74LVC06 inputs see 0 → outputs high-Z → bus pull-ups float HIGH → bus signals are idle. Power-up state is safe -- no spurious bus assertions.

> **Pull-ups for open-drain outputs**: The bus already has pull-ups on the wired-OR signals (BAPR, BREQ, BDRY, BINPUT, BDAP, BMCL, BINTs). These live on the **backplane** in our design. The controller card does not need additional pull-ups on the open-drain output side. Confirmed by ND's "ND-100-BUS termination" sheet (30 June 1988): 180 ohm to +5V and 390 ohm to GND at both ends of each control line (BDRY and BMCL to +5V standby), idle 3.4 V. Each 74LVC06 output must therefore sink about **50 mA** to pull a line LOW (49.1 mA at 0.4 V, 47.4 mA at 0.5 V). **Open:** whether a 74LVC06 at a 3.3 V supply manages that at a valid LOW has not been checked.

> **Decoupling**: 0.1 µF (C18, C19) per chip.

> **74LVC07 vs 74LVC06**: Both are hex open-drain. 74LVC07 is **non-inverting**, 74LVC06 is **inverting**. We pick the inverter so the BB48R sees a clean active-high world. If 74LVC06A is unobtainable from JLCPCB, the substitute is **74LVC07** + a **74LVC04** (hex inverter) in series -- two chips per channel instead of one. Avoid that if at all possible.

#### U14 — 74LVC125 Daisy-Chain Pass-Through (SOIC-14)

The **only** 74LVC125 on the card. U14 is **non-inverting** by design -- the daisy chain must pass /INIDENT and /INGRANT through to /OUTIDENT and /OUTGRANT **with the same polarity**. No inversion here.

U14 handles the IDENT and GRANT daisy-chain pass-through (2 of 4 channels used; the other 2 are spare and could pick up INCONTR/OUTCONTR for future-proofing).

| Channel | Input (5 V from previous slot via J1) | OE control (3.3 V from BB48R) | Output (5 V to next slot via J1) |
|---------|---------------------------------------|-------------------------------|----------------------------------|
| 1 | `INIDENT_BUS` (J1 A22) | `OE_DAISY_IDENT_n` (GPIO47, J3.27) | `OUTIDENT_BUS` (J1 C22) |
| 2 | `INGRANT_BUS` (J1 A23) | `OE_DAISY_GRANT_n` (GPIO46, J3.26) | `OUTGRANT_BUS` (J1 C23) |
| 3 | (spare -- can be used for INCONTR/OUTCONTR pass-through) | -- | -- |
| 4 | (spare) | -- | -- |

> **Default state**: with `OE_DAISY_*_n` HIGH (BB48R idle), the buffers are **enabled** -- IN signal flows to OUT in 3-5 ns. Wait, actually 74LVC125 has **active-LOW** OE (it is enabled when OE pin is LOW). So we want the **default state to be LOW** so the buffers pass through. Add a **10 kΩ pull-down** on each `OE_DAISY_*_n` line so the chain works even when the BB48R is in reset or unprogrammed.

> **In CAPTURE mode** (when our card wants to handle the IDENT or take the GRANT), the BB48R drives `OE_DAISY_*_n` HIGH, putting the buffer into high-Z. The next slot then sees its `INIDENT/INGRANT` go HIGH (idle) via the bus pull-up.

> **Polarity is VERY important**: this section overrides any earlier text in `HARDWARE.md (was CONTROLLER-DESIGN.md)` that might suggest the opposite. The BB48R defaults to GPIO inputs at reset, so we need the pull-down to keep the buffers enabled by default.

> **Decoupling**: 0.1 µF (C20) on U14.

#### U15 — LTC4412 Ideal Diode Controller (SOT-23-6)

The LTC4412 is a low-loss PowerPath controller for source-OR-ing two power rails. We use it to control a P-channel MOSFET that switches the Pi Zero +5 V between USB-C-derived 5 V (when present) and bus 5 V (when USB is absent).

| Pin | Name | Function |
|-----|------|----------|
| 1 | VIN | `5V_LOCAL` (input) |
| 2 | SENSE | sense node (between VIN and PMOS source) |
| 3 | GATE | drives PMOS gate |
| 4 | GND | `GND` |
| 5 | CTL | (tie LOW for always-on) |
| 6 | STAT | open-drain status output (optional, drive LED4) |

External components:
- **PMOS** (e.g., DMP3098L SOT-23 or AO3401 SOT-23, 3 A, low Rds(on)): source = `5V_LOCAL`, drain = `5V_PIZERO`, gate = U15 pin 3
- **C8** = 10 µF on `5V_PIZERO` (Pi Zero side), close to PMOS drain

---

### Pi Zero Header (J4)

40-pin 2x20 male header at 0.1" pitch. Pin numbering matches the standard Raspberry Pi 40-pin pinout. **The Pi Zero plugs onto J4 from above** via female sockets on its own PCB (Pi Zero comes pre-soldered or with a header you solder yourself).

| J4 Pin | Pi Zero function | Connect to |
|--------|------------------|------------|
| 1 | +3.3V (Pi Zero internal regulator output) | **NO CONNECT** -- this is an output from Pi Zero, do not back-feed |
| 2 | +5V | `5V_PIZERO` |
| 3 | GPIO2 / I2C SDA | (no connect for now) |
| 4 | +5V | `5V_PIZERO` |
| 5 | GPIO3 / I2C SCL | (no connect) |
| 6 | GND | `GND` |
| 7 | GPIO4 | (no connect) |
| 8 | GPIO14 / TXD | (no connect) |
| 9 | GND | `GND` |
| 10 | GPIO15 / RXD | (no connect) |
| 11 | GPIO17 (input on Pi Zero) | `INT_BB48R` (BB48R GPIO0) |
| 12 | GPIO18 | (no connect) |
| 13 | GPIO27 (output from Pi Zero) | `INT_FROM_ZERO` (BB48R GPIO1) |
| 14 | GND | `GND` |
| 15 | GPIO22 | (no connect, optional Pi Zero → BB48R reset) |
| 16 | GPIO23 | (no connect) |
| 17 | +3.3V (output from Pi Zero) | **NO CONNECT** |
| 18 | GPIO24 | (no connect) |
| 19 | GPIO10 / SPI0_MOSI | `SPI_MOSI` (→ BB48R GPIO7) |
| 20 | GND | `GND` |
| 21 | GPIO9 / SPI0_MISO | `SPI_MISO` (→ BB48R GPIO4) |
| 22 | GPIO25 | (no connect) |
| 23 | GPIO11 / SPI0_SCLK | `SPI_SCK` (→ BB48R GPIO6) |
| 24 | GPIO8 / SPI0_CE0 | `SPI_CSn` (→ BB48R GPIO5) |
| 25 | GND | `GND` |
| 26 | GPIO7 / SPI0_CE1 | (no connect) |
| 27 | ID_SD (HAT EEPROM) | (no connect) |
| 28 | ID_SC (HAT EEPROM) | (no connect) |
| 29 | GPIO5 | (no connect) |
| 30 | GND | `GND` |
| 31 | GPIO6 | (no connect) |
| 32 | GPIO12 | (no connect) |
| 33 | GPIO13 | (no connect) |
| 34 | GND | `GND` |
| 35 | GPIO19 | (no connect) |
| 36 | GPIO16 | (no connect) |
| 37 | GPIO26 | (no connect) |
| 38 | GPIO20 | (no connect) |
| 39 | GND | `GND` |
| 40 | GPIO21 | (no connect) |

> **Mechanical**: 4× M2.5 mounting holes at the standard Pi Zero positions, with M2.5 nylon standoffs.

---

### Power Section

```
                     +-------+
  J1 row A/B/C       |       |
  pin 2/31 (5V_BUS)  |       |
       o------------>|       |    F1 (2A polyfuse)
                     |  D1   |---+----+----+----+----> 5V_LOCAL
                     |  SS14 |   |    |    |    |
       o------------>|       |   |    |    |    |
       |             |       |   |    |    |    |
  J3 pin 1           +-------+   |    |    |    |
  (5V_USB from                   |    |    |    |
   BB48R USB-C)                  |    |    |    |
                                 |    |    |    |
                                 |    |    |    |
  C1=47uF -----+                 |    |    |    |
  C2=0.1uF ----+                 |    |    |    |
                                 |    |    |    |
  D3 (TVS)                       |    |    |    |
  SMBJ5.0A ====+                 |    |    |    |
              GND                |    |    |    |
                                 |    |    |    |
                                 v    v    v    v
                              [BB48R][U1-U14 VCC pins][LEDs][U15 VIN]

                              U15 (LTC4412 + PMOS)
                              5V_LOCAL ────────> 5V_PIZERO ───> J4 pin 2/4
                                                      |
                                                      F2 (2A polyfuse)
                                                      |
                                                      C6=1000uF aluminum polymer
                                                      C7=470uF tantalum
                                                      C8=10uF
                                                      C9=0.1uF

  BB48R J3 pin 3 (GND) -----------> GND plane
  BB48R J2 pin 3 (3V3 output) -----> 3V3 plane
                                       |
                                       +-> all 74LVC and 74LVT VCC pins
                                       +-> per-IC 0.1uF decoupling
                                       +-> C4=10uF, C5=0.1uF bulk
```

#### Power components recap

| RefDes | Part | Net in / Net out | Notes |
|--------|------|------------------|-------|
| **D1** | SS14 (SMA) | `5V_BUS` → `5V_LOCAL` | Anode = 5V_BUS, Cathode = 5V_LOCAL |
| **D1'** (second SS14) | SS14 (SMA) | `5V_USB` → `5V_LOCAL` | Anode = 5V_USB, Cathode = 5V_LOCAL. Two diodes form the OR-gate. |
| **F1** | 2A polyfuse 1812 | bus 5V before D1 | (alternative: between D1 and 5V_LOCAL) |
| **F2** | 2A polyfuse 1812 | between U15 PMOS drain and J4 | Pi Zero short protection |
| **D3** | SMBJ5.0A SMB | clamps 5V_LOCAL to GND | TVS for transient protection |
| **U15** | LTC4412 SOT-23-6 | controls PMOS for Pi Zero | |
| **PMOS** | DMP3098L or AO3401 | source = 5V_LOCAL, drain = 5V_PIZERO | controlled by U15 |
| **C1** | 47 µF 1210 X5R | 5V_LOCAL bulk | |
| **C2** | 0.1 µF 0603 X7R | 5V_LOCAL HF | |
| **C3** | 10 µF 0805 X5R | 5V_LOCAL distributed | |
| **C4** | 10 µF 0805 X5R | 3V3 bulk | |
| **C5** | 0.1 µF 0603 X7R | 3V3 HF | |
| **C6** | 1000 µF aluminum polymer (SMD or radial THT, 6.3 V or 10 V) | 5V_PIZERO bulk for WiFi TX | |
| **C7** | 470 µF tantalum case D | 5V_PIZERO boot inrush | |
| **C8** | 10 µF 0805 | 5V_PIZERO mid-frequency | |
| **C9** | 0.1 µF 0603 | 5V_PIZERO HF | |

---

### Pull Resistors and Decoupling

#### Pull resistors (controller card only -- backplane has its own bus pull-ups)

| RefDes | Value | Net | Function |
|--------|-------|-----|----------|
| **R1** | 10 kΩ | `OE_DAISY_IDENT_n` to GND | Default LOW = 74LVC125 enabled = pass-through |
| **R2** | 10 kΩ | `OE_DAISY_GRANT_n` to GND | Default LOW = pass-through |
| **R3** | 10 kΩ | `BD_OE_BUS_n` to 3V3 | Default HIGH = U4/U5/U6 (74LVT245) high-Z = don't drive bus |
| **R4** | 10 kΩ | `LATCH0` to GND | Default LOW = no spurious clock pulse on output latch U7 at power-up |
| **R5** | 10 kΩ | `LATCH1` to GND | Same for U8 |
| **R6** | 10 kΩ | `LATCH2` to GND | Same for U9 |
| **R7** | 10 kΩ | `OE_IN_0_n` to 3V3 | Default HIGH = latch high-Z |
| **R8** | 10 kΩ | `OE_IN_1_n` to 3V3 | |
| **R9** | 10 kΩ | `OE_IN_2_n` to 3V3 | |
| **R10** | 10 kΩ | `MODE_SELECT` to 3V3 | Default = device mode |
| **R11** | 10 kΩ | `INT_BB48R` to GND | Pi Zero handshake idle LOW |
| **R12** | 10 kΩ | `INT_FROM_ZERO` to GND | |
| **R13-R17** | 4.7 kΩ × 5 | (optional) `BAPR_BUS`, `BDRY_BUS`, `BINPUT_BUS`, `BDAP_BUS`, `BREQ_BUS` to 5V_BUS | **Only if backplane lacks pull-ups**. Normally these live on the backplane. A real ND-100 backplane always terminates these lines (ND 1988 sheet), so leave unfitted there; fitting them adds about 1 mA each to the sink load. |
| **R18-R21** | 4.7 kΩ × 4 | (optional) `BINT10_BUS`-`BINT13_BUS` to 5V_BUS | Optional, backplane provides (ND 1988 sheet: 180/390 ohm at both ends) |
| **R22-R30** | 1 kΩ | LED current limiters (for LED1-LED9) | |

#### Decoupling capacitors

| Cap | Value | Where |
|-----|-------|-------|
| C1 | 47 µF 1210 X5R | 5V_LOCAL bulk (input filter) |
| C2 | 0.1 µF 0603 X7R | 5V_LOCAL HF |
| C3 | 10 µF 0805 X5R | 5V_LOCAL distributed (mid-card) |
| C4 | 10 µF 0805 X5R | 3V3 bulk near BB48R |
| C5 | 0.1 µF 0603 X7R | 3V3 HF near BB48R |
| C6 | 1000 µF AlPolymer | 5V_PIZERO bulk |
| C7 | 470 µF tantalum | 5V_PIZERO boot inrush |
| C8 | 10 µF 0805 X5R | 5V_PIZERO mid-frequency |
| C9 | 0.1 µF 0603 X7R | 5V_PIZERO HF |
| **C10-C24** | 0.1 µF 0603 X7R × 15 | One per IC (U1-U15) -- placed within 2 mm of each IC's VCC pin |
| C25 | 10 µF 0805 X5R | Distributed bulk near U1-U6 (input latches and output drivers) |
| C26 | 10 µF 0805 X5R | Distributed bulk near U7-U9 (output latches) |
| C27 | 10 µF 0805 X5R | Distributed bulk near U10-U14 (control buffers + daisy chain) |

---

### Bill of Materials with Verified LCSC Numbers

> **Verification status**: Numbers marked ✓ are confirmed against the JLCPCB parts catalog at the time of writing. Numbers marked ⚠ should be verified at order time -- LCSC stock changes constantly. The "Type" column shows whether the part is a JLCPCB **Basic** part (no extended-parts setup fee) or **Extended** part ($3 setup fee per BOM).

#### ICs

| RefDes | Part | LCSC | Package | Type | Qty | Approx unit cost |
|--------|------|------|---------|------|-----|------------------|
| **U1, U2, U3** (input latches) | 74LVC574A (Nexperia/TI) | C6097 ✓ | SOIC-20 | Extended ⚠ | 3 | $0.40 |
| **U4, U5, U6** (output drivers) | 74LVT245A (Nexperia) | C82393 ⚠ | SOIC-20 | Extended | 3 | $0.80 |
| **U7, U8, U9** (output latches) | 74LVC574A (same as U1-U3) | C6097 ✓ | SOIC-20 | Extended | 3 | $0.40 |
| **U10, U11** (input sniff Schmitt inverter) | 74LVC14A | C5181 ⚠ | SOIC-14 | Extended | 2 | $0.20 |
| **U12, U13** (output drive open-drain inverter) | 74LVC06A | C129539 ⚠ | SOIC-14 | Extended | 2 | $0.25 |
| **U14** (daisy chain pass-through) | 74LVC125A (non-inverting) | C6087 ✓ | SOIC-14 | Extended | 1 | $0.20 |
| **U15** (Pi Zero ideal diode) | LTC4412ES6 | C7414 ⚠ | SOT-23-6 | Extended | 1 | $1.50 |
| **PMOS** (paired with U15) | AO3401A | C15127 ✓ | SOT-23 | **Basic** ✓ | 1 | $0.04 |
| **Total IC count** | | | | | **15 chips** | **~$8** |

> **Same chip family for U1-U3 and U7-U9**: both are 74LVC574 octal D flip-flops, identical part. Six of the same part = simpler BOM, single LCSC line item, cheaper at quantity.

> **Inverters everywhere on the control path**: U10/U11 (74LVC14, Schmitt inverter on inputs) and U12/U13 (74LVC06, open-drain inverter on outputs) deliberately invert every control signal that crosses the 5 V ↔ 3 V3 boundary. This gives the BB48R a clean **active-HIGH** world (`1 = asserted`) for control signals. U14 (74LVC125, non-inverting) is the **exception** because the IDENT/GRANT daisy chain must pass through with unchanged polarity.

> **BD data path is NOT inverted in hardware**: U1-U3 (input latches) and U4-U6 (output drivers) and U7-U9 (output latches) are all **non-inverting** 74LVC574 / 74LVT245 parts. The BB48R sees the bus's **negative-logic** data form (1 bit value = LOW on bus = 0 in DBUS). The PIO program **inverts in firmware**: `MOV X, !PINS` on read, and the C code XORs with 0xFF before writing. See "BD Data Polarity" subsection below.

#### BD Data Polarity (PIO inversion)

The ND-100 bus uses **negative logic** for the BD data lines: a logical "1" data bit is represented as voltage LOW on the bus, and "0" as voltage HIGH. This is opposite to the BB48R's positive-logic world.

The locked-in design uses **non-inverting** chips for the BD path (74LVC574 + 74LVT245) and handles the inversion in firmware:

| Direction | Where the inversion happens |
|-----------|-----------------------------|
| **Read** (bus → BB48R) | PIO instruction `MOV X, !PINS` reads GPIO12-19 and inverts as it loads X (zero extra cycles) |
| **Write** (BB48R → bus) | C code computes `dbus_byte = data_byte ^ 0xFF` before pushing to PIO TX FIFO (~1 ns per byte, negligible) |

PIO read snippet (loads byte0 from U1 into X):

```pio
set pins, 0b110     ; OE_IN_0_n LOW, others HIGH (assert read of U1)
mov x, !pins        ; read GPIO12-19, INVERT into X (X now holds the actual data byte)
in x, 8             ; push X into ISR
set pins, 0b111     ; OE_IN_0_n HIGH, all latches high-Z
```

C-side write helper:

```c
static inline void bd_write_byte(uint32_t pio_sm, uint8_t data_byte) {
    pio_sm_put_blocking(pio0, pio_sm, (uint32_t)(data_byte ^ 0xFFu));
}
```

> Note: this XOR is the **only** difference between the BB48R's view of BD data and the bus's view. Forget it and the bus reads garbage. The C helper above is the canonical place to do it -- never push raw `data_byte` to the PIO FIFO directly.

#### Discretes (diodes, fuses, TVS)

| RefDes | Part | LCSC | Package | Type | Cost |
|--------|------|------|---------|------|------|
| D1, D1' | SS14 | C2480 ✓ | SMA (DO-214AC) | **Basic** ✓ | $0.05 |
| D3 | SMBJ5.0A | C8466 ⚠ | SMB (DO-214AA) | Extended | $0.08 |
| F1, F2 | MF-MSMF200-2 (2A polyfuse) | C71976 ⚠ | 1812 | Extended | $0.15 |

#### Capacitors (all X5R or X7R, 16 V or 25 V)

| RefDes | Value | LCSC | Package | Type |
|--------|-------|------|---------|------|
| C1 | 47 µF 25V X5R | C19702 ✓ | 1210 | **Basic** ✓ |
| C3, C4, C20, C21 | 10 µF 25V X5R | C15850 ✓ | 0805 | **Basic** ✓ |
| C2, C5, C9, C10-C19 | 0.1 µF 50V X7R | C49678 ✓ | 0603 | **Basic** ✓ |
| C6 | 1000 µF 6.3V Al-polymer | C134716 ⚠ | SMD radial 8x10 | Extended |
| C7 | 470 µF 6.3V tantalum | C134694 ⚠ | Case D (7343) | Extended |
| C8 | 10 µF 25V X5R | C15850 ✓ (same as C3) | 0805 | **Basic** ✓ |

#### Resistors (all 0603 1% unless noted)

| Value | LCSC | Type | Used for |
|-------|------|------|----------|
| 10 kΩ | C25804 ✓ | **Basic** ✓ | R1-R12 (pulls) |
| 4.7 kΩ | C23162 ✓ | **Basic** ✓ | R13-R21 (optional bus pulls) |
| 1 kΩ | C21190 ✓ | **Basic** ✓ | R22-R30 (LED current limit) |

#### LEDs (0603 or 0805)

| RefDes | Colour | LCSC | Type |
|--------|--------|------|------|
| LED1 | Green 0805 | C84256 ✓ | **Basic** ✓ |
| LED2, LED3, LED4 | Yellow 0805 | C72038 ✓ | **Basic** ✓ |
| LED5 | Blue 0805 | C72041 ✓ | **Basic** ✓ |
| LED6-9 | Red 0805 | C84257 ✓ | **Basic** ✓ |

#### Connectors (NOT in JLCPCB library -- hand-solder after delivery)

| RefDes | Part | Source | Notes |
|--------|------|--------|-------|
| J1 | DIN 41612 Type C 96-pin **male right-angle** | Mouser / Farnell / Digi-Key. Search "Harting 09 03 196 6921" or "ept 364-49096-94" or generic "DIN41612 Type C 96 pin male right angle". | $4-8 each |
| J2, J3 | 2x27 female header 0.1" 0.6" row spacing -- or buy as 1x27 strips and use two | Adafruit, Pollin, Mouser. Search "stacking header 27 pin" | $0.50 each |
| J4 | 2x20 male header 0.1" pitch | Generic 40-pin Pi GPIO header | $0.40 |
| J5 | 1x3 male header 0.1" + jumper shunt | Generic | $0.05 |

> **JLCPCB note**: For connectors, leave them out of the BOM/CPL files. JLCPCB will assemble only the SMD parts; you hand-solder the connectors after the boards arrive. Plan ~5 minutes per board for connector assembly.

#### Total per-board parts cost (estimated)

| Category | Cost |
|----------|------|
| ICs (~11 chips) | ~$5.50 |
| Discretes | ~$0.60 |
| Caps (~25) | ~$1.20 |
| Resistors (~30) | ~$0.30 |
| LEDs (~9) | ~$0.45 |
| Connectors (hand-soldered) | ~$5.50 |
| PCB (qty 10, 2-layer 100x100mm HASL) | ~$0.50 |
| JLCPCB SMT assembly (qty 10, ~30 placements) | ~$5.00 |
| **Total per board (no Olimex BB48R, no Pi Zero)** | **~$19** |
| + Olimex BB48R | $15 |
| + Pi Zero 2 W (optional) | $15 |
| **Total per board (full)** | **~$49** |

---

### KiCad Library Setup

#### Step 1: Install easyeda2kicad

```bash
pip install easyeda2kicad
```

#### Step 2: Convert all LCSC parts to KiCad libraries

```bash
mkdir -p ~/kicad-libs/jlcpcb
cd ~/kicad-libs/jlcpcb

# Bus interface ICs
easyeda2kicad --full --lcsc_id=C6097    # 74LVC574A (U1-U3 input latches AND U7-U9 output latches -- 6 chips total of the same part)
easyeda2kicad --full --lcsc_id=C82393   # 74LVT245A (U4-U6 output drivers, 3 chips)
easyeda2kicad --full --lcsc_id=C5181    # 74LVC14A  (U10/U11 Schmitt inverter for input sniffs)
easyeda2kicad --full --lcsc_id=C129539  # 74LVC06A  (U12/U13 open-drain inverter for output drives)
easyeda2kicad --full --lcsc_id=C6087    # 74LVC125A (U14 daisy-chain non-inverting buffer)

# Power
easyeda2kicad --full --lcsc_id=C7414    # LTC4412
easyeda2kicad --full --lcsc_id=C15127   # AO3401 PMOS
easyeda2kicad --full --lcsc_id=C2480    # SS14
easyeda2kicad --full --lcsc_id=C8466    # SMBJ5.0A
easyeda2kicad --full --lcsc_id=C71976   # 2A polyfuse

# Caps
easyeda2kicad --full --lcsc_id=C19702   # 47uF 25V 1210
easyeda2kicad --full --lcsc_id=C15850   # 10uF 25V 0805
easyeda2kicad --full --lcsc_id=C49678   # 0.1uF 50V 0603
easyeda2kicad --full --lcsc_id=C134716  # 1000uF aluminum polymer
easyeda2kicad --full --lcsc_id=C134694  # 470uF tantalum

# Resistors
easyeda2kicad --full --lcsc_id=C25804   # 10K 0603
easyeda2kicad --full --lcsc_id=C23162   # 4.7K 0603
easyeda2kicad --full --lcsc_id=C21190   # 1K 0603

# LEDs
easyeda2kicad --full --lcsc_id=C84256   # Green 0805
easyeda2kicad --full --lcsc_id=C72038   # Yellow 0805
easyeda2kicad --full --lcsc_id=C72041   # Blue 0805
easyeda2kicad --full --lcsc_id=C84257   # Red 0805
```

This produces three files per LCSC ID: `.kicad_sym`, `.kicad_mod`, and `.step` (3D model).

#### Step 3: Add libraries to your KiCad project

`Preferences → Manage Symbol Libraries → Add` for each `.kicad_sym` file. Same for footprint libraries (`Preferences → Manage Footprint Libraries`).

#### Step 4: Install KiCad-JLCPCB-Tools plugin

`Tools → Plugin and Content Manager → search "JLCPCB"` → install. Right-click any component → JLCPCB Tools → Set LCSC Part.

#### Step 5: Make symbols for parts NOT in the JLCPCB library

These need to be drawn or imported separately:

| Part | Where to find KiCad symbol |
|------|---------------------------|
| Olimex BB48R sockets (J2, J3) | Use generic `Connector_Generic:Conn_01x27` × 2 (or build a custom symbol with the EXT1/EXT2 pin labels from this doc) |
| DIN 41612 J1 | Search KiCad's built-in `Connector` library for `DIN41612` -- the 3x32 variant exists |
| Pi Zero header J4 | `Connector_Generic:Conn_02x20_Odd_Even` |

---

### Schematic Capture Order (Suggested)

Build the schematic in this order to avoid renumbering or shuffling later:

1. **Power section**: J1 power pins (5V_BUS, GND, +12V if any), D1/D1', F1, C1, C2, C25, D3, BB48R J3 VBUS/VSYS, U15+PMOS+F2, C6-C9, then 3V3 from BB48R J2 pin 3, C4, C5
2. **BB48R sockets**: Drop in J2 (EXT1) and J3 (EXT2), label every pin with the GPIO and the net per the BB48R Header Pin Map table
3. **DIN 41612 connector J1**: Drop in J1, label every pin with the bus net per the DIN 41612 table
4. **Input sniff buffers U10, U11 (74LVC14)**: Wire bus control signals → inverter inputs → BB48R sniff GPIOs (J2 pins 24-27 and J3 pins 13-18). U10 ch.1 output (`BAPR_IN_3V3`) also feeds CLK pins of U1/U2/U3.
5. **Input latches U1, U2, U3 (74LVC574)**: Wire BD0-23 from J1 to the D inputs, DBUS0-7 from the Q outputs to J2 pins 16-23, /OE_IN_n from J3 pins 6-8, CLK from `BAPR_IN_3V3` (output of U10 ch.1)
6. **Output latches U7, U8, U9 (74LVC574)**: Wire DBUS0-7 from J2 pins 16-23 to the D inputs, OE tied to GND, CLK from `LATCH0/1/2` (J3 pins 9-11), Q outputs to internal nets `OBUF{0,1,2}_{0..7}`
7. **Output drivers U4, U5, U6 (74LVT245)**: Wire `OBUF{0,1,2}_{0..7}` to A0-A7 inputs, BD0-23 from B0-B7 to J1, DIR tied HIGH to 3V3, OE from `BD_OE_BUS_n` (J3 pin 12)
8. **Output drive buffers U12, U13 (74LVC06)**: Wire BB48R drive GPIOs → inverter inputs → bus signals (open-drain to J1)
9. **Daisy-chain pass-through U14 (74LVC125)**: Wire INIDENT/INGRANT from J1 → U14 → OUTIDENT/OUTGRANT to J1, OE controlled by J3 pins 26-27
10. **Pi Zero header J4**: Wire SPI0 (J2 pins 8-11), INT pair (J2 pins 4-5), 5V_PIZERO, GND
11. **MODE_SELECT jumper J5**: 1x3 header with shunt, pull-up to 3V3 via R10
12. **Pull resistors**: R1-R12 per the table
13. **LEDs**: LED1-LED5 always populated, LED6-9 optional
14. **Decoupling**: One 0.1 µF cap per IC VCC pin (C10-C24, total 15), plus distributed bulk caps C25-C27
15. **ERC**: Run electrical rules check, fix all warnings (every IC must have power)
16. **Annotate**: Refresh annotation, verify the RefDes table above matches what KiCad assigned
17. **PCB layout**: Switch to PCB editor, place components, route, run DRC

---

### Cross-References

- **Architecture**: `HARDWARE.md (was CONTROLLER-DESIGN.md)` -- the why behind every decision
- **Bus signal reference**: `BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)` -- authoritative ND-100 bus signal documentation
- **Olimex datasheet**: `Olimex-rp2350/RP2350-PICO2-BB48-user-manual.pdf` -- BB48R hardware reference
- **Pin allocation**: see "Pin Allocation Summary" section in `HARDWARE.md (was CONTROLLER-DESIGN.md)`

## RetroCoreLabs card connector conventions (decision 2026-11-27)

*(Was `hardware/kicad/rev1/vector-rev1/CONNECTOR-CONVENTIONS.md`.)*

Applies to every RCL card: LOKI, LOKI-CPU, the control-panel board and anything later.
The goal is that any two cards (or a CYD) can be joined with a stock straight cable.

### 1. UART / console — CYD "P1" pinout, seen from the card itself

Reference: ESP32 Cheap Yellow Display P1
(https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md).

| Pin | Name | Meaning on *this* card |
|---|---|---|
| 1 | 5V  | 5 V **out** via ~500 mA polyfuse + series Schottky (source-only, never back-fed) |
| 2 | TX  | this card's UART TX (default), through 1 kΩ |
| 3 | RX  | this card's UART RX (default), through 1 kΩ |
| 4 | GND | ground |

- Connector: 4-pin 1.25 mm Molex PicoBlade or compatible, SMD right-angle (LOKI: Megastar ZX-MX1.25-4PWT,
  LCSC C7430470, on the Molex 53261-0471 footprint; the Molex part, C240847, was out of stock).
- Logic: 3.3 V.
- **Straight 1:1 cable, no crossover anywhere** (not on the board, not in the cable). Two cards with
  this pinout therefore meet TX-to-TX; **one end swaps TX/RX in software**:
  - the *host* card (LOKI, LOKI-CPU) swaps; the *peripheral* (CYD, panel board) keeps its native
    mapping — the CYD's GPIO1/GPIO3 are hard-wired to its CH340, so the CYD must not swap;
  - ESP32-S3: `uart_set_pin(port, tx_io, rx_io, …)` with the two IOs exchanged (GPIO matrix);
  - RP2350: PIO UART on any two pins; Tang FPGA: pin constraint / RTL parameter / register.
- **1 kΩ series resistors on both lines are mandatory on every card.** Until firmware has decided who
  swaps, both ends may drive the same line (also the ESP32 ROM prints on U0TXD at boot); the worst
  case is \(3.3\,\text{V} / 2\,\text{k}\Omega \approx 1.6\,\text{mA}\) — harmless. They also tame
  contention with the CYD's CH340 when its USB is plugged in.
- Pin-1 power: two supplying cards joined 1:1 simply diode-OR; a CYD draws roughly 100–250 mA [estimate].
- ESD: TVS array on TX, RX and 5V (LOKI: USBLC6-2SC6, LCSC C7519).
- Silkscreen next to the connector: `1 5V 2 TX 3 RX 4 GND`, pin-1 mark.

LOKI implementation (Companion sheet): J6, ESP32-S3 IO43 (U0TXD) → R33 1 kΩ → J6.2, IO44 (U0RXD)
← R34 1 kΩ ← J6.3, 5V_LOCAL → F2 (Littelfuse 1206L050/15YR, C315893) → D5 (SS34) → J6.1, U17 TVS.
Default firmware for LOKI talking to a CYD: swap (IO44 = TX, IO43 = RX).

### 2. Qwiic / STEMMA QT (I²C)

| Pin | Signal |
|---|---|
| 1 | GND |
| 2 | 3V3 |
| 3 | SDA |
| 4 | SCL |

- Connector: JST SH 4-pin 1.0 mm, SM04B-SRSS-TB (LCSC C160404). Standard SparkFun/Adafruit pinout —
  no swapping, any Qwiic/STEMMA QT module plugs straight in.
- Pull-ups 4.7 kΩ to the 3V3 that powers the I²C master (LOKI: the ESP32-S3's own 3V3, so the
  bus can never back-power an unpowered ESP).
- LOKI implementation: J7, SDA = ESP32-S3 IO17, SCL = IO18, R35/R36 4.7 kΩ, U18 USBLC6-2SC6.

### 3. Pmod (Digilent 12-pin) — compatibility note

Your FPGA Pmods use the Digilent Pmod Interface Specification: 2×6 pin header, 2.54 mm (100 mil).

| Pin | Top row | Pin | Bottom row |
|---|---|---|---|
| 1 | IO1 | 7  | IO5 |
| 2 | IO2 | 8  | IO6 |
| 3 | IO3 | 9  | IO7 |
| 4 | IO4 | 10 | IO8 |
| 5 | GND | 11 | GND |
| 6 | VCC (3.3 V) | 12 | VCC (3.3 V) |

The signal meaning of IO1–IO8 depends on the Pmod type (SPI type 2/2A, UART type 3/4, I²C type 6,
GPIO type 1). A host connector built to this pinout with GPIO-matrix-capable pins (ESP32-S3) can serve
any type in firmware.

#### LOKI rev1: J10 "ESP32 DEBUG" — debug breakout, holes only (DNP, 2026-11-28)

> **Decision 2026-11-28: J10 is a debug breakout, not a Pmod port.** In the crate the C connector is
> at the bottom, and the component side faces right. LOKI's bottom edge therefore points **down**,
> into the bottom support, so a Pmod module plugged into J10 can never be used in the crate. A Pmod
> socket will most likely never be fitted. The holes stay because the 8 spare ESP32-S3 signals + GND/3V3
> are useful for bench debugging (scope probe, Dupont pins). The Pmod pin order is kept only so a Pmod
> *can* be used on the bench. See `HARDWARE.md (was LOKI-MECHANICAL.md)`.

- **Footprint:** plain 2×6 2.54 mm holes, `Connector_PinHeader_2.54mm:PinHeader_2x06_P2.54mm_Vertical`.
  It sits right of the ESP32-S3 mini, between the ESP and the bus connector: pin 1 at x 150.5, y 142.0,
  and the lowest pad edge is about 6.3 mm from the bottom board edge (outside the 5 mm clear strip). Plated holes only: not assembled,
  excluded from BOM and CPL. Silkscreen reads "ESP32 DEBUG 3V3 ONLY", with a signal name next to every hole.
- **Bench use only:** solder **straight male pins** for a scope probe or Dupont wires.
- **Layout:** odd pins (1, 3 … 11 = IO1 IO2 IO4 IO5 GND 3V3) form the lower row, with square pad 1 at
  the left. Even pins (2, 4 … 12 = IO6 IO9 IO3 IO14 GND 3V3) form the upper row. The table below keeps
  the Pmod numbering (Pmod n = J10 odd pin for 1–6, J10 even pin for 7–12).

| Pmod pin | Signal | Pmod pin | Signal |
|---|---|---|---|
| 1 | ESP IO1 (ADC1) | 7  | ESP IO6 (ADC1) |
| 2 | ESP IO2 (ADC1) | 8  | ESP IO9 (ADC1) |
| 3 | ESP IO4 (ADC1) | 9  | ESP IO3 (strap: do not hold at boot) |
| 4 | ESP IO5 (ADC1) | 10 | ESP IO14 |
| 5 | GND | 11 | GND |
| 6 | ESP_3V3 (S3 mini LDO) | 12 | ESP_3V3 |

- **3.3 V only.** The pins are bare ESP32-S3 GPIOs with no series resistors or ESD parts. Never apply 5 V.
- All 8 signals come from the S3 mini's two pin rows nearest the board edge, so the traces are short.
  Still unused on the S3 mini: IO15, IO16, IO21, IO33–IO38.

### 4. J_LA — logic-analyzer probe header (LOKI J8)

Optional 2×10 2.54 mm header for a Saleae Logic16 on the ND-bus signals the RP2350 cannot see
(BREQ, BINT10–13, OUTIDENT, OUTGRANT, INCONTR, OUTCONTR) plus 7 reference signals.
Pins 1–8 = CH0–7, 9/10 = GND, 11–18 = CH8–15, 19/20 = GND. Full description, Saleae settings,
signal-integrity notes and JLC/hand-solder options: `HARDWARE.md (was J_LA-LOGIC-ANALYZER.md)`.

## J_LA — optional logic-analyzer probe header (LOKI rev1)

*(Was `hardware/kicad/rev1/vector-rev1/J_LA-LOGIC-ANALYZER.md`.)*

Schematic reference **J8** (value "J_LA Logic16 probe (shrouded 2x10)"), Backplane sheet. Board: next
to J1, pin 1 at (181.2, 63.0) mm, between the bus data latches (U4–U6) and J1. Top silkscreen "J_LA"
above the box; pin legend on the bottom silkscreen.

**Connector: shrouded, keyed 2×10 IDC box header** (DIN 41651 style). The plastic shroud with its
centre key slot only accepts a keyed 20-pin IDC ribbon plug the right way round, so a cable or adapter
cannot be fitted reversed or offset by a row. Pin 1 is marked by the triangle on the shroud and on the
silkscreen. The key slot faces the latches (away from J1).

### Purpose

Debug view of the ND-bus (5 V, active-low, open-collector) signals that **the RP2350 never sees**,
plus a few reference signals so a Saleae capture can be lined up with an RP2350 PIO trace.

Everything else on the card is captured by the firmware itself: LOKI firmware gets a *trace mode*
(one spare PIO state machine sampling the GPIOs into a RAM ring buffer via DMA, with trigger, dumped
over USB as sigrok/VCD — based on e.g. gusmanb *LogicAnalyzer* / *sigrok-pico*). A PIO block reads a
32-GPIO window (GPIO 0–31 or 16–47 on the RP2350B); the firmware pin map must keep the traced pins in
one window.

### Pinout (2×10, 2.54 mm, odd/even — standard IDC ribbon numbering)

| Pin | Ch | Signal (bus side) | Pin | Ch | Signal (bus side) |
|---|---|---|---|---|---|
| 1 | CH0 | BREQ (J1 C12) | 2 | CH1 | BINT10 (J1 A15) |
| 3 | CH2 | BINT11 (J1 C15) | 4 | CH3 | BINT12 (J1 A16) |
| 5 | CH4 | BINT13 (J1 C16) | 6 | CH5 | OUTIDENT (J1 C22) |
| 7 | CH6 | OUTGRANT (J1 C23) | 8 | CH7 | INCONTR (J1 A21) |
| 9 | — | **GND** | 10 | — | **GND** |
| 11 | CH8 | OUTCONTR (J1 C21) | 12 | CH9 | BDAP (J1 C18) |
| 13 | CH10 | BDRY (J1 A19) | 14 | CH11 | BINPUT (J1 A18) |
| 15 | CH12 | BIOXE (J1 C19) | 16 | CH13 | BMEM (J1 C20) |
| 17 | CH14 | BMCL (J1 B20) | 18 | CH15 | BAPR (J1 A20) |
| 19 | — | **GND** | 20 | — | **GND** |

Pins 1–8 = CH0–7, 11–18 = CH8–15, so the Logic16 leads go on in order; one GND pair per 8 channels.
With a 20-way ribbon, cable wire *n* = pin *n* (wire 1 = red stripe = pin 1).

**Connecting the Logic16:** recommended is a keyed 20-pin IDC ribbon to a small breakout (2×10 box
header in, 0.1" single-row pins out labelled CH0–15/GND) so the Logic16 lead harness plugs in by
channel. The Logic16's individual 0.1" lead sockets also fit inside the shroud directly, but then the
keying no longer protects you; check pin 1.

- **CH0–CH8 are invisible to the RP2350:** BREQ and BINT10–13 are only driven by LOKI (MOSFETs Q5-Q9, since 2026-11-30), so
  the wired-OR bus level from other cards is never read back. OUTIDENT/OUTGRANT are LOKI's daisy-chain
  outputs (U14). INCONTR→OUTCONTR is a pass-through (R25).
- **CH9–CH15 are also seen by the RP2350** (as `*_IN` after the receivers). Use them to line up the
  two captures in time.
- All are **bus level, active-low**: low = asserted.
- Not included: BD0–BD23. LOKI firmware logs the data when it latches it. For raw traffic between
  other cards, use a backplane extender card (future).

### Saleae Logic16 setup

- Threshold: the **1.8–3.6 V setting** (high ≥ 1.4 V, low ≤ 0.7 V). Do **not** use the 5 V setting:
  it needs ≥ 3.6 V for a high, which a terminated open-collector bus may never reach. (ND's 1988
  "ND-100-BUS termination" sheet confirms it: idle lines rest at 3.4 V (control) and 3.0 V (BD).)
- Inputs tolerate 0–5 V continuously (−0.9…6 V absolute), so the 5 V bus is safe.
- Sample rate: 12.5 MS/s with all 16 channels (80 ns resolution). Fewer channels sample faster
  (up to 100 MS/s with 2 channels).
- Ground: use both GND pins of each group.

### Signal integrity — does the header add noise?

No meaningful effect, unpopulated or with the Logic16 attached:

- **Stub length:** the header sits beside J1. The longest straight-line path from a J1 pin to the
  header is about 50 mm (OUTGRANT); most are 30–40 mm. Propagation delay on FR-4 is about 7 ps/mm, so
  the worst stub is \(50 \times 7 \approx 350\) ps one way. A stub only causes visible reflections when
  that delay is more than about 1/6 of the edge time, i.e. for edges faster than
  \(6 \times 0.35 \approx 2.1\) ns. ND-bus edges are much slower: rising edges come from the
  termination pull-ups (tens of ns), and falling edges are slowed by the heavily loaded backplane.
- **Capacitive load:** about 0.1 pF/mm of trace plus about 1 pF for the header pin, so ≲ 6 pF per
  line. The bus has tens to hundreds of pF of backplane and card load, so this is a small fraction.
  The Logic16 (and any ribbon) adds its own load only while connected: a few pF input capacitance plus
  roughly 1 pF/cm of ribbon. Keep the ribbon short (≤ 15–20 cm) for the same reason.
- **Crosstalk / pickup:** the stubs will be routed over the solid In1 GND plane, with a GND pair every
  8 channels. Unpopulated pads are electrically insignificant.
- Routing rule for the layout: keep J_LA stubs short and direct, branch them off near the J1 pins, and
  route them over the GND plane, not parallel to the latch-enable strobes.

These are estimates (typical FR-4 figures, ND-bus edge rates not yet measured on real hardware). A
quick scope check of BDRY/BDAP edges with and without the Logic16 attached on the first board
confirms them.

### Assembly option — JLCPCB or hand-solder

The part is in the schematic with full ordering data, so either way works:

- Part: CONNFLY **DS1013-20SSiB1-B-0**, 2×10 2.54 mm shrouded straight box header, **LCSC C109406**
  (through-hole). KiCad footprint `Connector_IDC:IDC-Header_2x10_P2.54mm_Vertical` (body 8.9 × 33.1 mm).
  Confirm on the LCSC page that the photo shows the shrouded box header before ordering.
- **Let JLCPCB fit it:** leave J8 selected in the BOM/CPL upload. It is a through-hole part, so it
  needs **Standard PCBA** (not Economic) and adds JLC's THT/hand-solder fee. Only worth it if the
  order is Standard PCBA anyway.
- **Solder it yourself (suggested for a single debug board):** in JLC's BOM step, untick/"do not
  place" J8. The pads and silkscreen are on every board; solder a header (straight or right-angle)
  onto just the board you debug. Alternatively set J8 to DNP in KiCad before exporting the BOM.
- Mechanical: the box header is about 9 mm tall above the board, and the ribbon plug adds more.
  Check it against the neighbouring card slot in the crate. With the cable plugged in, the debug card
  may need an empty slot next to it, or a right-angle box header on that one board.

## LOKI rev1 — mechanical orientation in the ND-100 crate (noted 2026-11-28)

*(Was `hardware/kicad/rev1/vector-rev1/LOKI-MECHANICAL.md`.)*

### What we know (observed by Ronny on the machine)

- The **C connector is at the bottom of the backplane** (lowest of the A/B/C positions).
- Cards are inserted **with the component side facing right** (seen from the front of the crate).
- LOKI connects to **C only**. It is 100 × 100 mm, much smaller than an original ND card (367 × 280 mm,
  A + B + C, with a metal U-frame that goes 3–4 mm into the card guides). LOKI is deliberately kept small
  and cheap: no A/B connectors, no ejector levers, no U-frame. It must just be light enough not to fall
  out. Some support may be added in a later revision.

### What that means for the board (KiCad top view = component side)

| KiCad board edge | Direction in the crate | Notes |
|---|---|---|
| Right edge, x = 200 (J1, DIN 41612 C) | **Rear**, into the backplane | Only mechanical support. |
| Left edge, x = 100 | **Front** of the crate | LEDs, J6 UART, J7 Qwiic, Olimex and ESP32 USB. Deep inside the slot, so only reachable with the crate open or on an extender. |
| Top edge, y = 50 | **Up** | Free space above (the rest of the slot). |
| Bottom edge, y = 150 | **Down**, toward the bottom card guide / support | Sits at or near the bottom of the slot because C is the lowest connector. |

### Consequences

1. **J10 is a debug breakout, not a Pmod port.** Near the bottom edge, a right-angle Pmod socket would
   point down into the bottom support, so a plugged-in Pmod can never work in the crate, and none will
   be fitted. J10 was therefore changed to a plain 2×6 hole footprint labelled **"ESP32 DEBUG"** and
   moved up, so its pads end about 6.3 mm from the bottom edge, outside the 5 mm clear strip. The 8 spare ESP32-S3 signals plus GND/3V3
   remain for bench debugging (scope probe, Dupont pins). The Pmod pin order is kept only as a convention.
2. **Board edges match the original card, at both ends of the connector** (see the next section).
3. **Nothing may stick out past the top or bottom edge.** Whichever of the two ends up in a card guide,
   anything that must stick out of the board in its own plane belongs on the front edge.

### Edge distances and clear strips (decided 2026-11-28)

Measured on a photo of an original card (ND 3010 floppy / terminal interface, component side). The row
of C-connector solder pins was used as the ruler (32 pins at 2.54 mm pitch = 8.37 px/mm in the board
plane). The connector's mounting ear was **not** used: it sits above the board, and the camera angle
shifts it by about 1.9 mm in that photo. Annotated measurement: `c-connector-bottom-edge.png`.

| Distance | Original card (photo, ±0.4 mm) | LOKI rev1 |
|---|---|---|
| Last C pin (32) → card edge | 10.0 mm (most likely 0.4 in = 10.16 mm) | **9.86 mm** |
| First C pin (1) → opposite end | not visible (card continues) | **9.86 mm** (same rule, in case C is the top connector) |

- **Outline:** x 100.2–200.0, y 50.74–149.2 = 99.8 × 98.46 mm. J1 pin 1 is at y 60.60, pin 32 at y 139.34.
  The edges are deliberately 0.2–0.3 mm short of the measured original, to allow for tolerance.
- **Clear strips:** 5 mm along the top edge and 5 mm along the bottom edge carry no parts and no pads.
  The only exception is J1 itself, exactly as on the original card. This makes the card usable whether
  C turns out to be the top or the bottom connector of the backplane. On the original card the nearest
  chips are about 5.7 mm from the edge.
- **Consequences for the placement** (picture: `loki-placement-after-move.png`; options considered:
  `esp32-placement-options.png`):
  - The latch block (U1–U9) starts 5 mm below the top edge.
  - The Olimex sits 3.9 mm lower than before.
  - The ESP32-S3 module sits directly below the Olimex and ends 5 mm above the bottom edge.
  - The small parts that used to sit between the Olimex and the ESP32 (C2–C7, R21, R22, R30–R32, D4)
    are now **under the Olimex module**, between its two socket rows, each next to its pin. On standard
    8.5 mm sockets the module clears the board by about 11 mm, and it unplugs. For that reason the
    courtyards cover only the two socket strips. The sockets are two parts: **J2** = row EXT1 (module
    pins 1–27, the row next to the ESP32) and **J3** = row EXT2 (module pins 28–54, the row next to the
    latches). Their pads keep the module's pin numbers. The module's outline, pin-1 mark and 3D model
    are a board-only footprint, MOD1.
  - The ESP32-S3 mini is socketed the same way since 2026-11-28, so that JLCPCB can fit everything but
    the two modules: **J4** = rows A+B (the two rows next to the bottom edge) and **J5** = rows C+D (the
    two rows next to the Olimex), each a 2×8 socket 8.5 mm high, on the same 32 holes as before (no pad
    moved, no track changed). Pads keep the module's names A1–D8. The module's outline and pin-1 mark
    are the board-only footprint MOD2; the old part A1 is gone.
- **Drill holes:** every through-hole pad is 1.0 mm (J1 solder pins and all 0.64 mm square header pins),
  and J1's mounting holes are 2.85 mm. J2 and J3 were checked against Olimex's own board file
  (`docs/olimex/PICO2-BB48_Rev_A.kicad_pcb`): 27 + 27 pins, 2.54 mm pitch, rows 15.24 mm apart, 1.0 mm drill.
- **Still worth a caliper check before ordering:** on a real card, measure from the end of the C
  connector's plastic body to the card edge. Expected: about 2.5 mm. Also measure the depth of the guide groove.

### Routing (rev1, routed 2026-11-28)

Picture: `loki-routed.png` (front copper red, back copper blue). KiCad's design rules check with
schematic parity on the routed board: **0 unconnected, 0 errors, 0 warnings**, both planes filled.

#### Layers and rules

| Layer | Use |
|---|---|
| F.Cu | Parts and signals, mostly the runs across the board (left–right) |
| In1.Cu | GND plane, one unbroken piece |
| In2.Cu | +3V3 plane, one unbroken piece |
| B.Cu | Signals, mostly the runs up and down, and the 5 V trunk |

Rules as in the project file: 0.15 mm track, 0.15 mm clearance, vias 0.6 mm with a 0.35 mm drill,
0.2 mm copper to board edge. The board has 8.0 m of track (4.2 m front, 3.8 m back) and 502 vias:
411 on signals, 61 from GND pads and 30 from +3V3 pads into the planes.

> **2026-11-30:** the schematic now has new bus drivers (2× TSSOP-48 74LVT16245B instead of 3× SOIC-20W,
> 9 SOT-523 MOSFETs, U13/U6/LED4/R37/J9 removed). The placement and routing described here are of the board
> **before** that change; they must be redone. See `docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`.

#### Where copper is kept away from the edges

| Edge | Rule used when routing | As routed |
|---|---|---|
| Top (up) | No track within 3.0 mm | Nearest track is 4.4 mm from the edge |
| Bottom (down, toward the guide) | No track centre within 2.9 mm | Nearest track centre is 2.90 mm from the edge (y 146.30) |
| Rear (J1, backplane) | Only the 5 V trunk behind the connector pins | Trunk copper ends 2.2 mm from the edge; no signal beyond it |
| Front | Project rule only (0.2 mm) | Nearest track is 1.5 mm from the edge |
| All four, inner layers | Plane outlines drawn 1.0 mm inside the board edge | GND (In1) and +3V3 (In2) copper ends 1.0 mm from every edge |

- The two planes used to reach 0.2 mm from the edge, which is JLCPCB's minimum. Since 2026-11-28 their
  outlines are the board outline pulled in by 1.0 mm (x 101.2–199.0, y 51.74–148.2), so routing the
  outline or a card guide rubbing the edge cannot reach plane copper. No pad or via lost its plane.
- Silkscreen: every text is at least 1.0 mm high with a 0.15 mm line (60 labels were 0.8–0.9 mm). Four
  keep 0.8 mm wide characters to fit where they are: the J9 pin labels GND, GP3, 3V3 and "R1 R2 R23 R24".

- The bottom margin is 2.9 mm and not 3.0 mm because of the **ESP32 antenna keep-out** (x 128.9–139.3,
  y 117.6–144.8, no copper on any layer). Everything that goes from the ESP32 to J10 has to pass
  between that keep-out and the bottom strip, a channel 1.5 mm high. It carries eight tracks:
  seven of the eight debug lines plus ESP_3V3 (five on the front, three on the back, 0.32 mm apart).
  The eighth debug line (IO5) goes round the top of the keep-out. One more track row was needed than
  a 3.0 mm margin leaves.
- These margins are for the copper only. The 5 mm strips without parts are unchanged.
- If the guide groove turns out deeper than about 2.5 mm (the caliper check above), the bottom
  channel is the place to look first.

#### Supplies

| Net | Width | Route | Copper resistance |
|---|---|---|---|
| 5V_BUS, rows 2 and 31 of J1 | 0.8 mm | One trunk on the back at x 197.4, behind the pin field, joining both rows | 58 mΩ end to end (94 mm) |
| 5V_BUS, row 31 → fuse F1 | 0.8 mm | Front, 10.8 mm | 6.6 mΩ |
| F1 → D1 | 0.8 mm | 2.5 mm, changes layer through one via each way | 4.1 mΩ |
| 5V_LOCAL, D1 – C1 – D3 | 0.8 mm | Front, a few mm | under 1 mΩ |
| 5V_LOCAL → Olimex pin J3.29 | 0.5 mm | Front, between the Olimex socket rows, 94 mm | 92 mΩ (46 mV at 0.5 A) |
| 5V_LOCAL → D4 (ESP32 feed) | 0.5 mm | Branch of the same run, 57 mm | 56 mΩ |
| VBUS, D4 → ESP32 pin | 0.5 mm | 11 mm | 11 mΩ |
| UART_5V and F2 → D5 | 0.4 mm | Front, 7–8 mm each | 8–10 mΩ |
| ESP_3V3 | 0.3 mm | To J7 (76 mm) and to J10 (41 mm) | 125 mΩ and 69 mΩ |
| ±15 V, +12 V, 5 V standby | 0.5 mm | Only the three pins of each J1 row joined; no load on the card | – |
| 5V_BUS to R23, R24, R27 and 5V_USB to R28 | 0.25 mm | Pull-ups and LED resistors, milliamps | – |

- **Sized for 1 A** from the backplane. By the IPC-2221 chart formula (35 µm copper, 10 °C rise) a
  0.8 mm track carries about 2 A and a 0.5 mm track about 1.4 A. These are estimates.
- **F1 is a 2 A-hold fuse.** The F1 → D1 link goes through a single via each way, which the same
  formula puts at about 1.7 A. Double those two vias before relying on more than about 1.5 A.
- GND and +3V3: every surface-mount pad has a 0.3 mm track of about 1 mm to a via into its plane,
  placed under the chip's body where there is one. Each logic chip's 100 nF capacitor is joined
  directly to its supply pin on the front, 0.8–1.4 mm of copper away.

#### Signals

- **Data bus DBUS0–7:** vertical trunks on the back under the two latch columns (U7/U9/U8 and
  U1/U3/U2), with a short front track and a via at each latch pin.
- **BD0–23** (J1 → J8 → 74LVC245 → input latches) and **OBUF** (output latches → 74LVC245) run
  mostly left–right on the front and cross the data-bus trunks there.
- Signal and supply tracks are 1.34 times as long in total as the shortest straight-line trees
  between their pads (about 7.9 m against 5.9 m).
- **Two long ways round:** `OBUF2_5` (U9.14 – U6.7) is 71 mm against 23 mm straight, and `OBUF2_6`
  (U9.13 – U6.8) is 77 mm against 23 mm, 4 vias each. They go around U3, because the space under
  U3 is taken by BD16–23 on the front and the data bus on the back. This does not matter at ND bus
  speeds. Shortening them means moving parts (more room between the latch columns).
- Most vias on one net: OUTIDENT_BUS 13, BDRY_BUS 11.
- Seven right-angle bends remain; there are no sharper ones.

#### Copper under parts

- Tracks run under the **Olimex** on both sides (the module is socketed about 11 mm above the board).
- Tracks run under the **ESP32-S3 module** outside the antenna keep-out.
- The 5 V trunk runs on the back under the body of **J1**.
- The drawings of these three parts were not checked for areas where copper is not allowed.

#### How it was routed

With a scripted grid search (0.3175 mm grid, rip-up and re-route), not by hand: ground and supply
pads first, then the supplies, then the data bus, BD, OBUF and the rest, then passes that take each
net up and lay it again shorter with fewer vias. Every track was measured against the rules as it was
laid, and KiCad's own check decided at the end. The tracks were not reviewed one by one by hand.

## LOKI rev1 KiCad vs. design spec — gap analysis (2026-11-27)

*(Was `hardware/kicad/rev1/vector-rev1/rev1-vs-spec.md`.)*

Sources: `docs/HARDWARE.md (was CONTROLLER-DESIGN.md)` (architecture, "why"), `docs/HARDWARE.md (was SCHEMATIC-CAPTURE.md)`
(bill-of-pins), `src/hal/rp2350-card/nd_bus_pins.h` (firmware pin authority), `docs/FACTS-AND-SOURCES.md (was VERIFIED-FACTS.md)`,
`docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`, README open issues. Compared against the saved rev1 files
(`LOKI.kicad_sch` hierarchy, `LOKI.kicad_pcb`).

### What the card is

ND-100/110/120 backplane peripheral emulator (TAPE-400, floppy DMA, SMD disk; later terminal/HDLC).
Olimex RP2350-PICO2-BB48R socketed module (A2 silicon, E9 erratum) on a 2-layer ~100x100 mm card
with a DIN 41612 3x32 C-connector. BD0-23 is multiplexed through an 8-bit DBUS (GPIO12-19) with
GPIO20-23 trigger sniffs contiguous for a single `IN PINS,12`. Bus side 5 V TTL, active low,
wired-OR control lines with pull-ups on the CPU card/backplane. (ND's 1988 "ND-100-BUS termination"
sheet settles where: on the backplane, at both ends - BD 220/330 Ω, control 180/390 Ω, idle
3.0 V / 3.4 V; a driver sinks about 40 mA per BD line and 50 mA per control line. See
`docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`, "Backplane Termination".)

### Target block list (current spec, with stale-doc corrections applied)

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

### Where rev1 differs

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

### Doc conflicts to resolve before capture

1. BB48R EXT1 pin order: `fabrication/gen_bb48.py` + CONTROLLER-DESIGN power section say pin 1 = +3.3 V,
   pin 3 = 3V3_EN; SCHEMATIC-CAPTURE says pin 1 = 3V3_EN, pin 3 = +3.3 V. Verify on the module
   (continuity / Olimex KiCad source) — swapping these feeds 3V3 into the EN pin or vice versa.
2. Open-drain buffer: 74LVC07 (CONTROLLER-DESIGN, firmware, VERIFIED-FACTS) vs 74LVC06 (SCHEMATIC-CAPTURE).
   Polarity and reset-safe pull direction depend on it.
3. /BINT drive: latched via LE_INT (current) vs direct GPIO39/40/2/3 (SCHEMATIC-CAPTURE rows, stale).
4. Pull-down values: SCHEMATIC-CAPTURE 10 k vs E9 requirement <= 8.2 k (use 4.7 k).
5. SCHEMATIC-CAPTURE internal refdes drift (e.g. "U7" used for the 74LVC14 in CLK notes, "U8/U9/U10"
   in J2/J3 tables) vs its own allocation table (U10-U14).

## LOKI CPU mode — feasibility with one RP2350-PICO2-BB48R

*(Was `hardware/kicad/rev1/vector-rev1/CPU-MODE-ANALYSIS.md`.)*

Status: analysis / proposal (not yet in the schematic). Source of bus facts:
`docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)` (ND-120 3202D CPU card traces). Current LOKI wiring taken
from the rev1 netlist (`hardware/kicad/rev1/vector-rev1/LOKI.net`).

### 1. What "CPU mode" has to be

A test-rig bus master that replaces the ND-100/120 CPU card in slot 1 so that LOKI device cards can
be exercised without a real CPU. It must:

- generate **IOX/IOXT** read/write cycles and **IDENT PLxx** cycles,
- act as the **BCU**: grant DMA (BREQ → OUTGRANT chain), optionally generate **refresh** (BREF),
- **watch interrupts** BINT10–13, 15,
- do **master clear** (BMCL) at start-up,
- optionally **answer memory cycles** itself when no ND memory card is fitted (DMA targets).

Out of scope: running SINTRAN / executing ND instructions, cycle-exact timing, the front-panel
lines (LOAD, STOP, CONTINUE, RESTART, PANREQ), BMINH power sequencing.

### 2. Signal inventory (CPU card's view) vs. what LOKI rev1 has

| Signal | J1 pin | CPU must | LOKI rev1 today | Gap |
|---|---|---|---|---|
| BD0–23 | A/C/B 3–10 | drive addr+data, read data | 3× in-latch, 3× out-latch, 3× 245 | none |
| BAPR | A20 | drive + read back | GPIO41 → '07, GPIO20 ← '14 | none |
| BDAP | C18 | drive (mem write) + read | GPIO44 → '07, GPIO22 ← '14 | none |
| BDRY | A19 | read (and drive as memory) | GPIO42 → '07, GPIO23 ← '14 | none |
| BINPUT | A18 | read (and drive) | GPIO43 → '07, GPIO36 ← '14 | none |
| **BIOXE** | C19 | **drive** | input only (GPIO21) | **driver** |
| **BINACK** | B19 | **drive** | input only (GPIO34) | **driver** |
| **BMEM** | C20 | **drive** | input only (GPIO33) | **driver** |
| **BMCL** | B20 | **drive** (reset) | input only (GPIO35) | **driver** |
| **BREF** | A12 | drive (only if ND DRAM cards fitted) | not connected | **driver** |
| **RUN** | B14 | drive (status, optional) | not connected | driver (optional) |
| **OUTIDENT** | C22 | **originate** IDENT chain | U14 pass-through only | **generator** |
| **OUTGRANT** | C23 | **originate** GRANT chain | U14 pass-through only | **generator** |
| **BREQ** | C12 | **read** | output only (GPIO45 → '07) | **input** |
| **BINT10–13** | A15, C15, A16, C16 | **read** | output only (U16 → '06) | **4 inputs** |
| **BINT15** | C17 | read | not connected | **input** |
| BPERR | B18 | read (memory error, optional) | not connected | input (optional) |
| INIDENT / INGRANT | A22 / A23 | not used in slot 1 | inputs | — |
| LOAD/STOP/CONTINUE/RESTART/PANREQ | B12–B16, A17 | panel inputs | not connected | out of scope |

**Missing: 6 open-drain drivers, 2 chain generators, 7 inputs = 15 signals.**

### 3. GPIO budget

All 48 GPIOs are allocated or owned by the module (rev1 netlist):

- 8 internal data bus (DBUS0–7), 7 latch/OE strobes, 5 bus inputs + 6 more inputs via U11,
  5 open-drain outputs, 2 daisy OE, LE/OE for the interrupt latch, 7 for the ESP32 link/reset.
- GPIO8 = module PSRAM CS, GPIO9/10/11/24 = module microSD, GPIO25 = module status LED.
- GPIO3 = MODE jumper.

So 15 extra **direct** GPIOs are impossible. The way LOKI already solves this for BD0–23 and BINT —
put slow/strobe signals on **latches hanging off the 8-bit internal bus DBUS** — also solves CPU mode.

### 4. Proposed design (fits one BB48R)

Three extra chips, all part numbers already in the rev1 BOM (no new LCSC numbers):

| New | Part (LCSC) | Function |
|---|---|---|
| **U17** | 74LVC574 (same as U1) | **CPU control latch**, D = DBUS0–7, CLK = `LE_CTL` |
| **U18** | 74LVC245 (C6080, DIR fixed B→A) | **CPU status buffer**, A side → DBUS0–7, /OE = `OE_STAT_n` |
| **U19** | 74LVC07 (C6049) | 6 open-drain bus drivers fed from U17 |
| (U14) | existing 74LVC125, 2 spare gates | OUTIDENT / OUTGRANT generators |

#### U17 control latch → bus

| Bit | Net | Driver | Bus |
|---|---|---|---|
| Q0 | CTL_BIOXE_n | U19 '07 | /BIOXE (C19) |
| Q1 | CTL_BINACK_n | U19 '07 | /BINACK (B19) |
| Q2 | CTL_BMEM_n | U19 '07 | /BMEM (C20) |
| Q3 | CTL_BREF_n | U19 '07 | /BREF (A12) |
| Q4 | CTL_BMCL_n | U19 '07 | /BMCL (B20) |
| Q5 | CTL_RUN_n | U19 '07 | /RUN (B14) |
| Q6 | GEN_IDENT_n | U14 spare gate /OE, A = GND | /OUTIDENT (C22) |
| Q7 | GEN_GRANT_n | U14 spare gate /OE, A = GND | /OUTGRANT (C23) |

Firmware disables the existing pass-through gates (`OE_DAISY_IDENT_n`, `OE_DAISY_GRANT_n` high) in CPU
mode, so only the generator gate drives OUTIDENT/OUTGRANT (point-to-point, R23/R24 pull them high when
released).

#### U18 status buffer ← bus

| Bit | Input |
|---|---|
| 0 | /BREQ (C12) |
| 1–4 | /BINT10, /BINT11, /BINT12, /BINT13 |
| 5 | /BINT15 (C17) |
| 6 | /BPERR (B18) |
| 7 | MODE strap (J5) |

LVC inputs are 5 V tolerant, as for the existing 245s. Bonus: in device mode LOKI can also *monitor*
BREQ/BINT (useful for diagnostics).

#### Hardware interlock and GPIOs

- **J5 MODE jumper drives U17 /OE directly** (10 k pull-up; jumper fitted = CPU mode = outputs
  enabled). With the jumper open, U17 can never drive anything, whatever the firmware does — a real
  ND crate is protected from a CPU-mode bug.
- Pull-ups on the six U19 inputs and the two U14 /OE inputs keep every new driver released while U17
  is disabled or at power-up (~8 resistors, or two 4× arrays).
- The MODE strap is read through U18 bit 7, which **frees GPIO3**.
- New strobes: `OE_STAT_n` on **GPIO3** (module 2.2 k pull-up keeps U18 off at boot) and `LE_CTL` on
  **GPIO25** (the module LED acts as a weak pull-down, so CLK idles low; the LED flickers on writes).
- **Net GPIO cost: 0** beyond GPIO3 + GPIO25.

### 5. Timing reality

The handshake inputs (BDRY, BINPUT, BAPR, BDAP) and BAPR/BDAP/BDRY/BINPUT outputs stay on direct
GPIOs, so PIO can react to them in tens of ns. BIOXE/BINACK/BMEM/BREF/IDENT/GRANT go through U17, so
each change is one DBUS write (~20–40 ns at 150 MHz PIO), time-shared with the BD data path.

Estimated IOX output cycle: 3 address writes + 3 data writes + 2 control writes + BDRY wait →
roughly 0.5–1.5 µs, versus 200–320 ns on a real ND-100. That is protocol-correct and well inside the
8 µs bus timeout, but **not cycle-exact** — acceptable for a test bench driver. A refresh cycle every
15 µs (only needed with real ND DRAM cards) costs a few % of bus time.

### 6. Things CPU mode needs outside LOKI

- **Bus pull-ups/termination.** On a real system the CPU card carries the pull-ups for BREQ, BINT,
  LOAD/STOP/… and (per the 3202D traces) the 4.7 k BD pull-up networks. A LOKI in slot 1 does not
  have them. Put them on the **test backplane** (it is a separate PCB in the plan anyway), rather than
  as a fitted/unfitted option on LOKI — that keeps one LOKI BOM for JLCPCB.
  **Correction (2026-11-30):** ND's "ND-100-BUS termination" sheet (General Product Information,
  30 June 1988; typed out in NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`) puts
  the bus termination on the **backplane**, at both ends: BD0–23 220 Ω to +5V / 330 Ω to GND
  (idle 3.0 V); 20 control lines 180/390 Ω to +5V (idle 3.4 V); BREF, BDRY, BINACK, BMCL, BMEM,
  BMINH 180/390 Ω to +5V standby; PA0–3 and the three daisy-chain pairs not terminated. So the
  pull-ups that hold the bus up are not a CPU-card feature; the 3202D's own pull-ups (read from its
  traces) sit in parallel with them. A test backplane built to that sheet (as ND-Schematics'
  4-slot `324409` backwiring is) already gives CPU mode its termination, and every driver on the
  bus must then sink about 50 mA per control line / 40 mA per BD line at a valid LOW.
- **Memory.** With no ND memory card, the CPU-mode LOKI must answer DMA memory cycles itself (BMEM +
  BDRY + data) — possible with the existing device-mode response path, firmware only.
- Front panel signals are not supported (would need another '245 and pull-ups).

### 7. Cost on the board

| Item | Amount |
|---|---|
| ICs | +2 SOIC-20, +1 SOIC-14 (all existing LCSC parts) |
| Passives | +3 × 100 nF, ~9 resistors |
| Area | ≈ 420 mm² incl. courtyards (fits the empty top-left area of the 99.8 × 99.8 mm board) |
| Routing | DBUS to 2 more chips (9 loads total), ~14 more J1 nets (A12, B14, B18, C17 new; BIOXE, BINACK, BMEM, BMCL, BREQ, BINT10–13 get a second connection) |
| Layers | realistic on 4 layers; very tight on 2 |
| Firmware | PIO cycle generator, software BCU (BREQ → GRANT), refresh timer, IDENT sequencer |

### 8. Verdict

**Possible with one BB48R.** The 8-bit internal bus already used for BD and BINT can carry the
missing control and status signals through one more latch and one more buffer. The cost is three
cheap ICs already in the BOM, about a dozen passives, GPIO3 + GPIO25, a hardware interlock via the
MODE jumper, and a bus-master firmware that is slower than a real ND CPU but protocol-correct.

What it is not: a drop-in ND-100 CPU replacement — no instruction execution, no panel, not
cycle-exact, and it relies on the test backplane for bus termination.

Decision points:
1. Add CPU mode to rev1 (U17/U18/U19 + interlock), or keep rev1 controller-only and reserve the
   space/pins for rev2?
2. Is refresh (BREF) needed, i.e. will the test rig contain real ND DRAM memory cards?
3. Will the test backplane carry the bus pull-ups/termination? (A backplane built to ND's 1988
   termination sheet does - see the correction in §6.)

---

## Part 2 — Which board should be the CPU? (dual LOKI vs. Olimex CPU card vs. Tang CPU card)

### 9. What a CPU card is, electrically (ND-120 3202D, from the C-connector reference)

The CPU card is the **mirror image** of a controller: what is an input on LOKI is an output on the
CPU card, and it also carries the bus **pull-ups** that controllers rely on. (Correction 2026-11-30:
what controllers rely on is the **backplane** termination at both ends of the bus, per ND's 1988
"ND-100-BUS termination" sheet - see §6. The CPU-card pull-ups below are in parallel with it. In the
table, PANREQ (A17) is named SEMRQ and BPERR (B18) BPARERR on that sheet; the A17 name is an open
disagreement between ND's 1980 and 1988 tables.)

| Group | Signals | CPU card drive / receive |
|---|---|---|
| Data/address | BD0–23 | tri-state push-pull out (74AS648), latched in (74ALS534); **4.7 k pull-ups ×24 on the CPU card** |
| Open-collector outputs | BAPR, BINPUT, BDAP, BMEM, BREF, BMCL, RUN, BMINH, PANREQ | '07 / '06 / '38 style |
| Tri-state push-pull outputs | BIOXE, BINACK, BDRY, OUTIDENT, BERROR | 74F241 (enabled only in its own bus phase) |
| Push-pull output | OUTGRANT | 74F00 (point-to-point daisy chain) |
| Inputs **with pull-up on the CPU card** | BREQ, BINT10–13, BINT15, LOAD, STOP, CONTINUE, RESTART | 74F244 + pull-ups (10 lines) |
| Inputs without pull-up (read-back) | BAPR, BDAP, BDRY, BINPUT, BPERR, PANREQ | 74F244 |

About **46 distinct bus lines** (24 BD + ~22 control), plus ~34 pull-up resistors that live on the
CPU card. With the LOKI-style 8-bit internal bus, the host needs about **32 pins**:
15 for the BD path (DBUS0–7, 3× OE_IN, 3× LE_OUT, BD_OE), ~14 direct fast handshake lines
(BAPR, BDAP, BDRY, BINPUT in/out, BIOXE, BINACK, BMEM, OUTIDENT, OUTGRANT, BREQ) and ~3 strobes for a
slow control latch + status buffer (BREF, BMCL, RUN, BMINH, BINT, panel lines, BPERR).

### 10. The three options

| | **A. Dual-mode LOKI** | **B. Dedicated CPU card, Olimex BB48R** | **C. Dedicated CPU card, Tang Nano 20K** |
|---|---|---|---|
| What runs the "CPU" | RP2350 firmware (bus-protocol generator) | RP2350 firmware (protocol generator, or a software ND-100 emulator using the 8 MB PSRAM) | **FPGA ND-120 core** (nd-120 repo) — real instruction execution |
| Pins needed / available | 15 extra signals squeezed into a full 48-pin map via latch + buffer | ~32 (+7 ESP link) of 48 — **comfortable**, fast lines can all be direct | ~32 of **34** usable Tang header balls — **fits, but no spare** |
| Bus timing | 0.5–1.5 µs per cycle (control lines go through a latch) | ~real ND timing possible (PIO, direct lines) | real ND timing, cycle-accurate possible |
| Pull-ups / termination | not on LOKI (would need a BOM variant) → must be on the test backplane | **on the card**, as on a real CPU card | **on the card** |
| (2026-11-30) | ND 1988 sheet: termination belongs on the **backplane** for all three options | same | same |
| Push-pull outputs (BIOXE, BINACK, OUTIDENT…) | open-drain stand-ins | proper tri-state drivers ('125/'244) | proper tri-state drivers |
| Memory for DMA tests | RP2350 answers memory cycles | RP2350 / PSRAM answers memory cycles | Tang's on-package SDRAM |
| New PCB | no (rev1 grows +3 ICs, tight on 100×100) | yes | yes |
| Re-use from LOKI | everything | Backplane, BusData slices, BusControl sheets, power entry, firmware PIO/HAL | same hardware sheets; firmware replaced by Verilog |
| Level conversion 3.3 V ↔ 5 V TTL | as LOKI (LVC, 5 V-tolerant inputs) | same | same (Tang I/O is 3.3 V LVCMOS, not 5 V tolerant — everything through LVC parts) |
| Risk / effort | low HW, medium FW, compromises LOKI layout | medium HW (mostly copy), medium FW | medium HW (copy), **high** FPGA effort, depends on the ND-120 core's maturity |
| What you get | a bench exerciser for device cards | a fast bench exerciser; could grow into an emulator | a real ND-120 CPU replacement card |

### 11. Recommendation

1. **Keep LOKI controller-only.** It stays 99.8 × 99.8 mm, one BOM, routable, and focused. Keep J5
   as a CONFIG jumper (e.g. "never drive the bus" safe-boot). Reserve nothing else.
2. **Make the CPU a separate card**, designed once as a "mirror LOKI": same J1 footprint, same
   BD slice architecture, but with the CPU-side drivers (tri-state BIOXE/BINACK/BDRY/OUTIDENT,
   push-pull OUTGRANT, open-drain BAPR/BMEM/BREF/BMCL/RUN) and the ~34 CPU-card pull-ups on board.
3. **Pick the brain by goal:**
   - If the goal is **running real ND software** on a modern CPU card → **C (Tang Nano 20K)**. It is
     what the nd-120 core and the existing Tang rig are heading towards. Budget the 34 balls
     carefully (§9 needs ~32); a bigger Gowin board would remove the squeeze.
   - If the goal is **testing LOKI cards soon** → **B (Olimex)**. Same MCU, toolchain and PIO
     know-how as LOKI, plenty of pins, can be built before the FPGA core is ready.
   - Both can share the same bus-interface schematic; only the module footprint and pin map differ.

## LOKI-CPU — analysis of a dedicated ND-100/120 CPU-slot card

*(Was `hardware/kicad/rev1/vector-rev1/LOKI-CPU-CARD-ANALYSIS.md`.)*

Status: architecture analysis, no schematic yet. Working name **LOKI-CPU**. Bus facts from
`docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)` (ND-120 3202D CPU traces); LOKI facts from the rev1 netlist.
Companion to `HARDWARE.md (was CPU-MODE-ANALYSIS.md)` (which compared dual-mode LOKI vs. separate card).

> **Correction (2026-11-30) - bus termination is on the backplane.** ND's "ND-100-BUS termination"
> sheet (General Product Information, 30 June 1988; typed out in NDInsight
> `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`) terminates the bus on the **backplane** at
> both ends: BD0–23 220 Ω to +5V / 330 Ω to GND (idle 3.0 V); 20 control lines (including BREQ,
> BINT10–13/15, LOAD, RESTART, CONTINUE, STOP) 180/390 Ω to +5V (idle 3.4 V); BREF, BDRY, BINACK,
> BMCL, BMEM, BMINH 180/390 Ω to +5V standby; PA0–3 and the daisy-chain pairs not terminated. The
> "CPU-card pull-ups" below copy what the 3202D carries; they are not what holds the bus up, and on a
> backplane built to that sheet LOKI-CPU does not need them (each one only adds about 1 mA to every
> driver's sink load). Whether to keep them is **open**. Every driver on the bus must sink about
> **50 mA** per control line (49.1 mA at 0.4 V) and **40 mA** per BD line (39.4 mA at 0.4 V).
> Pin names: A17 is PANREQ in the 1980 table but SEMRQ on the 1988 sheet (open disagreement); B18
> BPERR is BPARERR on the 1988 sheet.

### 1. Purpose and scope

A card for the **CPU slot** of an ND-100 crate / LOKI test backplane that does everything the bus
sees from the 3202D CPU card:

- master IOX/IOXT, IDENT PLxx and memory cycles; answer DMA memory cycles when no ND memory card is
  fitted,
- be the **BCU**: arbitrate BREQ, originate the OUTGRANT and OUTIDENT daisy chains,
- generate BREF (refresh), BMCL (master clear), RUN, BMINH,
- receive BINT10–13/15, BPERR and the panel lines LOAD/STOP/CONTINUE/RESTART/PANREQ,
- carry the **CPU-card pull-ups** (BD0–23 and the ten wired-OR control inputs).

Brain: either a **Tang Nano 20K** (ND-120 core from the nd-120 repo → real instruction execution) or an
**Olimex RP2350-PICO2-BB48R** (bus exerciser / software emulator). One PCB, host-agnostic (§4).

### 2. Signal list — what the CPU card drives and receives

| Signal | J1 | CPU card role | 3202D driver | LOKI-CPU driver | Host class |
|---|---|---|---|---|---|
| BD0–23 | A/C 3–10, B 3–10 | drive addr+data / read data | 74AS648 3-state / 74ALS534 | 3× 74LVC574 out-latch + 3× 74LVC245 / 3× 74LVC574 in-latch | muxed (DBUS) |
| BAPR | A20 | drive + read back | 7407 OC | 74LVC07 | fast direct |
| BDAP | C18 | drive + read back | 7438 OC | 74LVC07 | fast direct |
| BMEM | C20 | drive | 7438 OC | 74LVC07 | fast direct |
| BINPUT | A18 | drive + read back | 7407 OC | 74LVC07 | fast direct |
| BIOXE | C19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BINACK | B19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BDRY | A19 | read; drive only when the card answers as memory | 74F241 3-state / '244 in | 74LVC125 (enable only in own phase) + '14 in | fast direct |
| OUTIDENT | C22 | originate IDENT chain | 74F241 3-state | 74LVC125 | fast direct |
| OUTGRANT | C23 | originate GRANT chain | 74F00 push-pull | 74LVC125 (always enabled) | fast direct |
| BREQ | C12 | read (arbiter) | 74F244 + pull-up | 74LVC14 + 4.7 k pull-up | fast direct |
| BREF | A12 | drive | 7407 OC | 74LVC07 | control latch |
| BMCL | B20 | drive + read back | 7406 OC | 74LVC07 | control latch / status |
| RUN | B14 | drive | 7407 OC | 74LVC07 | control latch |
| BMINH | B23 | drive (power sequencing) | 7407 OC | 74LVC07 | control latch |
| BERROR | B21 | drive (reserved) | 74F241 | 74LVC125 | control latch |
| PANREQ | A17 | drive + read | 7438 OC / '244 | 74LVC07 + status | control latch / status |
| BINT10–13, 15 | A15, C15, A16, C16, C17 | read | 74F244 + pull-ups | status buffer + 4.7 k pull-ups | status (polled) |
| LOAD, RESTART, CONTINUE, STOP | B12, B13, B15, B16 | read (panel) | 74F244 + pull-ups | status buffer + 4.7 k pull-ups | status |
| BPERR | B18 | read | 74F244 | status buffer | status |
| INIDENT / INGRANT | A22 / A23 | not used in the CPU slot | — | NC (or test point) | — |
| INCONTR → OUTCONTR | A21 → C21 | reserved chain | — | 0 Ω pass-through (as LOKI R25) | — |
| PA0–3, BLANK, BCRQ | — | I/O cards only | — | NC | — |
| POW SENSE | A/B/C 29 | power-fail detect (BINT14 internal) | analogue | optional comparator → status | status |

Totals: 24 BD lines + 26 control lines. **Pull-ups on the card:** 24 × 4.7 k on BD (6 × 4-resistor
arrays) + 10 × 4.7 k on BREQ, BINT10–13/15, LOAD, RESTART, CONTINUE, STOP. Values follow the 3202D
BD networks (4.7 k); the control-input pull-up value is not in the reference — 4.7 k assumed.

### 3. Block diagram

```
 host module          host-side translators        bus-logic domain (3.3 V)          ND bus (5 V TTL)
 (Tang / Olimex)      VCCA = host VCCIO            (LOKI glue, proven)               J1 DIN41612 3x32
 ┌──────────┐  DBUS0-7 ┌───────────┐  DBUS0-7  ┌─ 3× 574 out-latch → 3× 245 ─┐    BD0-23 + 24× 4.7k
 │          │◄───────►│ 74LVC8T245 │◄────────►├─ 3× 574 in-latch  ◄──────────┤◄─► 
 │  FPGA /  │ strobes │ 74LVC1T45/ │ strobes   ├─ ctrl 574 → '07 / '125 ─────┤──► BREF BMCL RUN BMINH BERROR
 │  RP2350  │────────►│ 2T45 / 4T  │──────────►├─ status 245 ◄─ '14 ◄────────┤◄── BINT, panel, BPERR (+pull-ups)
 │          │ fast IO │            │ fast IO   ├─ '07 / '125 / '14 ──────────┤◄─► BAPR BDAP BMEM BINPUT BIOXE
 └──────────┘◄──────►└───────────┘◄─────────►└─────────────────────────────┘    BINACK BDRY OUTIDENT OUTGRANT BREQ
```

### 4. Voltage levels — 3.3 V or 1.8 V host

**Tang Nano 20K:** Sipeed's datasheet/schematic state the header banks run at **VCCIO 3.3 V** and are
**not 5 V tolerant**; the repo's `nd120_tang20k_rig.cst` already uses `LVCMOS33` on all 34 balls.
That is *[to confirm on your board's schematic]* — and other candidate FPGA boards (Primer 25K,
Mega) do have 1.8 V banks. So the card is designed not to care:

- **Bus-logic domain fixed at 3.3 V** — the same 74LVC574/245/07/125/14 glue as LOKI. It must stay
  ≥ 3.0 V: at 1.8 V its push-pull highs (BD, BIOXE, BINACK, OUTIDENT, OUTGRANT) would be below the
  2.0 V TTL V_IH. LVC inputs and open-drain outputs tolerate the 5 V bus; push-pull 3.3 V highs meet
  TTL levels (as on LOKI).
- **Host-side dual-rail translators** between host and glue, A side powered from the host's own
  VCCIO pin (1.65–3.6 V or wider), B side 3.3 V:
  - DBUS0–7 (bidirectional): **74LVC8T245** (direction pin from host, or SN74AXC8T245),
  - strobes and fast lines (unidirectional): **74LVC1T45 / 2T45 / 4T245**-class.
  With a 3.3 V host these are just buffers; with a 1.8 V host they translate. One PCB, any host.
- Optional upgrade: make the three BD transceivers **74LVC8T245 with VCCB = 5 V**, giving real 5 V
  push-pull highs like the 74AS648. Not required (LOKI uses 3.3 V highs).
- Translator propagation adds ≈ 4–8 ns per stage — small against the ND bus's ~100 ns windows.

*Verify LCSC/JLC stock for the translators before committing; they are typically "extended" parts.*

### 5. Host pin budget (LOKI-style 8-bit internal bus)

| Group | Pins |
|---|---|
| DBUS0–7 (+ DBUS direction for the 8T245) | 9 |
| OE_IN_0–2, LE_OUT_0–2, BD_OE | 7 |
| Fast outputs: BAPR, BDAP, BMEM, BINPUT, BIOXE, BINACK, OUTIDENT, OUTGRANT | 8 |
| Fast inputs: BDRY, BINPUT, BAPR read-back, BREQ | 4 |
| BDRY output + its enable | 2 |
| Control latch LE (+ /OE held off by pull-up until init) | 1 |
| Status buffers ×2 (BINT ×5, panel ×5, BPERR, BMCL, POW-fail, spare) /OE | 2 |
| **Total** | **≈ 33** |

- **Tang Nano 20K: 34 usable header balls → fits with ~1 spare.** Moving BAPR read-back and BDRY-out
  enable onto the status/control latches buys 2 more. Tang's USB-UART/JTAG are on the on-board
  BL616, not on the headers.
- **Olimex BB48R: 48 → ~15 spare** (enough to keep the ESP32-S3 link from LOKI if wanted).

### 6. Timing feasibility

- FPGA host: a full IOX cycle is FPGA-clocked (27 MHz osc, PLL to ~100 MHz); latch writes take one
  clock, so ND-native 200–320 ns CPU cycles and ~550 ns DMA cycles are achievable; refresh every
  15 µs costs ~2 % bus time.
- RP2350 host: PIO at 150 MHz, latch writes ~10–30 ns; ND-native timing achievable for the fast
  handshake; IDENT/DMA arbitration in PIO + C.
- 8 µs bus timeout must be implemented by the card (abort + BINT14-equivalent to the core).

### 7. Size, layers and BOM (estimate)

| Item | Qty |
|---|---|
| BD path: 74LVC574 ×6, 74LVC245 ×3 | 9 |
| Control: 74LVC07 ×2, 74LVC125 ×2 (or '244 ×1 + '125 ×1), 74LVC14 ×1, control 574 ×1, status 245 ×2 | 8 |
| Host translators: 74LVC8T245 ×1, 4T/2T/1T45 ×3–4 | 4–5 |
| Pull-ups: 6 × 4-array (BD) + 10 discrete, decoupling ~22 × 100 nF, bulk | ~45 |
| Host module | Tang Nano 20K (hand-fit on 2 × 20-pin sockets) or BB48R |
| J1 DIN41612 3×32 male horizontal (TE 5650473-5, as LOKI) | 1 |

≈ 21 ICs, ~5500 mm² of parts incl. J1 and module → **fits 100 × 100 mm on 4 layers** (inner GND +
3.3 V/5 V), tight. Same JLCPCB process as LOKI; the module is a hand-fit/socketed part.

### 8. Re-use from LOKI rev1

Copy as-is: Backplane sheet (J1 + pinout + supply naming), BD slice sheet (574/245 ×3), power entry
(F1, OR-ing diodes, TVS), placement pattern (slices beside J1 rows 3–10, control beside rows 12–23).
Change: BusControl becomes the mirror (drivers ↔ receivers swapped, '125 tri-state drivers, chain
originators), plus CPU pull-ups, control latch, status buffers, host translators.

### 9. What LOKI-CPU cannot do on its own

- Execute ND software — only with the Tang + ND-120 core (its maturity is the main project risk).
- Front panel UI: lines are received, but a panel (or a USB/serial "virtual panel") is separate.
- Memory: if no ND memory card is fitted, memory lives in the host (Tang SDRAM / BB48R 8 MB PSRAM).

### 10. Open questions

1. Host: **Tang Nano 20K** (real ND-120) or **Olimex** first? (One PCB can't easily carry both
   footprints; pick one, keep the translator-isolated interface so the other can follow.)
2. Board size: stay ≤ 100 × 100 mm (cheapest JLC tier) or allow larger for easier routing?
3. Will ND DRAM memory cards be in the test crate (decides BREF and memory emulation)?
4. Front panel / POW SENSE power-fail detection needed in rev A?
5. Confirm the Tang Nano 20K header VCCIO on your board's schematic (expected 3.3 V).

---

### 11. Control panel as a separate board (serial link to the host)

Idea: the ND front-panel controls — key switch (e.g. LOCK), push-buttons (STOP, LOAD, CONTINUE,
RESTART, MCL), indicators (RUN, …) — live on a **panel board** that talks to the LOKI-CPU host over a
serial link. The panel is emulated; the CPU core sees the same events it would get from the real lines.

#### What moves where

| Function | Original ND path | With a panel board |
|---|---|---|
| STOP, LOAD, CONTINUE, RESTART | wired-OR bus lines B16, B12, B15, B13 (CPU crate) | panel buttons → link → core; bus lines kept **pulled up** on LOKI-CPU, not received in rev A |
| MCL (master clear) button | panel → CPU → BMCL | panel → link → core → BMCL driver (already on the card) |
| Key switch (LOCK/ON/STANDBY) | panel-internal (disables buttons) | panel MCU logic; state reported over link |
| RUN lamp | CPU drives RUN (B14) | still driven on the bus **and** reported to the panel |
| PANREQ | panel ↔ CPU semaphore (A17) | handled in the link protocol; bus line kept pulled up (optional driver) |
| Lamps / displays | panel hardware | panel MCU drives LEDs/display from link messages |

The **bus lines stay terminated** (pull-ups on LOKI-CPU), so any diagnostic card that drives them still
sees correct levels; receiving them can be added later via the second status buffer (fit/no-fit).

#### Link choice

| Link | Host pins | Notes |
|---|---|---|
| SPI | 4 (SCK, MOSI, MISO, CS) + IRQ | fast, but fragile over a ~0.5–1 m ribbon to the crate front |
| **UART** | **2** (TX, RX) | 1–3 Mbaud is far more than a panel needs; easy framing; tolerant of cable length |
| UART over **RS-485** | 2 | add a transceiver pair for a long / noisy run; same firmware |
| I²C to expanders | 2 | panel without an MCU (PCA9555 etc.); fine at 100–400 kHz, short cable only |

**Decision (2026-11-27): UART (optionally RS-485)** with a small MCU on the panel board (RP2040 / ESP32-S3).
That MCU does debouncing, key-lock logic, LEDs/display, and can also offer a USB or Wi-Fi "virtual
panel". SPI is fine for the Olimex host (pins to spare) but costs the Tang 2 pins it does not have.

#### Effect on the Tang pin budget (§5)

| Change | Pins |
|---|---|
| Panel lines no longer received → one status buffer instead of two | −1 |
| Panel link (UART) | +2 |
| Move BAPR read-back and BDRY-out enable onto status/control latch | −2 |
| **New total** | **≈ 32 of 34** (2 spare) |

With SPI instead of UART it would be 34 of 34 — no spare, not recommended on the Tang.

#### Panel board sketch

- MCU (RP2040 or ESP32-S3), key switch, 5–8 push-buttons, RUN + status LEDs, optional address/data
  display (LED matrix or OLED).
- Connector to LOKI-CPU: 4–6 pins (TX, RX, GND, +5 V or +3.3 V, optional RESET/IRQ); 3.3 V logic on
  both ends, so no level shifting (the LOKI-CPU host-side translators handle a 1.8 V host).
- Power from the crate via LOKI-CPU, or USB-C on the panel itself.
- Open: which buttons/indicators the real ND-100/120 panel has, so the emulation matches it.


#### Panel / console connector — modelled on the CYD "P1" serial port (decision 2026-11-27, revised)

Reference: ESP32 Cheap Yellow Display (ESP32-2432S028R) `P1`, per
https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md — a **4-pin 1.25 mm**
(Molex PicoBlade-style / "JST 1.25") connector: **VIN (5 V), TX, RX, GND**; 3.3 V logic; on the CYD
the TX/RX lines are ESP32 GPIO1/GPIO3, shared with its CH340 USB-serial chip.

**RetroCoreLabs UART connector convention (applies to every card: LOKI, LOKI-CPU, panel, CYD):**
every card uses *exactly* the CYD P1 pinout **seen from the card itself** — no crossover on any board,
no crossover cable. See `HARDWARE.md (was CONNECTOR-CONVENTIONS.md)` for the shared rule set.

| Pin | Name | Net on any RCL card | Direction (from this card) |
|---|---|---|---|
| 1 | VIN | `UART_5V` (5 V via polyfuse; may be source or sink, see below) | power |
| 2 | TX  | `UART_TX` — this card's UART TX (through 1 kΩ) | out (default) |
| 3 | RX  | `UART_RX` — this card's UART RX (through 1 kΩ) | in (default) |
| 4 | GND | GND | — |

Rules:

- **Straight 1:1 cable, TX meets TX.** Two cards with the identical pinout put TX on TX; the link is
  made by one end **swapping TX/RX in software**. Convention: the *host/master* card (LOKI, LOKI-CPU)
  swaps; the *peripheral* (CYD, panel board) keeps its native mapping. On the CYD this matters because
  its GPIO1/GPIO3 are hard-wired to the CH340 — the CYD side should not swap.
- How to swap: Tang FPGA — any pin can be TX or RX (constraint / RTL parameter / runtime register);
  RP2350 — **PIO UART** on any two pins; ESP32-S3 — UART signals routed through the GPIO matrix
  (`uart_set_pin(…, tx=IOx, rx=IOy)` with the two pins exchanged).
- **1 kΩ series resistors on both lines are mandatory on every card.** Before firmware has decided
  which end swaps, both ends may drive the same line; through 2 × 1 kΩ that is \(3.3\,\text{V} / 2\,\text{k}\Omega \approx 1.6\,\text{mA}\)
  — harmless. They also limit contention with the CYD's CH340 when its USB is plugged in.
- **Power (pin 1):** a card that supplies the link feeds `UART_5V` from its 5 V rail through a ~500 mA
  polyfuse **and a series Schottky** (source-only: pin 1 can never back-feed the card). Two supplying
  cards joined 1:1 then simply diode-OR, whichever rail is higher wins. A CYD draws roughly
  100–250 mA at 5 V (backlight dominated) [estimate — measure].
- **Levels:** 3.3 V both sides. On a 1.8 V host the two lines go through the host-side translators
  (74LVC1T45/2T45) like every other host signal.
- **ESD:** low-capacitance TVS array on TX/RX and on `UART_5V` (user-plugged connector at the crate front).
- **Silkscreen:** "1 5V  2 TX  3 RX  4 GND" next to the connector, pin-1 marker.
- **Host pins:** 2 (UART TX/RX) — already counted in the Tang budget (§11: ≈ 32 of 34).
- Optional 5th function (CYD has none on P1): if a panel RESET/IRQ is wanted later, add it on a
  separate connector rather than breaking P1 compatibility.
- JLC: SMD right-angle 1.25 mm 4-pin PicoBlade-compatible header; verify pin-1 orientation against a
  CYD cable before ordering.

## Original controller design: board sections

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### Overview

This document describes the hardware design for an **ND-100 controller card** based on the **Raspberry Pi RP2350B** microcontroller. The card is intended to emulate multiple peripheral devices for the ND-100/ND-110/ND-120 systems, plugging into a standard slot on the shared backplane via the C connector.

**Target device emulations:**

| Device | Interrupt Level | Notes |
|--------|----------------|-------|
| Floppy disk | 10 / 11 | PIO + DMA |
| SMD disk | 10 / 11 | PIO + DMA |
| Terminal | 10 / 12 | PIO only |
| HDLC | 13 | PIO + DMA, fastest path |

The card must support all four ND-100 bus cycle types from the bus signal reference:

- **IOX/IOXT** (programmed I/O) - read and write to device registers
- **IDENT PLxx** - interrupt identification via daisy-chain
- **Interrupt generation** - asserting BINT 10-13
- **DMA transfers** - memory read and write as bus master

See [BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)](BUS-PROTOCOL.md) for the complete bus signal reference and cycle protocols.

> **Drawing the schematic?** Jump straight to **[HARDWARE.md (was SCHEMATIC-CAPTURE.md)](HARDWARE.md)** -- it has every IC pin, every connector pin, every reference designator, every net name, and verified LCSC part numbers in one single-page reference. This document (HARDWARE.md (was CONTROLLER-DESIGN.md)) explains the **why**; HARDWARE.md (was SCHEMATIC-CAPTURE.md) is the practical bill-of-pins.

---

### Selected Hardware Module: Olimex RP2350-PICO2-BB48R

The controller card uses the **Olimex RP2350-PICO2-BB48R** as the MCU subsystem. The Olimex board plugs into our PCB via headers; everything else on the card is **surface mount**.

#### Module Specifications

| Feature | Value |
|---------|-------|
| MCU | RP2350B (48 GPIO variant) |
| Flash | **16 MB QSPI** |
| PSRAM | **8 MB QSPI** (BB48R variant only) |
| **SD Card** | **Micro SD card slot ON BOARD** |
| GPIO exposed | All **48 GPIO** (GP0-GP47) |
| USB | **USB-C** data and power |
| Buttons | **BOOT and RESET on board** |
| Status LED | On board, GPIO25 (`User_Led`) |
| UEXT connector | pUEXT 1.0 mm pitch (debug/expansion) |
| Qwiic/Stemma | I2C connector |
| Dimensions | 69 x 18 mm |
| Pin spacing | 15.24 mm (0.6") -- compatible with standard 0.1" headers |
| Open source hardware | **Yes** -- KiCad files, schematic, manual provided |
| Power | On-board DCDC 3.3V @ 2A continuous (3A peak) |
| Order codes | RP2350-PICO2-BB48 (no PSRAM/SD), RP2350-PICO2-BB48R (with PSRAM + SD) |

#### Why BB48R is the Right Choice

1. **SD card on board** -- no external SD slot needed on our PCB
2. **BOOT and RESET buttons on board** -- no external buttons needed
3. **USB-C connector** -- modern, robust, handles firmware updates and virtual serial
4. **Status LED on board** (GPIO25) -- free heartbeat indicator
5. **Open source hardware** with full KiCad files and schematic
6. **PSRAM included** -- 8 MB for floppy/SMD/HDLC buffer caching
7. **3.3V regulator** at 2A -- ample power for level shifters and our circuitry

#### PCB Integration: Headers + Surface Mount

The Olimex BB48R is a **through-hole module** with 0.6" (15.24 mm) row spacing. It plugs into our PCB via female pin headers. Everything else on the card is **surface mount** for compactness and reliability.

| Section | Mount Type |
|---------|-----------|
| Olimex BB48R module | Through-hole female headers (the module itself is socketed) |
| Level shifters (74LVC245, 74LVC14, 74LVC07, 74LVC125) | **SMD** (SOIC-14/16/20 or TSSOP) |
| Latches (74LVC574, 74LVT245) | **SMD** (SOIC-20/TSSOP) |
| Pull resistors and bypass caps | **SMD** (0603 or 0402) |
| LEDs | **SMD** (0805) |
| C connector (DIN 41612) | Through-hole (PCB-mount male right-angle) |
| Status LEDs | **SMD** (0805) |

##### Olimex BB48R Connector Footprint

The BB48R has two pin rows (EXT1 and EXT2), each 27 pins long, spaced 15.24 mm apart. On our PCB:

| PCB Footprint | Detail |
|---------------|--------|
| 2x female pin sockets, 27-pin each | 0.1" pitch, 0.6" row spacing |
| Or one 54-pin DIP socket | Some assemblers prefer single socket |
| Module orientation | USB-C connector facing away from C connector |

The female sockets allow the Olimex board to be **removed and replaced** if needed. The Olimex board itself is industrial grade and should not need replacement under normal use.

##### Card-Edge Layout (Suggested)

```
  +---------------------------------------+
  |                                       |
  |    [ Olimex BB48R module socket ]    |   <- 0.6" header rows
  |                                       |
  |                                       |
  | SMD: latches, transceivers, decoder   |
  | SMD: 74LVC125 daisy bypass            |
  | SMD: status LEDs                      |
  |                                       |
  | <Power supply: 5V from bus, 3.3V       |
  |  from BB48R or local LDO>             |
  |                                       |
  +============== C connector ============+   <- DIN 41612 male, right-angle
            (96 pins, 5V ND-100 bus)
```

The DIN 41612 C connector is at the bottom edge for plugging into the ND-100 backplane. The Olimex module is mounted on the top portion of the card, well away from the bus connector for signal integrity.

#### Pin Reservation Analysis (Verified from Manual)

Analysis of the official Olimex BB48R user manual (Sept 2025) confirms these pin reservations:

| GPIO | Function | Source |
|------|----------|--------|
| **GPIO8** | PSRAM CS (`QMI_CS1n`) | 8 MB QSPI PSRAM |
| **GPIO9** | SD card CS (`SPI1_CSn`) | Micro SD slot |
| **GPIO10** | SD card CLK (`SPI1_SCK` / `SD_CLK`) | Micro SD slot |
| **GPIO11** | SD card CMD/MOSI (`SPI1_TX` / `SD_CMD`) | Micro SD slot |
| **GPIO24** | SD card DATA0/MISO (`SPI1_RX` / `SD_DAT0`) | Micro SD slot |
| **GPIO25** | User LED (`User_Led`) | Status LED on board |
| **Total reserved** | **6 GPIO** | |

USB, RESET, BOOTSEL, and the QSPI flash all use dedicated pins or QSPI lines outside the GPIO pool, so they consume **zero** user GPIO.

#### Available GPIO Blocks

| Block | Pins | Notes |
|-------|------|-------|
| GPIO0-7 | 8 pins | Available; shared with pUEXT/Qwiic connectors but those are optional |
| GPIO8-11 | 0 | **Reserved** for PSRAM and SD card |
| GPIO12-23 | 12 pins | Free, contiguous |
| GPIO24-25 | 0 | **Reserved** for SD DAT0 and User LED |
| GPIO26-31 | 6 pins | Free, contiguous (LOW bank end) |
| GPIO32-47 | 16 pins | Free, contiguous (HIGH bank, all of it) |
| **Total available** | **42 GPIO** | |

#### Critical Finding: 24-bit Contiguous BD Bus is NOT Possible

The reserved pins (GPIO8-11 for PSRAM/SD, GPIO24 for SD DAT0) **fragment the LOW bank**:

```
  GPIO0-7  : free (8 pins)
  GPIO8-11 : RESERVED (4 pins) ← gap
  GPIO12-23: free (12 pins)
  GPIO24-25: RESERVED (2 pins) ← gap
  GPIO26-31: free (6 pins)
  GPIO32-47: free (16 pins) ← in HIGH bank
```

**There is NO 24-pin contiguous block in a single bank**. Possible candidates all fail:

| Block | Result |
|-------|--------|
| GPIO0-23 | ❌ blocked by GPIO8-11 |
| GPIO12-35 | ❌ spans LOW (12-31) and HIGH (32-35) banks -- not single-cycle |
| GPIO16-39 | ❌ spans both banks |
| GPIO24-47 | ❌ blocked by GPIO24-25 |

**Conclusion**: **Design 1/4 (Direct GPIO with single-cycle 24-bit BD access) is NOT VIABLE on the BB48R**. The architecture must use a multiplexed BD interface.

#### Confirmed Architecture: Design 2 (8-bit Latched)

Design 2 only needs **8 contiguous GPIO** for the shared 8-bit MCU<->latch bus, which fits perfectly in **GPIO12-19**.

#### Bonus Features (Free)

These board features are usable without additional GPIO cost:

| Feature | Pin | What we get |
|---------|-----|-------------|
| **Micro SD card slot** | GPIO9-11, 24 | Uses SPI1 hardware peripheral. Just call SDK functions. |
| **8 MB PSRAM** | GPIO8 | Uses QSPI. Can be used as XIP memory or via SDK PSRAM API. |
| **User LED** | GPIO25 | Heartbeat / status indicator |
| **BOOT button** | QSPI_CS | Press during reset = USB mass storage mode |
| **RESET button** | RUN | Hardware reset |
| **USB-C** | USB_DP/USB_DM (dedicated) | Firmware update + virtual COM port |
| **UART0 debug** | GPIO0/GPIO1 | Optional serial debug (if not using USB CDC) |

#### Power Supply

| Rail | Source | Notes |
|------|--------|-------|
| VBUS | USB-C | 5V from USB |
| VDD_SYS | USB or external | 5V (input/output) |
| +3.3V | On-board DCDC | 2A @ 3.3V (3A peak) -- enough for level shifters |
| 3V3_EN | Input | Pull to GND to disable 3.3V regulator |

The BB48R provides 3.3V at up to 2A, ample for our level shifters, latches, and LEDs. The +5V for level shifter VCCB side comes from the ND-100 bus connector itself (bus pin 2/31).

#### Complete Pin Allocation

This is the **definitive pin map** for the controller card.

> **CRITICAL DESIGN RULE**: The PIO must read both the 8-bit DBUS (from latches) AND the 4 trigger control signals in a **single PIO IN instruction**. This requires both groups to be **contiguous in the same GPIO bank**. We allocate **GPIO12-23** as one contiguous block: GPIO12-19 = DBUS, GPIO20-23 = trigger signals.
>
> A single `IN PINS, 12` reads all 12 pins in one PIO cycle (~7 ns at 150 MHz). The result is a 12-bit value: lower 8 bits = DBUS data, upper 4 bits = trigger signals (BAPR/BIOXE/BDAP/BDRY).
>
> Crossing the LOW/HIGH bank boundary (e.g., putting DBUS on GPIO28-35 which spans GPIO31->GPIO32) would force two separate operations and break the timing.

##### Trigger Signal Strategy

The 4 most critical input control signals are the **trigger signals** -- they tell the PIO when something is happening on the bus:

| Signal | When Active | What Happens |
|--------|-------------|--------------|
| /BAPR | CPU asserts address strobe | Address phase started, level/address on BD lines |
| /BIOXE | CPU asserts IOX execute | IOX cycle data phase, data on BD lines |
| /BDAP | Bus master asserts data present | Memory cycle data phase, data on BD lines |
| /BDRY | Memory or device asserts data ready | Data response, data on BD lines |

The PIO uses an **external OR gate** to combine these 4 signals into a single trigger that the PIO `wait` instruction can monitor. When ANY trigger is active, the PIO reads the full 12-bit window.

**Other input control signals** are not time-critical -- the C code reads them directly via `gpio_get()` when needed:

| Signal | Why C reads directly |
|--------|----------------------|
| /BINACK | Read during IOX response handshake |
| /BMEM | Read during cycle classification |
| /BMCL | Read during reset handling |
| /BINPUT | Read during cycle classification |
| /INGRANT | Read during DMA grant handshake |
| /INIDENT | Read during IDENT cycle |

##### EXT1 connector (GPIO0-23) - LOW bank, time-critical PIO group

| GPIO | Pin Use | Direction | Buffer | Notes |
|------|---------|-----------|--------|-------|
| GPIO0 | INT_BB48R (from Pi Pico W) | Input | -- | Pi Pico W signals "I have data" (when populated) |
| GPIO1 | INT_PICO (to Pi Pico W) | Output | -- | BB48R signals "wake/command" (when populated) |
| GPIO2 | ESP_RESET_n (LOKI rev1) | Output | -- (Olimex 2.2K pull-up) | Was /BINT 12 direct drive, freed by the LE_INT latch; rev1 uses it to reset the ESP32-S3 companion (EN via R30) |
| GPIO3 | LE_INT (4th latch strobe, LOKI rev1 since 2026-12-01) | Output | -- (Olimex 2.2K pull-up; LOKI R10 4.7K pull-down) | Strobes the /BINT 10..13 mask and the CAPTURE bit (on DBUS) into the 4th 74LVC574 (U16) on its rising edge. Moved here from GPIO39 so that one PIO block (GPIO0-31) reaches DBUS and this strobe. Not driven, the pin sits at 2.25 V = HIGH (open item, `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "Pin swap"). Firmware: `NDB_PIN_LE_INT`. History: /BINT 13 direct drive, then debug LED4/J9, then BERROR_IN (2026-11-30). |
| GPIO4 | SPI0_RX (MISO from Pi Pico W) | Input | -- | Hardware SPI0 |
| GPIO5 | SPI0_CSn (CS to Pi Pico W) | Output | -- | Hardware SPI0 |
| GPIO6 | SPI0_SCK (clock to Pi Pico W) | Output | -- | Hardware SPI0 |
| GPIO7 | SPI0_TX (MOSI to Pi Pico W) | Output | -- | Hardware SPI0 |
| **GPIO8** | **PSRAM CS** | -- | -- | **Board reserved** |
| **GPIO9** | **SD card CS** | -- | -- | **Board reserved** |
| **GPIO10** | **SD card CLK** | -- | -- | **Board reserved** |
| **GPIO11** | **SD card CMD** | -- | -- | **Board reserved** |
| **GPIO12** | **DBUS 0** | Bidir | -- | **PIO read group: bit 0** |
| **GPIO13** | **DBUS 1** | Bidir | -- | **PIO read group: bit 1** |
| **GPIO14** | **DBUS 2** | Bidir | -- | **PIO read group: bit 2** |
| **GPIO15** | **DBUS 3** | Bidir | -- | **PIO read group: bit 3** |
| **GPIO16** | **DBUS 4** | Bidir | -- | **PIO read group: bit 4** |
| **GPIO17** | **DBUS 5** | Bidir | -- | **PIO read group: bit 5** |
| **GPIO18** | **DBUS 6** | Bidir | -- | **PIO read group: bit 6** |
| **GPIO19** | **DBUS 7** | Bidir | -- | **PIO read group: bit 7** |
| **GPIO20** | **/BAPR_IN** (sniff) | Input | 74LVC14 | **PIO read group: bit 8** -- trigger |
| **GPIO21** | **/BIOXE_IN** (sniff) | Input | 74LVC14 | **PIO read group: bit 9** -- trigger |
| **GPIO22** | **/BDAP_IN** (sniff) | Input | 74LVC14 | **PIO read group: bit 10** -- trigger |
| **GPIO23** | **/BDRY_IN** (sniff) | Input | 74LVC14 | **PIO read group: bit 11** -- trigger |

> **GPIO12-23 form one contiguous block of 12 pins** that the PIO reads in a single `IN PINS, 12` instruction.

##### EXT2 connector (GPIO24-47) - LOW bank end + HIGH bank

| GPIO | Pin Use | Direction | Buffer | Notes |
|------|---------|-----------|--------|-------|
| **GPIO24** | **SD card DAT0** | -- | -- | **Board reserved** |
| **GPIO25** | **User LED** | Output | -- | **On-board LED -- heartbeat** |
| GPIO26 | /OE_IN_0 | Output | -- | Read-enable input latch 0 (BD 0-7) |
| GPIO27 | /OE_IN_1 | Output | -- | Read-enable input latch 1 (BD 8-15) |
| GPIO28 | /OE_IN_2 | Output | -- | Read-enable input latch 2 (BD 16-23) |
| GPIO29 | LE_OUT_0 | Output | -- | Latch-enable output latch 0 (BD 0-7) |
| GPIO30 | LE_OUT_1 | Output | -- | Latch-enable output latch 1 (BD 8-15) |
| GPIO31 | LE_OUT_2 | Output | -- | Latch-enable output latch 2 (BD 16-23) |
| GPIO32 | /BD_OE_BUS | Output | -- | Master OE for output 74LVT245 transceivers |
| GPIO33 | /BMEM_IN (sniff) | Input | 74LVC14 | Read directly via gpio_get() |
| GPIO34 | /BINACK_IN (sniff) | Input | 74LVC14 | Read directly |
| GPIO35 | /BMCL_IN (sniff) | Input | 74LVC14 | Read directly |
| GPIO36 | /BINPUT_IN (sniff) | Input | 74LVC14 | Read directly |
| GPIO37 | /INGRANT_IN | Input | 74LVC14 | Read directly |
| GPIO38 | /INIDENT_IN | Input | 74LVC14 | Read directly |
| GPIO39 | BERROR_IN (LOKI rev1 since 2026-12-01) | Input | 74LVC14 (U11) | Bus BERROR~ (Cb21) through U11, **active high**, ~50 ns pulse on bus timeout. Firmware: `NDB_PIN_BERROR_IN`. Was LE_INT until 2026-12-01 (swapped with GPIO3); BERROR is now in the same PIO window (GPIO16-47) as BDRY. |
| GPIO40 | /OE_INT (4th latch output enable, active-low) | Output | -- (10K pull-UP, R11) | Enables the interrupt latch outputs. HIGH (power-up default) = outputs Hi-Z = all /BINT released. Firmware: flush mask 0 via LE_INT, then drive LOW — see the DESIGN UPDATE banner |
| GPIO41 | /BAPR_OUT | Output | 74LVC14 + MOSFET Q1 | Drive BAPR during DMA cycles |
| GPIO42 | /BDRY_OUT | Output | 74LVC14 + MOSFET Q2 | Drive BDRY when responding |
| GPIO43 | /BINPUT_OUT | Output | 74LVC14 + MOSFET Q3 | Drive BINPUT during IOX read response or DMA write |
| GPIO44 | /BDAP_OUT | Output | 74LVC14 + MOSFET Q4 | Drive BDAP during DMA cycles |
| GPIO45 | /BREQ_OUT | Output | 74LVC14 + MOSFET Q5 | Drive BREQ to request DMA |
| GPIO46 | /OE_DAISY_GRANT | Output | -- | Controls 74LVC125 grant pass-through |
| GPIO47 | /OE_DAISY_IDENT | Output | -- | Controls 74LVC125 ident pass-through |

> **Pin allocation now fits**: Removing the TRIGGER_OR pin (no longer needed because PIO does the trigger detection internally) freed GPIO33, which let us shift the layout. With the LE_INT latch (below) the four /BINT levels cost a single strobe pin (GPIO39) instead of four direct-drive pins, freeing GPIO2/3 (GPIO40 is reused as the latch output enable /OE_INT — see the banner). All pins fit without needing a 74HC595 shift register.

> **⚠ DESIGN UPDATE 2026-11-30 — bus drivers sized for the backplane termination (LOKI rev1 schematic).**
> The backplane terminates both ends of every line (control 180/390 Ω, BD 220/330 Ω), so a driver must
> sink ~49 mA (control) / ~38 mA (BD) at ≤ 0.5 V. 74LVC07/06/245 (24 mA) cannot. **Current schematic:**
> control lines BAPR/BDRY/BINPUT/BDAP/BREQ = GPIO → **74LVC14 (U12)** → **DMG1012T N-MOSFET (Q1-Q5)**,
> open drain, polarity unchanged (GPIO LOW = asserted); BINT10-13 = U16 Q0-Q3 → **DMG1012T (Q6-Q9)**,
> bit 1 = asserted (U13 removed); BD0-23 = **2× 74LVT16245B (U4 BD0-15, U5 BD16-23)**; U14 daisy chain =
> **74AHCT125 on 5V_BUS**; INIDENT 1k + 100 pF, INGRANT 1k; **BERROR (Cb21) read on GPIO39** via U11
> (`NDB_PIN_BERROR_IN`, active high; on GPIO3 until 2026-12-01); debug LED4/R37/J9 removed. Wherever this document names 74LVC07,
> 74LVC06 or 74LVC245/74LVT245 as a bus driver, read it through this banner. Numbers, datasheets and
> sources: `docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`. The PCB is not yet updated to this schematic.
>
> **⚠ DESIGN UPDATE 2026-12-01 — LE_INT and BERROR swapped pins (LOKI rev1 schematic).**
> **LE_INT = GPIO3** (was GPIO39), **BERROR_IN = GPIO39** (was GPIO3). Reason: a PIO block reaches
> GPIO0-31 or GPIO16-47 only; with LE_INT on GPIO3 one block does address read, U16 write/strobe and
> data read, and BERROR sits with BDRY and the other handshake lines. Open item: the Olimex module's
> 2.2 kΩ pull-up on GPIO3 against R10. Details: `docs/BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "Pin swap". Wherever
> this document says LE_INT = GPIO39 or BERROR on GPIO3, read it through this banner.
>
> **⚠ DESIGN UPDATE — /BINT drive is LATCHED via LE_INT (2026-07-28, commit 1894caa).**
> **Superseded:** the direct-drive scheme (/BINT 10/11/12/13 each on their own GPIO — 39/40/2/3 —
> through 74LVC07 open-drain). **Current design:** the four levels are LATCHED. The firmware
> (`nd_bus_gpio_set_int()`) keeps a 4-bit mask (bit n = level 10+n), writes it onto the shared
> **DBUS**, and pulses **LE_INT** (GPIO39 then; **GPIO3 since 2026-12-01**) to capture it into a **4th 74LVC574**, whose outputs
> drive /BINT 10..13 through the open-drain buffers. This matches `PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)` §2a and
> the Tang rig (`nd120_tang20k_rig.cst`, `i_le_int` on Pico GPIO3 since 2026-12-02), and **freed GPIO2/3** at
> the time. Firmware authority: `src/hal/rp2350-card/nd_bus_pins.h` (`NDB_PIN_LE_INT`, now 3; on a
> rig that is already wired the LE_INT wire moves from Pico GPIO39 to GPIO3);
> bus behaviour: `BUS-SCENARIOS.md` §6. **We are still in the design phase — no PCB has been
> fabricated — so the direct-drive pin entries below are stale and should be read through this
> banner** (they are being migrated to the LE_INT design; the pin-count freeing of GPIO2/3 is
> the only allocation change).
>
> **UPDATE 2026-11-28 — GPIO40 = /OE_INT (LOKI rev1 PCB, `hardware/kicad/rev1`).** GPIO40 is *not* free:
> it drives the **/OE of the interrupt latch** (U16, 74LVC574) through a **10K pull-UP (R11)**, and the
> latch outputs Q0..Q3 have **10K pull-DOWNs (R17–R20)** on the gates of the **N-MOSFETs Q6–Q9** (2026-11-30;
> was a 74LVC06, U13) that drive /BINT 10..13. Why: a 74LVC574 powers up with *undefined* contents, so with /OE tied low the
> card could assert random interrupts on the backplane until firmware flushes the mask. With /OE_INT the
> outputs stay Hi-Z from power-on → pull-downs → MOSFETs off → all /BINT released. Mask polarity: bit n = 1
> → Qn = 1 → MOSFET on, pulls /BINT(10+n) low = asserted. **Firmware init order:** drive GPIO40 HIGH, flush
> mask 0 (DBUS = 0, pulse LE_INT), then drive GPIO40 LOW. Driving GPIO40 HIGH at any time releases all four
> /BINT lines at once (fail-safe / shutdown). Firmware name: `NDB_PIN_OE_INT` (40) in
> `src/hal/rp2350-card/nd_bus_pins.h`.
>
> **UPDATE 2026-11-28 — LOKI rev1 debug / expansion connectors** (details in
> `docs/HARDWARE.md (was CONNECTOR-CONVENTIONS.md)` and `HARDWARE.md (was J_LA-LOGIC-ANALYZER.md)`):
> - **J6 UART** (PicoBlade 4-pin, CYD "P1" convention) and **J7 Qwiic** (I²C) on the ESP32-S3 companion.
> - **J8 J_LA**: shrouded 2×10 logic-analyzer header with 16 ND-bus control signals (optional fit).
> - ~~**J9** (DNP holes, 2.54 mm): GND / GPIO3 / +3V3, with **LED4** on GPIO3~~ - removed 2026-11-30; GPIO3 is LE_INT since 2026-12-01 (BERROR is on GPIO39).
> - **J10 "ESP32 DEBUG"** = **debug breakout only** (DNP 2×6 2.54 mm holes between the ESP32 and the bus
>   connector, ~6 mm above the bottom edge): 1–6 = IO1 IO2 IO4 IO5 GND 3V3, 7–12 = IO6 IO9 IO3 IO14 GND 3V3 (Pmod order),
>   powered from the S3 mini's own 3.3 V (ESP_3V3). 3.3 V only. In the crate the C connector is at the
>   bottom and the component side faces right, so LOKI's bottom edge points **down** into the bottom
>   support. A Pmod module can never be plugged in there, and none is planned.
>
> **UPDATE 2026-11-28 — both modules are socketed, JLCPCB fits everything else.** Olimex on **J2/J3**
> (2 × 1×27), LOLIN S3 mini on **J4/J5** (2 × 2×8, rows A+B and C+D); the modules are bought separately
> and plugged in. Parts that were out of stock at JLCPCB were swapped for pin-compatible ones (TI
> SN74LVC07ADR, TI SN74LVC574ADWR, a 1.25 mm UART header from Megastar); the list with LCSC numbers is in
> `docs/HARDWARE.md` ("Board documents").
>
> **Mechanics (2026-11-28):** the C connector is the lowest backplane connector, and cards go in with the
> component side facing right. KiCad top edge = up, bottom edge = down (toward the bottom guide),
> J1 edge = rear, left edge = front. **Open check before ordering:** whether LOKI's bottom edge reaches
> a card guide. Resolved in the placement: both edges are 9.86 mm from J1's end pins and a 5 mm strip along the top and bottom edges is kept free of parts. Details in
> `docs/HARDWARE.md (was LOKI-MECHANICAL.md)`.
>
> **UPDATE 2026-11-28 — LOKI rev1 is routed** (`hardware/kicad/rev1/LOKI.kicad_pcb`; details and picture in
> `docs/HARDWARE.md (was LOKI-MECHANICAL.md)`, section "Routing"). KiCad's design rules check with
> schematic parity: 0 unconnected, 0 errors, 0 warnings.
> - **Four layers**, not two: F.Cu signals, In1 GND plane, In2 +3V3 plane, B.Cu signals. 0.15 mm tracks and
>   clearance, 0.6/0.35 mm vias. 8.0 m of track, 502 vias (91 of them tie GND and +3V3 pads to the planes).
> - **5 V:** J1 rows 2 and 31 are joined by a 0.8 mm trunk on the back behind the connector pins;
>   J1 → F1 → D1 → C1 is 0.8 mm; 5V_LOCAL runs at 0.5 mm to the Olimex (94 mm, 92 mΩ) and to D4 for the
>   ESP32. Sized for 1 A. F1 is a 2 A-hold fuse, and the F1 → D1 link uses one via each way (about 1.7 A):
>   double those vias before drawing more than about 1.5 A.
> - **Data bus DBUS0–7:** vertical trunks on the back under the latch columns, one via at each latch pin.
>   BD0–23 and OBUF run left–right on the front.
> - **Edges:** no track within 3.0 mm of the top edge or 2.9 mm of the bottom edge; behind J1 only the 5 V
>   trunk. The ESP32 antenna keep-out carries no copper; seven debug lines and ESP_3V3 pass below it.
> - **Known long ways:** OBUF2_5 and OBUF2_6 go around U3 (71 and 77 mm against 23 mm straight). Harmless
>   at bus speed; shorter only with more room between the latch columns.

#### Pin Count Summary

| Category | Pins | GPIOs |
|----------|------|-------|
| **PIO read group (8 DBUS + 4 trigger)** | **12** | **GPIO12-23 (contiguous!)** |
| Latch control outputs (3 OE + 3 LE) | 6 | GPIO26-31 |
| /BD_OE_BUS master enable | 1 | GPIO32 |
| Other input sniffs (BMEM, BINACK, BMCL, BINPUT, INGRANT, INIDENT) | 6 | GPIO33-38 |
| LE_INT + /OE_INT (/BINT 10..13 latch strobe + output enable) | 2 | GPIO3, GPIO40 |
| BERROR_IN (bus error, input) | 1 | GPIO39 |
| Bus output drives (BAPR, BDRY, BINPUT, BDAP, BREQ) | 5 | GPIO41-45 |
| Daisy chain control | 2 | GPIO46-47 |
| Pi Pico W SPI + INTs (when populated) | 6 | GPIO0-1, 4-7 |
| ESP_RESET_n (LOKI rev1; was /BINT 12) | 1 | GPIO2 |
| **Subtotal used** | **42** | |
| Board reserved (PSRAM, SD, LED) | 6 | GPIO8-11, 24-25 |
| **Total** | **48** | |

> **Note**: The pin layout puts the 8 DBUS bits (GPIO12-19) **adjacent** to the 4 trigger control signals (GPIO20-23), creating a single contiguous 12-bit block for atomic PIO reads. No external NOR gate or trigger combining logic needed -- PIO does the trigger detection internally via mask compare.

#### PIO Capture: Three State Machines (Signal + Address + Data)

The capture logic is split into **three PIO state machines** with clear separation of responsibilities. Address and data are read by separate SMs so each can have its own **DMA channel** and target buffer:

| State Machine | Purpose | Width | Triggered By |
|---------------|---------|-------|--------------|
| **SM_SIGNAL** | Watch trigger control signals, dispatch | 4 bits | Continuous polling |
| **SM_ADDR** | Read 24-bit address from 3x latches | 24 bits | IRQ from SM_SIGNAL when /BAPR active |
| **SM_DATA** | Read 16-bit data from 2x latches | 16 bits | IRQ from SM_SIGNAL when /BIOXE/BDAP/BDRY active |

The three state machines communicate via **PIO IRQs**:
- SM_SIGNAL detects which trigger fired
- Raises IRQ4 for address phase (BAPR active)
- Raises IRQ5 for data phase (BIOXE/BDAP/BDRY active)
- SM_ADDR waits for IRQ4
- SM_DATA waits for IRQ5

This way, address and data events go to **separate FIFOs**, and the CPU can use **separate DMA channels** to move them into separate circular buffers in PSRAM.

##### Architecture

```
                                +----------------+
  /BAPR_IN  (GPIO20) --+        | SM_SIGNAL      |
  /BIOXE_IN (GPIO21) --+------> | sample-on-     |
  /BDAP_IN  (GPIO22) --+        | change, decide |
  /BDRY_IN  (GPIO23) --+        | which IRQ      |
                                +---+--------+---+
                                    |        |
                            IRQ4    |        |    IRQ5
                       (BAPR active)|        |(BIOXE/BDAP/BDRY active)
                                    v        v
                          +---------+--+  +--+---------+
  GPIO12-19 (DBUS) <----+ | SM_ADDR    |  | SM_DATA    | -+--> Data FIFO  (16-bit)
                        +-| read 3     |  | read 2     |  |    via DMA channel 2
  /OE_IN_0 (GPIO26) <---+ | latches    |  | latches    |  |    --> data buffer
  /OE_IN_1 (GPIO27) <---+ | -> 24 bits |  | -> 16 bits |  |
  /OE_IN_2 (GPIO28) <---+ +------+-----+  +-----+------+  +--> Address FIFO (24-bit)
                                 |              |              via DMA channel 1
                                 v              v              --> address buffer
                          Address FIFO    Data FIFO
```

##### How SM_SIGNAL Decides Which IRQ

SM_SIGNAL examines the trigger pattern when a change is detected:
- **/BAPR active** (bit 0 LOW) → raise IRQ4 (address phase)
- **/BIOXE, /BDAP, or /BDRY active** (bits 1-3 LOW) → raise IRQ5 (data phase)
- **All inactive** → no IRQ (just bus state release, optional push)

Note: /BAPR is always asserted first in any cycle (it's the address strobe). The data phase triggers (BIOXE/BDAP/BDRY) come later. So the typical sequence is:
1. /BAPR LOW → IRQ4 → SM_ADDR reads 24-bit address
2. /BIOXE (or /BDAP, /BDRY) LOW → IRQ5 → SM_DATA reads 16-bit data
3. Cycle releases

##### SM_SIGNAL: Trigger Detection with Dispatch

```pio
.program sm_signal
; Reads 4 trigger pins (GPIO20-23) and dispatches to ADDR or DATA SM.
; Pin base = GPIO20.
;
; Y register holds previous trigger state.
; X register holds current trigger state.

.wrap_target
    mov isr, null          ; clear ISR
    in pins, 4             ; sample 4 trigger pins (1 cycle)
    mov x, isr             ; X = current state (1 cycle)
    jmp x != y new_state   ; compare with Y (1 cycle)
    jmp .wrap_target       ; same, keep sampling
new_state:
    mov y, x               ; remember new state (1 cycle)
    push                   ; push trigger state to signal FIFO (1 cycle)
    
    ; Decide which IRQ to raise based on which trigger is active.
    ; Trigger pins are active LOW. We need to check bit 0 (BAPR).
    ; Use OUT to shift bit 0 into the lowest bit of OSR/scratch.
    
    mov osr, x             ; copy X to OSR
    out null, 1            ; discard, but check via JMP-on-OSR? No.
    
    ; Simpler: use a separate jmp test
    ; Actually, since /BAPR is always first, we can use a different approach:
    ; Just raise IRQ4 always, let CPU dispatch
    ;
    ; OR raise both IRQ4 and IRQ5, both target SMs check the trigger bits
    
    irq set 4              ; address phase signal (cleared by SM_ADDR)
    irq set 5              ; data phase signal   (cleared by SM_DATA)
.wrap
```

**Note**: PIO mov+jmp branching on bit values is awkward. The simpler approach is to **raise both IRQs** when any trigger changes, and let SM_ADDR and SM_DATA each verify their condition. This is more PIO-friendly.

Alternative cleaner design: SM_SIGNAL only watches /BAPR and the OR-of-other-3-via-PIO-comparison. But this gets complex.

**Simplest correct design**: SM_SIGNAL raises BOTH IRQs on any trigger change. SM_ADDR reads the latches whenever IRQ4 fires (which is always after BAPR captures). SM_DATA reads when IRQ5 fires (which is when /BIOXE/BDAP/BDRY captures). The CPU uses the signal FIFO to know which read is valid (e.g., ignore SM_ADDR output if BAPR was not active, or use separate DMA channels and let CPU correlate).

OR: have SM_SIGNAL only raise IRQ4 when bit 0 (BAPR) goes LOW, and only raise IRQ5 when bits 1-3 (data triggers) go LOW. This requires two separate checks in PIO, which is doable.

```pio
.program sm_signal_v2
; More precise dispatch using two separate checks.

.wrap_target
    mov isr, null
    in pins, 4
    mov x, isr
    jmp x != y new_state
    jmp .wrap_target
new_state:
    mov y, x               ; remember new state
    push                   ; push trigger state
    
    ; Check if /BAPR (bit 0) is now LOW
    mov osr, x             ; OSR = X
    out null, 0            ; (no shift, prepare)
    out x, 1               ; X = bit 0 of OSR (= /BAPR state)
    jmp !x bapr_active     ; if X == 0 (BAPR LOW = active), raise ADDR IRQ
    jmp check_data
bapr_active:
    irq set 4              ; signal ADDR SM
check_data:
    ; X has been clobbered. Reload from Y (which still has the new state).
    mov x, y
    mov osr, x
    out null, 1            ; shift past bit 0
    out x, 3               ; X = bits 1-3 (BIOXE/BDAP/BDRY)
    jmp x != 0b111 data_active
    jmp .wrap_target
data_active:
    irq set 5              ; signal DATA SM
.wrap
```

This is more complex but more precise. Each iteration:
- 4 cycles for the basic sample-compare
- +6 cycles when triggered (push + check BAPR + check data)
- Total ~10 cycles (~70 ns) per trigger event

##### SM_ADDR: 24-bit Address Reader

**Purpose**: Wait for IRQ4 from SM_SIGNAL. Read all 3 bytes from the input latches and push the 24-bit address.

```pio
.program sm_addr
; Reads 24-bit address from 3x 74LVC574 latches.
; Pin base for IN = GPIO12 (DBUS 0).
; Sideset = 3 pins on GPIO26-28 (/OE_IN_0/1/2).
;
; Sideset values (active LOW chip selects):
;   0b111 = all latches deasserted
;   0b110 = OE_IN_0 LOW = latch 0 (BD 0-7)
;   0b101 = OE_IN_1 LOW = latch 1 (BD 8-15)
;   0b011 = OE_IN_2 LOW = latch 2 (BD 16-23)

.side_set 3

.wrap_target
    irq wait 4     side 0b111   ; wait for IRQ4, deassert all (cleared on wait)
    
    ; Read latch 0 (BD 0-7)
    nop            side 0b110   ; assert /OE_IN_0 (settling time)
    in pins, 8     side 0b110   ; read 8 bits into ISR
    
    ; Read latch 1 (BD 8-15)
    nop            side 0b101   ; switch to /OE_IN_1
    in pins, 8     side 0b101   ; read next 8 bits
    
    ; Read latch 2 (BD 16-23)
    nop            side 0b011   ; switch to /OE_IN_2
    in pins, 8     side 0b011   ; read final 8 bits
    
    push           side 0b111   ; push 24-bit address, deassert all
.wrap
```

**Time per address read**: 8 cycles (~56 ns) including IRQ wait + 3 latch reads + push.

##### SM_DATA: 16-bit Data Reader

**Purpose**: Wait for IRQ5 from SM_SIGNAL. Read 2 bytes from the input latches (BD 0-15 only -- data is 16-bit on the ND-100 bus). Push the 16-bit data.

```pio
.program sm_data
; Reads 16-bit data from 2x 74LVC574 latches (bytes 0 and 1).
; Pin base for IN = GPIO12 (DBUS 0).
; Sideset = 3 pins on GPIO26-28.

.side_set 3

.wrap_target
    irq wait 5     side 0b111   ; wait for IRQ5, deassert all
    
    ; Read latch 0 (BD 0-7)
    nop            side 0b110
    in pins, 8     side 0b110
    
    ; Read latch 1 (BD 8-15)
    nop            side 0b101
    in pins, 8     side 0b101
    
    push           side 0b111   ; push 16-bit data, deassert all
.wrap
```

**Time per data read**: 6 cycles (~42 ns) -- one less latch read than SM_ADDR.

> **Note**: ND-100 data is 16-bit, but we have 3 latches. SM_DATA only reads latches 0 and 1 (BD 0-15). Latch 2 (BD 16-23) is only read by SM_ADDR for the 24-bit memory address.

##### DMA Channels

| FIFO | DMA Channel | Target Buffer | Width | Purpose |
|------|-------------|---------------|-------|---------|
| Signal FIFO | DMA0 | signal_events[] | 4 bits | Trigger states |
| Address FIFO | DMA1 | address_events[] | 24 bits | Latched addresses |
| Data FIFO | DMA2 | data_events[] | 16 bits | Latched data words |

Each DMA channel runs continuously, draining its FIFO into a circular buffer in PSRAM. The CPU iterates through the buffers and correlates events by sequence/timestamp.

##### CPU Side -- Three Buffers

```c
// Circular buffers (in PSRAM, sized for ~1ms of bus activity)
volatile uint32_t signal_events[1024];
volatile uint32_t address_events[1024];
volatile uint32_t data_events[1024];

void process_bus_events(void) {
    // Drain all 3 buffers in order
    while (signal_buffer_has_data()) {
        uint32_t signals = signal_pop();
        bool bapr_act  = !(signals & 0x1);
        bool bioxe_act = !(signals & 0x2);
        bool bdap_act  = !(signals & 0x4);
        bool bdry_act  = !(signals & 0x8);
        
        if (bapr_act) {
            // Address phase -- read corresponding entry from address buffer
            uint32_t addr = address_pop() & 0x00FFFFFF;
            handle_address_phase(addr);
        }
        if (bioxe_act || bdap_act || bdry_act) {
            // Data phase -- read corresponding entry from data buffer
            uint16_t data = data_pop() & 0xFFFF;
            
            if (bioxe_act)      handle_iox_data(data);
            else if (bdap_act)  handle_memory_data(data);
            else if (bdry_act)  handle_dma_response(data);
        }
    }
}
```

The signal FIFO is the **synchronization source** -- it tells the CPU what kind of event is in the address and data FIFOs. The CPU uses the signal events as the dispatcher.

##### Why Three SMs Instead of Two?

| Benefit | Why |
|---------|-----|
| **Address and data on separate DMA channels** | Each goes to its own buffer in PSRAM |
| **24-bit vs 16-bit assembly happens in PIO** | CPU receives clean values, no byte assembly |
| **Separate timing** | Address read (8 cycles) vs data read (6 cycles) optimized for each |
| **Parallelism** | SM_ADDR and SM_DATA can run in parallel if needed |
| **Cleaner C code** | Separate handlers for address vs data, no mode flag |
| **Easier debugging** | Each FIFO/buffer is one purpose -- easy to inspect |

##### Latch Timing

The 74LVC574 propagation delay (output enable to data valid) is **3-7 ns**. The PIO instruction time is ~7 ns at 150 MHz. The `nop side X` instruction between asserting the chip select and reading provides one cycle of settling time -- enough margin in most cases.

If the data is unstable (high-speed bus, long traces), add more `nop` instructions to extend settling time.

##### Bandwidth Analysis

| Bus state | Signal/Address/Data events | Combined bandwidth |
|-----------|----------------------------|-------------------|
| Idle | 0 | 0 |
| Single IOX cycle | ~3 sig + 1 addr + 1 data | ~16 bytes |
| DMA cycle | ~5 sig + 1 addr + 1 data | ~24 bytes |
| Burst DMA continuous | ~1M signal evts/s, ~500K addr/s, ~500K data/s | ~12 MB/s combined |

Even worst case is well within PSRAM DMA capability.

**Decoding in C code**:

```c
void process_bus_event(uint16_t event) {
    uint8_t dbus = event & 0xFF;        // bits 0-7: DBUS data
    bool bapr_active  = !(event & 0x100); // bit 8: /BAPR (inverted because active LOW)
    bool bioxe_active = !(event & 0x200); // bit 9: /BIOXE
    bool bdap_active  = !(event & 0x400); // bit 10: /BDAP
    bool bdry_active  = !(event & 0x800); // bit 11: /BDRY

    if (bapr_active) {
        // Address phase -- dbus contains the address byte
        // Continue reading other bytes of address from latches via OE_IN_1/2
        handle_address_phase(dbus);
    } else if (bioxe_active) {
        // IOX data phase
        handle_iox_data(dbus);
    } else if (bdap_active) {
        // Memory data phase
        handle_memory_data(dbus);
    } else if (bdry_active) {
        // DMA read response
        handle_dma_data(dbus);
    }
}
```

> **Note on the 8-bit DBUS**: When PIO captures, it reads only 8 bits of the 24-bit BD bus -- the byte currently selected by /OE_IN_0/1/2. The PIO program should sequence through reading all 3 bytes of the latches before processing.

#### "Spare" Pin Uses (Not Truly Free)

The 6 GPIO0-1, GPIO2-3, GPIO4-7 marked as "spare" are technically available but have BB48R hardware functions assigned:

| GPIO | BB48R Function | Notes |
|------|----------------|-------|
| GPIO0 | UART0_TX (pUEXT pin 4) | Free if UART0 not used |
| GPIO1 | UART0_RX (pUEXT pin 5) | Free if UART0 not used |
| GPIO2 | I2C1_SDA (pUEXT/Qwiic) | **2.2K pull-up to 3.3V always present** |
| GPIO3 | I2C1_SCL (pUEXT/Qwiic) | **2.2K pull-up to 3.3V always present** |
| GPIO4 | SPI0_RX/MISO (pUEXT pin 8) | Hardware SPI0 peripheral |
| GPIO5 | SPI0_CSn (pUEXT pin 9) | Hardware SPI0 peripheral |
| GPIO6 | SPI0_SCK (pUEXT pin 10) | Hardware SPI0 peripheral |
| GPIO7 | SPI0_TX/MOSI (pUEXT pin 11) | Hardware SPI0 peripheral |

These pins are exposed via the **pUEXT and Qwiic connectors on the BB48R module itself**. The connectors do not consume pins -- they just expose them for breadboard use.

**How these pins are used in the locked-in design**:

| Pins | Locked-in use | Notes |
|------|---------------|-------|
| GPIO0, 1 | **Pi Zero handshake INT pair** (`INT_BB48R`, `INT_FROM_ZERO`) | Optional Pi Zero only -- if no Pi Zero is fitted these are spare |
| GPIO2, 3 | Were /BINT 12, /BINT 13 direct drive, freed by the LE_INT latch. **LOKI rev1:** GPIO2 = ESP_RESET_n (ESP32-S3 EN), GPIO3 = LE_INT (`NDB_PIN_LE_INT`, since 2026-12-01; BERROR_IN moved to GPIO39) | The 2.2 kΩ I2C pull-ups on these pins remain (Qwiic/pUEXT): GPIO2 idles HIGH = ESP running; GPIO3 = LE_INT idles HIGH (2.25 V against R10) while the RP2350 does not drive it |
| GPIO4, 5, 6, 7 | **SPI0 to Pi Zero** (MISO, CS, SCK, MOSI -- straight wiring) | Optional Pi Zero only. If no Pi Zero, these are spare |

When **Pi Zero is not populated**, GPIO0-1 and GPIO4-7 (6 pins) are spare. The pUEXT/Qwiic connectors on the module remain physically accessible -- you can plug a sensor or debug board straight onto the BB48R while it sits in the controller card socket.

#### SD Card Software (Built-in)

The BB48R uses SPI1 hardware peripheral for the SD card:

```c
// SD card uses SPI1 with these pins (set by Olimex):
//   GPIO9  = CS (SPI1_CSn)
//   GPIO10 = CLK (SPI1_SCK)
//   GPIO11 = CMD/MOSI (SPI1_TX)
//   GPIO24 = DAT0/MISO (SPI1_RX)

// Use the pico-extras SD card library:
// https://github.com/raspberrypi/pico-extras/tree/master/src/rp2_common/pico_sd_card
```

The mode is **SPI mode — and that is the ONLY mode this board can do. 4-bit SDIO is
physically impossible on the BB48R.** TRIPLE-VERIFIED 29-JUL-2026 (firmware pin map ->
schematic net trace -> official Olimex pinout `docs/olimex/RP2350-PICO2-BB48-pinout.png`):
the microSD socket (`MICRO_SD1` in `docs/olimex/PICO2-BB48_Rev_A.kicad_sch`) brings out
only CLK/CMD/DAT0 + CS. Socket pin 2 `CD/DAT3/CS` is repurposed as the SPI chip-select
(-> GPIO9); pins 8 `DAT1` and 1 `DAT2` dead-end at 10k pull-ups **R22 / R23** with **no
path to any RP2350 GPIO**. The schematic's "Option for 1-bit MMC Data" note is about a
1-bit MMC variant (still a single data line), NOT 4-bit — do not read it as "SDIO could be
enabled later." Even with board rework the RP2350 has no hardware SDIO peripheral, so 4-bit
would need a bit-banged PIO-SDIO driver competing with the card's core-1 PIO. The 4-bit /
high-speed SD reader discussed elsewhere is the **Tang FPGA's** `sd_file_reader` (a separate
Verilog path), never the Pico's SD.

---

### Why RP2350B (chip-level)

The **RP2350B** is selected over the smaller RP2350A because of its **48 GPIO pins** (vs 30), enabling a full 24-bit parallel bus interface within a single GPIO bank without compromises.

#### Key features used

| Feature | Why |
|---------|-----|
| **48 GPIO** in two banks (32 + 16) | Full 24-bit bus + control + SD card + debug |
| **12 PIO state machines** | Deterministic bus timing for IOX/IDENT/DMA cycles |
| **DMA controllers** | High-throughput transfers between PIO FIFOs and RAM |
| **Dual ARM Cortex-M33 cores** | One core for bus protocol, one for device emulation |
| **520 KB internal SRAM** | Multi-device buffers, FIFOs, ring buffers |
| **16 MB QSPI flash** (BB48R) | Firmware + boot ROM images + small disk images |
| **8 MB PSRAM** (BB48R) | Floppy image cache, SMD sector cache, HDLC FIFOs |

---

### GPIO Bank Architecture

The RP2350B has two GPIO banks with **separate control registers**:

| Bank | Pins | Purpose |
|------|------|---------|
| **LOW bank** | GPIO0-31 | Time-critical: bus signals, control |
| **HIGH bank** | GPIO32-47 | Slow peripherals: SD card, debug, UART |

**Critical rule**: The 24-bit bus **must** be in a single bank to allow single-cycle parallel read/write. Splitting across banks would require two separate writes with timing skew -- unacceptable for bus protocol timing.

#### External Flash and PSRAM Pin Reservations

Both RP2040 and RP2350B require **dedicated pins for external QSPI flash** (XIP execute-in-place). These pins are **not usable as GPIO**.

| Resource | RP2040 (raw) | RP2350B (raw) | Olimex BB48R module |
|----------|--------------|---------------|---------------------|
| Total GPIO pool | 30 (GPIO0-29) | 48 (GPIO0-47) | 48 (GPIO0-GPIO47) |
| QSPI flash pins | 6 (mandatory, eats GPIO) | ~6 (separate from GPIO) | Internal to module, **not in GPIO pool** |
| QSPI PSRAM (optional) | Not supported | 6-11 pins if used | Internal QSPI, only GPIO8 used as CS |
| Module-reserved | -- | -- | **GPIO8 (PSRAM), 9-11 (SD), 24 (SD), 25 (LED)** |
| USB pins | GP24/GP25 | varies | Internal, **not in GPIO pool** |
| RESET pin | RUN (dedicated) | RUN (dedicated) | RUN, button on board |
| BOOTSEL | -- | QSPI_CS | QSPI_CS, button on board |
| **Practical usable GPIO** | **~24** | **~31-36** | **42 (after SD/PSRAM/LED reservations)** |

> **Olimex BB48R**: All special pins (QSPI flash, USB, RUN, BOOTSEL) are either internal to the module or use dedicated pins. The only GPIO costs are 4 pins for SD card (GPIO9-11, 24), 1 pin for PSRAM CS (GPIO8), and 1 pin for User LED (GPIO25) -- total 6 pins. The remaining **42 GPIO** are free for the controller card design.

#### Single-bank atomic GPIO access (used by the PIO read path)

The 8-bit DBUS lives on **GPIO12-19** -- a single contiguous byte inside the LOW bank. The PIO state machine reads and drives it via `IN PINS, 8` / `OUT PINS, 8` instructions, so the C code never touches the DBUS directly. For housekeeping operations (initial direction setup, sanity checks) the MCU can still hit the GPIO mask register directly:

```c
#define DBUS_MASK     (0xFFu << 12)        // GPIO12-19, the 8-bit shared MCU<->latch bus
#define LATCH_OE_MASK (0x07u << 26)        // GPIO26-28: /OE_IN_0/1/2 (read input latches)
#define LATCH_LE_MASK (0x07u << 29)        // GPIO29-31: LE_OUT_0/1/2 (write output latches)

// Set DBUS as outputs (when driving the latches)
gpio_hw->oe_set = DBUS_MASK;

// Set DBUS as inputs (when reading from the latches)
gpio_hw->oe_clr = DBUS_MASK;

// Drive a byte on DBUS (PIO normally does this, not C)
gpio_hw->out = (gpio_hw->out & ~DBUS_MASK) | ((value & 0xFFu) << 12);

// Read the current DBUS state
uint32_t byte = (gpio_hw->in & DBUS_MASK) >> 12;
```

> **Never use SDK functions** like `gpio_put()` in the hot path -- too slow and non-deterministic for bus-level timing. Always go through the PIO state machine for bus cycles, and use the raw `gpio_hw->out` / `gpio_hw->in` registers for any C-level housekeeping.

> **Note**: There is no single 24-bit GPIO read/write in this architecture. The full 24-bit BD value is moved as **3 sequential 8-bit operations** through the latches (see "BD 0-23 Bus Interface Architecture"). This is the trade-off for not consuming 24 contiguous LOW-bank GPIO -- which would be impossible anyway because GPIO8-11 are reserved by the BB48R.

---

### Top-Level Schematic Block Diagram

This is the visual overview of the complete controller card showing all major subsystems and how they connect.

```mermaid
flowchart TB
    subgraph BUS["ND-100 Bus (DIN 41612 C connector, 5V TTL)"]
        BD["BD 0-23<br/>(24-bit multiplexed)"]
        CTRL["Bus control<br/>BAPR BIOXE BMEM<br/>BDAP BDRY BINPUT<br/>BINACK BMCL"]
        DMA_S["DMA chain<br/>BREQ INGRANT<br/>OUTGRANT"]
        IDENT_S["IDENT chain<br/>INIDENT<br/>OUTIDENT"]
        INT["Interrupts<br/>BINT 10/11/12/13"]
        BUS_PWR["Bus +5V<br/>(pins 2/31)"]
        BUS_GND["GND<br/>(pins 1/11/24/32)"]
    end

    subgraph LATCHES["BD Bus Interface (SMD)"]
        IN_LATCH["3x 74LVC574<br/>Input latches<br/>clocked by /BAPR"]
        OUT_LATCH["3x 74LVC574<br/>Output latches<br/>+ 3x 74LVT245<br/>Output drivers"]
        DAISY["74LVC125<br/>IDENT/GRANT<br/>pass-through"]
    end

    subgraph BUFFERS["Signal Buffers (SMD)"]
        IN_BUF["74LVC14<br/>Schmitt input<br/>buffers (sniffs)"]
        OUT_BUF["74LVC07<br/>Open-drain<br/>output drivers"]
    end

    subgraph BB48R["Olimex RP2350-PICO2-BB48R (socketed)"]
        RP["RP2350B<br/>Dual M33<br/>+ 12 PIO SMs<br/>+ DMA"]
        SRAM["520 KB SRAM"]
        FLASH["16 MB QSPI Flash"]
        PSRAM["8 MB PSRAM<br/>(GPIO8 CS)"]
        SD["MicroSD card<br/>(GPIO9-11, 24)"]
        USBC["USB-C<br/>(programming +<br/>virtual COM)"]
        BTN["BOOT + RESET<br/>buttons"]
    end

    subgraph PIZERO["Raspberry Pi Zero 2 W (header, optional)"]
        PIZ_CPU["Quad Cortex-A53<br/>1 GHz + 512 MB RAM"]
        PIZ_WIFI["WiFi + BT<br/>BCM43436"]
        PIZ_SD["microSD<br/>(Linux + apps)"]
        PIZ_USB["USB OTG +<br/>USB PWR IN"]
    end

    subgraph POWER["Power Distribution"]
        F1["F1: 2A polyfuse"]
        F2["F2: 2A polyfuse"]
        D1["D1: SS14 Schottky<br/>(BB48R OR-ing)"]
        D2["D2: LTC4412<br/>ideal diode<br/>(Pi Zero OR-ing)"]
        BULK["Bulk caps<br/>1000uF + 470uF<br/>+ 10uF + 0.1uF"]
        TVS["TVS5.0A clamp"]
    end

    BUS_PWR -- "+5V" --> F1
    F1 -- "+5V_LOCAL" --> D1
    F1 --> F2
    D1 -- "VDD_SYS<br/>(when no USB)" --> BB48R
    USBC -- "5V<br/>(when connected)" --> BB48R
    F2 --> D2
    D2 -- "+5V to Pi Zero<br/>header pin 2/4" --> PIZERO
    BULK --> PIZERO
    TVS --> PIZERO
    BB48R -- "3.3V output<br/>(2A from DCDC)" --> BUFFERS
    BB48R -- "3.3V" --> LATCHES
    
    BD <--> IN_LATCH
    BD <--> OUT_LATCH
    CTRL --> IN_BUF
    CTRL <-- OUT_BUF
    INT <-- OUT_BUF
    DMA_S <-- OUT_BUF
    DMA_S <--> DAISY
    IDENT_S <--> DAISY
    
    IN_LATCH -- "8-bit shared<br/>DBUS GPIO12-19" --> RP
    OUT_LATCH -- "8-bit shared<br/>DBUS GPIO12-19" --> RP
    RP -- "/OE_IN_0/1/2<br/>LE_OUT_0/1/2" --> IN_LATCH
    RP -- "/BD_OE_BUS" --> OUT_LATCH
    IN_BUF -- "GPIO20-23 (PIO)<br/>+ GPIO33-38 (sniff)" --> RP
    OUT_BUF <-- "GPIO39 LE_INT (BINT10..13 latch)<br/>+ GPIO41-45 (bus drives)" --- RP
    DAISY <-- "GPIO46-47" --- RP
    
    RP <-- "SPI0 + INT<br/>GPIO0-1, 4-7" --> PIZERO

    BUS_GND -.-> POWER
    BUS_GND -.-> BB48R
    BUS_GND -.-> PIZERO
    BUS_GND -.-> LATCHES
    BUS_GND -.-> BUFFERS

    style BUS fill:#FFF3E0,stroke:#E65100,color:#E65100
    style BB48R fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
    style PIZERO fill:#F3E5F5,stroke:#7B1FA2,color:#7B1FA2
    style LATCHES fill:#E0F7FA,stroke:#00838F,color:#00838F
    style BUFFERS fill:#E0F7FA,stroke:#00838F,color:#00838F
    style POWER fill:#E8F5E9,stroke:#2E7D32,color:#2E7D32
```

#### Block Description

| Block | Components | Purpose |
|-------|-----------|---------|
| **ND-100 Bus** | DIN 41612 C connector (96-pin, male right-angle on PCB) | Physical connection to backplane |
| **BD Bus Interface (SMD)** | 3x 74LVC574 input latches, 3x 74LVC574 output latches, 3x 74LVT245 drivers, 74LVC125 daisy-chain bypass | 24-bit BD bus level shifting and latching (Design 2) |
| **Signal Buffers (SMD)** | 74LVC14 Schmitt inverters (input), 74LVC07 open-drain (output) | 5V to 3.3V level shifting for control signals |
| **Olimex BB48R (socketed)** | RP2350B + 16MB flash + 8MB PSRAM + microSD slot + USB-C + buttons | Main MCU subsystem -- bus protocol, device emulation, firmware |
| **Pi Zero 2 W (header, optional)** | Quad Cortex-A53 + WiFi + Linux + microSD | Wireless companion -- nd100x emulator host, terminal server, HDLC bridge |
| **Power Distribution (SMD)** | F1/F2 polyfuses, D1 SS14, D2 LTC4412 ideal diode, bulk caps, TVS clamp | Source OR-ing, fault protection, decoupling |

#### Physical Layout (Card Top View)

```
  +================================================+
  |                                                |
  |  +========================+    +-----------+   |
  |  |  Olimex BB48R          |    | F1 D1 F2  |   |
  |  |  (socketed, removable) |    | D2 caps   |   |
  |  |                        |    | TVS       |   |
  |  |  USB-C, BOOT/RESET     |    | (Power    |   |
  |  |  facing edge           |    |  zone)    |   |
  |  +========================+    +-----------+   |
  |                                                |
  |  +-----------+  +-----------+  +-----------+   |
  |  | 3x 74LVC574|  | 3x 74LVC574|  | 3x 74LVT245|   |
  |  | input      |  | output     |  | drivers    |   |
  |  | latches    |  | latches    |  |            |   |
  |  +-----------+  +-----------+  +-----------+   |
  |                                                |
  |  74LVC14  74LVC07  74LVC125                    |
  |  buffers  open-dr  daisy bypass                |
  |                                                |
  |  Status LEDs (multiple, around perimeter)      |
  |                                                |
  |       +============================+           |
  |       |  Pi Zero 40-pin header     |           |
  |       |  (2x20, M2.5 standoffs)   |           |
  |       |  Pi Zero stacks here      |           |
  |       +============================+           |
  |                                                |
  +============== C connector (DIN41612) ==========+
        bus pins facing the backplane edge
```

#### Subsystem Power and Ground

| Subsystem | Power Source | Approx Current |
|-----------|--------------|----------------|
| BB48R (RP2350B + flash + PSRAM) | Bus 5V via D1, OR USB-C | ~150 mA @ 3.3V (internal) |
| BB48R 3.3V output → level shifters | BB48R DCDC | ~50-200 mA |
| Level shifters and latches | BB48R 3.3V | (see above) |
| Pi Zero 2 W (when populated) | Bus 5V via F2 + D2 | 250-700 mA, peaks ~1A |
| Status LEDs | BB48R 3.3V or 5V via resistors | ~10-20 mA total |
| **Total bus 5V draw (Pi Zero populated, WiFi active)** | -- | **~1.0-1.3 A** |
| Total bus 5V draw (no Pi Zero) | -- | ~200 mA |

The bus +5V (multiple pins, ~2-3A per pin) handles this easily.

#### Signal Flow Summary

```
   ND-100 CPU on bus
          ↓
   BD/CTL/INT signals (5V active LOW)
          ↓
   Level shifters (74LVC family)
          ↓
   Latches capture on /BAPR
          ↓
   PIO state machines (8-bit reads)
          ↓
   DMA → central registers in PSRAM
          ↓
   Core 0 bus protocol handler
          ↓
   Core 1 device emulation (floppy, SMD, terminal, HDLC)
          ↓
   (optional) SPI to Pi Zero for network/full emulator
```

---

### Power Distribution Design

The controller card needs to power **three things**:

1. **Olimex BB48R** (RP2350B + flash + PSRAM + SD)
2. **Raspberry Pi Zero** (when populated -- ~250-500 mA)
3. **Level shifters and discrete logic** (small consumption, ~50-200 mA at 3.3V)

Power comes from the **ND-100 bus +5V rail** (bus pins A2/A31, B2/B31, C2/C31). The bus has GND on pins A1/A11/A24/A32, B1/B11/B24/B32, C1/C11/C24/C32.

#### Power Architecture

```
ND-100 Bus
   +5V (pin 2/31)  ──┬── F1 (1A polyfuse) ── +5V_LOCAL ──┬── D1 (Schottky) ── BB48R VDD_SYS (EXT2 pin 2)
                    │                                    │
                    │                                    ├── F2 (1A polyfuse) ── Pi Zero +5V (header pin 2/4)
                    │                                    │
                    │                                    └── (used by anything else needing 5V)
   GND (pin 1/...) ─┴────────────────────────────── GND plane

BB48R USB-C ─────── Internal USB power ─── BB48R VDD_SYS (internally OR'd with our D1)

BB48R EXT1 pin 1 (3.3V output, 2A) ──── +3.3V_LOCAL ──── all level shifters, latches, glue logic
                                                          (74LVC245, 74LVC14, 74LVC07,
                                                           74LVC125, 74LVC574, 74LVT245)
```

#### Power Source OR-ing (Critical)

The Olimex manual warns: ⚠ **"If you want to use VDD_SYS as input to feed power from external 5V to this line, make sure board is not connected to USB!"**

This means we **CANNOT** directly tie bus 5V to VDD_SYS while USB-C may be plugged in (during programming, debug, or virtual COM port use). Two power sources fighting causes unpredictable damage.

**Solution: Schottky diode OR-ing.** A Schottky diode between bus +5V and VDD_SYS prevents backflow:

```
   +5V_LOCAL  ──>|──  BB48R VDD_SYS
            (D1 = 1N5817 or SS14, anode on bus side, cathode on VDD_SYS)
```

**How it works**:

| State | USB Connected | Bus Powered | D1 State | BB48R Power Source |
|-------|---------------|-------------|----------|---------------------|
| Bus only | No | Yes (5V) | Forward (Vd ~0.3V) | Bus → D1 → VDD_SYS @ 4.7V |
| USB only | Yes (5V) | No | Reverse (blocked) | USB → BB48R internal → VDD_SYS @ 5V |
| Both connected | Yes (5V) | Yes (5V) | Reverse (USB wins) | USB → BB48R internal → VDD_SYS @ 5V (D1 blocks 4.7V from bus) |
| Card removed | No | No | -- | BB48R off |

**Why USB wins when both connected**: USB provides 5V directly. Bus 5V passes through D1 with ~0.3V drop = 4.7V on the anode side (post-diode). USB side is 5V > 4.7V, so D1 is reverse-biased and blocks. The BB48R uses USB power.

**Diode selection**:
- **1N5817** (axial through-hole) -- 1A, 20V, ~0.32V Vf at 1A, ~$0.20
- **SS14** (SMD SMA package) -- 1A, 40V, ~0.4V Vf at 1A, ~$0.10
- **MBR0520LT1G** (SMD SOD-123) -- 0.5A, 20V, ~0.385V Vf, ~$0.10
- **SS24** (SMD SMA) -- 2A version of SS14 if higher current needed

**Recommended**: **SS14** in SMA package -- standard, cheap, fits the SMD theme of the rest of the design.

#### Pi Zero Power (Including WiFi TX Bursts)

The Pi Zero has **two micro USB ports**:
- **PWR IN** (left, labeled "PWR") -- power input only, no data
- **USB OTG** (middle, labeled "USB") -- USB On-The-Go for data + power

Both ports can supply 5V to the Pi Zero. **The Pi Zero accepts power from any of these sources**:
1. **Micro USB PWR IN** (for standalone use with a USB power supply)
2. **Micro USB OTG** (when connected to a host PC for development)
3. **GPIO header pins 2 or 4** (+5V) -- our backplane power path

**CONFIRMED FROM RASPBERRY PI FORUMS**: The micro USB power inputs and GPIO header pins 2/4 (5V) are **directly in parallel on the Pi Zero PCB** -- no protection diodes, no polyfuse, no isolation. This is true for all Pi Zero variants including Pi Zero 2 W.

> Source: [Raspberry Pi Forums - Sanity check: Powering a Zero 2 W through GPIO](https://forums.raspberrypi.com/viewtopic.php?t=327195)
>
> Quote (Burngate, experienced forum contributor):
> *"The USB 5v and gnd pins are in parallel with the ones on the header, so as long as the same supply is used for both Pis, no damage will occur. (Different supplies with slightly different voltages could mean large currents flowing between them, which could damage the supplies and the Pis)"*

**Implications**:

1. **Pi Zero has NO power input protection** -- no Schottky diode, no polyfuse on the +5V input
2. The micro USB PWR IN, USB OTG, and GPIO header pins 2/4 all share the **same +5V net**
3. **If two different power sources are connected** (e.g., bus 5V via our PCB + USB cable to PC), current flows between them
4. This can **damage the bus PSU, the PC's USB port, and the Pi Zero itself**

**Therefore**: We MUST add an isolation diode (D2) on our PCB to prevent back-feeding between bus power and any Pi Zero USB power input.

##### Power Scenario Matrix

| Pi Zero PWR IN | Pi Zero USB OTG | GPIO Header +5V (from our PCB) | Result |
|----------------|------------------|--------------------------------|--------|
| Connected to PSU | -- | -- | Pi Zero powered from PWR IN |
| -- | Connected to PC | -- | Pi Zero powered from OTG |
| -- | -- | **Bus 5V via our PCB** | **Pi Zero powered from header** (our normal mode) |
| -- | Connected to PC | Bus 5V | Both sources connected -- generally works (Pi Zero internal OR-ing), but may back-feed from PC USB to bus if no protection |
| Connected to PSU | Connected to PC | Bus 5V | All three sources -- must ensure no conflicts |

> **The risk**: If we feed bus 5V to the Pi Zero header pin 2 while a USB host (PC) is also connected to the Pi Zero OTG port, the Pi Zero internal +5V rail is at ~5V from both sources. **Current can flow back through the GPIO header into our +5V_LOCAL rail and from there back to the bus**. Depending on the bus PSU's tolerance for source current, this can cause issues.

##### Solution: Schottky Diode on Pi Zero +5V Feed

Add a Schottky diode **D2** between +5V_LOCAL and the Pi Zero header +5V pins:

```
   +5V_LOCAL ── F2 (2A polyfuse) ── D2 (Schottky, e.g., SS24) ── Pi Zero header pin 2 + pin 4
```

**D2 behavior**:

| State | Pi Zero Power Source | D2 |
|-------|---------------------|-----|
| Bus only | Bus → F2 → D2 → Pi Zero @ 4.7V (after Vf drop) | Forward |
| Pi Zero PWR IN connected | PWR IN → Pi Zero internal 5V (5V) | Reverse-blocked at 4.7V vs 5V |
| Pi Zero OTG connected | USB host → Pi Zero internal 5V (5V) | Reverse-blocked |
| Bus + PWR IN both | Pi Zero from PWR IN (5V wins), bus blocked by D2 | Reverse |
| All three connected | Highest of (PWR IN, OTG) wins, bus blocked | Reverse |

**D2 prevents back-feeding** from the Pi Zero's USB power into our +5V_LOCAL rail.

> **D2 selection**: SS24 (2A, 40V, SMA) -- needs to handle the same ~1A peaks as the polyfuse. SS14 (1A) might be marginal during WiFi TX bursts. **Use SS24 for the Pi Zero feed**.

##### Voltage Drop Concern

Adding D2 introduces another ~0.4V drop. With both F2 polyfuse and D2 diode in series:
- Bus +5V (~4.95V from typical PSU)
- After F1 polyfuse: ~4.90V
- After F2 polyfuse: ~4.85V
- After D2 Schottky (SS24, ~0.35V Vf at 1A): **~4.50V at Pi Zero header**

The Pi Zero specifies +5V minimum 4.75V. **4.50V is below spec.**

**Options to fix**:

1. **Use ideal diode IC** instead of Schottky -- e.g., **LTC4412** or **MAX40200** -- voltage drop ~10-50 mV
   - LTC4412: ideal diode controller + P-MOSFET, very low drop (~30 mV at 1A), ~$2-3
   - MAX40200: 1A ideal diode in single chip, ~$1

2. **Use a P-MOSFET load switch** with reverse current protection -- ~$1-2

3. **Skip the diode** -- accept that the Pi Zero may back-feed power if USB is connected. The +5V_LOCAL rail is shared with the BB48R VDD_SYS through D1. If the Pi Zero feeds 5V back into +5V_LOCAL, D1 prevents backflow to BB48R VDD_SYS (already protected), and the bus PSU can absorb the small back-fed current.

4. **Tell the user**: "Don't connect the Pi Zero's USB ports while the card is in the bus". Simple but error-prone.

**Recommendation**: **Use an ideal diode IC** (LTC4412 or MAX40200) for D2. The ~$1-2 cost is worth it to:
- Maintain proper 5V at the Pi Zero (4.85V instead of 4.50V)
- Prevent back-feeding
- Allow safe simultaneous use of bus power and Pi Zero USB (e.g., for headless monitoring while developing)

##### Updated Power Path

```
   Bus +5V ── F1 (2A polyfuse) ── +5V_LOCAL ──┬── D1 (SS14) ───────── BB48R VDD_SYS
                                               │
                                               └── F2 (2A polyfuse) ── D2 (LTC4412 ideal diode) ── Pi Zero header pin 2/4
                                                                       │
                                                                       └── 1000 uF + 470 uF + 10 uF + 0.1 uF caps
   
   Pi Zero PWR IN  ─────┐
                        ├── (internal Pi Zero +5V net)
   Pi Zero USB OTG ─────┘
```

The ideal diode D2 prevents back-feeding from Pi Zero USB inputs to our PCB. The Pi Zero's onboard ESD/bulk caps handle the local decoupling.

The Pi Zero 2 W can draw **significant current spikes** during WiFi transmission. The power design must handle these without:
- Polyfuse tripping
- Voltage droop causing brownout/reset
- IR drop on PCB traces

##### Pi Zero 2 W Power Profile

| State | Current |
|-------|---------|
| Idle (no WiFi traffic) | ~80-150 mA |
| Linux running, light load | ~250 mA |
| **Boot inrush** | ~500 mA (~1 second) |
| WiFi RX active | ~350-450 mA |
| **WiFi TX active (sustained)** | ~500-700 mA |
| **WiFi TX bursts (peak)** | **~700-1000 mA** (microsecond spikes) |
| Heavy CPU + WiFi TX worst case | **up to ~1.2 A peak** |

The BCM43436 WiFi chip alone can draw 300-500 mA during TX bursts on top of the Cortex-A53 base load.

##### Updated Power Path (WiFi-Capable)

```
   +5V_LOCAL ── F2 (2A polyfuse) ── wide trace ── Pi Zero header pin 2 + pin 4
                                       │
                                       ├── 1000 uF aluminum polymer (low ESR)
                                       ├── 470 uF tantalum (handles boot inrush)
                                       ├── 10 uF ceramic
                                       └── 0.1 uF ceramic (high freq)
```

**Changes from original**:

| Item | Original | Updated | Why |
|------|----------|---------|-----|
| **Polyfuse F2** | 1A | **2A** | 2A polyfuse trips at ~4A and holds 2A continuously, gives margin for ~1A WiFi TX peaks |
| **Bulk capacitance** | 470 uF tantalum only | **1000 uF aluminum polymer + 470 uF tantalum + 10 uF + 0.1 uF** | Multi-stage decoupling handles low ESR, mid-freq, and high-freq TX bursts |
| **Trace width** | Standard | **Min 1.5 mm, recommended 2-3 mm** | Carries ~1A peaks without IR drop |
| **Power path length** | -- | **Keep < 30 mm** from polyfuse to Pi Zero pin | Minimize trace resistance |
| **Use both 5V pins** | One pin | **Pin 2 AND pin 4** (parallel) | Two parallel pins reduce contact resistance and trace impedance |

##### Pi Zero GPIO Header Power Pins

The Raspberry Pi Zero (and Pi Zero W / Zero 2 W) 40-pin GPIO header exposes power pins:

| Pin | Function | Direction | Notes |
|-----|----------|-----------|-------|
| **Pin 1** | **3.3V** | **OUTPUT** from Pi Zero's onboard 3.3V regulator (~150 mA available) | **Do not connect to our +3.3V_LOCAL** -- we use BB48R's 3.3V |
| **Pin 2** | **5V** | **Input or output** -- same net as USB power | **Connect from our +5V via D2 ideal diode** |
| **Pin 4** | **5V** | **Same as pin 2** (parallel) | **Connect from our +5V via D2** |
| Pin 6 | GND | -- | Connect to GND plane |
| Pin 9 | GND | -- | Connect to GND plane |
| Pin 14 | GND | -- | Connect to GND plane |
| **Pin 17** | **3.3V** | **OUTPUT** (same net as pin 1) | **Do not connect** |
| Pin 20 | GND | -- | Connect to GND plane |
| Pin 25 | GND | -- | Connect to GND plane |
| Pin 30 | GND | -- | Connect to GND plane |
| Pin 34 | GND | -- | Connect to GND plane |
| Pin 39 | GND | -- | Connect to GND plane |

> **Critical**: Pins 1 and 17 are **3.3V outputs** from the Pi Zero's onboard regulator. **Do NOT connect these to our +3.3V_LOCAL rail.** Doing so would back-feed power between two regulators (BB48R DCDC and Pi Zero LDO), causing instability.
>
> Our +3.3V_LOCAL comes from the BB48R's 3.3V output (2A capacity). The Pi Zero generates its own 3.3V internally. **Two separate 3.3V rails** -- they share GND but no other connection.

> **Use BOTH 5V pins (pin 2 AND pin 4)**: They are the same +5V net on the Pi Zero, but using both header pins in parallel reduces contact resistance and provides redundancy. The 0.1" header contacts are rated ~1A each, so two parallel = 2A capacity.

> **GND pins**: All 8 GND pins (6, 9, 14, 20, 25, 30, 34, 39) should connect to the GND plane on our PCB. Multiple parallel ground connections reduce ground bounce and EMI.

##### Capacitor Selection for WiFi TX Bursts

**Multi-stage decoupling** is essential for WiFi modules:

| Cap | Value | Type | Purpose |
|-----|-------|------|---------|
| Bulk | **1000 uF** | Aluminum polymer (low ESR ~10 mOhm) | Handles ms-scale TX current bursts |
| Bulk | **470 uF** | Tantalum (ESR ~50 mOhm) | Handles boot inrush + slow load steps |
| Mid | **10 uF** | Ceramic X5R/X7R 1206 | Handles us-scale spikes |
| HF | **0.1 uF** | Ceramic X7R 0603 | Handles ns-scale switching noise |

Place all caps as close as possible to the Pi Zero +5V pin (within ~10 mm).

**Alternative all-ceramic option** (no electrolytics, smaller, longer life):
- 4x 100 uF ceramic 1210 (X5R) in parallel = 400 uF total
- Plus 10 uF + 0.1 uF
- Slightly lower bulk capacity but much better ESR and longevity

##### Trace Width Calculation

For ~1A peak current at 5V on 1 oz copper:
- **0.5 mm trace** = ~1.5 A capacity, ~150 mOhm/m, **drops ~50 mV at 1A over 30mm** -- acceptable
- **1 mm trace** = ~3 A capacity, ~75 mOhm/m, **drops ~25 mV at 1A over 30mm** -- good
- **2 mm trace** = ~5 A capacity, ~37 mOhm/m, **drops ~12 mV at 1A over 30mm** -- excellent

**Recommendation**: **2 mm trace width** for the +5V path from polyfuse to Pi Zero. Use a **wide pour** (3+ mm) if PCB area allows.

Use **multiple vias** if changing layers (each via has ~10 mOhm resistance and ~1A capacity).

##### Polyfuse Behavior

Polyfuses don't trip instantly -- they're thermal devices. A 2A polyfuse:
- Holds 2A indefinitely
- Trips at ~4A continuous
- Allows brief peaks above the trip current (microseconds to milliseconds)
- Once tripped, stays tripped until cooled (~30 sec to minutes)

**For WiFi TX bursts** (~1A peaks lasting microseconds), a 2A polyfuse won't trip even though the peak briefly exceeds the hold current.

**Sustained heavy traffic** (continuous ~700 mA) is well below the 2A hold current.

**Catastrophic short** (>4A) trips the polyfuse, protecting the bus.

> **Recommended polyfuse**: 2A, 6V, 0805 SMD (e.g., **MF-MSMF200/6** or **MF-NSMF200**)

##### Bus +5V Capacity

The ND-100 bus has +5V on pins A2, A31, B2, B31, C2, C31 (6 pins total). DIN 41612 contacts are rated 2-3 A per pin, so the bus can supply 12-18 A combined. A Pi Zero drawing 1A is trivial -- the bus handles it easily.

The backplane PSU (PC ATX PSU) typically provides 5-20 A on the +5V rail, more than enough for multiple Pi Zeros across multiple controller cards.

##### Voltage Droop Analysis

| Component | Voltage Drop at 1A peak |
|-----------|------------------------|
| Bus connector resistance | ~10 mV (multiple parallel pins) |
| Polyfuse F1 (in series) | ~50 mV (typical R when cold) |
| Polyfuse F2 (in series) | ~100 mV (smaller, ~50-100 mOhm) |
| 30 mm of 2 mm trace | ~12 mV |
| **Total drop** | **~170 mV** |

5V bus → ~4.83V at Pi Zero pin during 1A peak. The Pi Zero accepts +5V ±10% (4.5V minimum), so 4.83V is well within spec.

**Bulk caps absorb the actual transient** -- the trace and polyfuse drops are quasi-static, not instantaneous. The 1000 uF cap supplies the burst, then recharges from the +5V rail at lower current.

##### Brownout Protection

If the bus +5V briefly droops (e.g., another card on the same backplane has a power glitch), the bulk caps on our card supply the Pi Zero for several milliseconds. The Pi Zero won't reset unless +5V drops below ~4V for > 50 ms.

For extra safety, add a **TVS diode** (e.g., **SMBJ5.0A**) on the +5V_LOCAL rail to clamp any voltage spikes.

##### Updated Power Components (WiFi-Capable)

| Item | Quantity | Cost |
|------|----------|------|
| **D1: SS14 Schottky diode** | 1 | $0.10 |
| **F1: 2A polyfuse** (bus 5V protection) | 1 | $0.30 |
| **F2: 2A polyfuse** (Pi Zero protection) | 1 | $0.30 |
| **C_PiZero_bulk_low_ESR**: 1000 uF aluminum polymer | 1 | $0.80 |
| **C_PiZero_bulk_tantalum**: 470 uF tantalum | 1 | $0.40 |
| C_PiZero_mid: 10 uF ceramic 1206 | 1 | $0.05 |
| C_PiZero_hf: 0.1 uF ceramic 0603 | 1 | $0.01 |
| **TVS5.0A**: TVS diode (5V clamp) | 1 | $0.20 |
| 0.1 uF decoupling caps (other chips) | ~15 | $0.30 |
| 10 uF bulk caps (other) | ~5 | $0.30 |
| 47 uF bus input cap | 1 | $0.20 |
| **Total power components** | | **~$3.00** |

About $1.30 more than the original budget but handles WiFi TX properly.

#### 3.3V for Level Shifters and Logic

We do **NOT** need a separate 3.3V LDO. The BB48R generates 3.3V at up to 2A from its internal DCDC and exposes it on EXT1 pin 1. Our level shifters and discrete logic chips (74LVC family) draw together ~50-200 mA at 3.3V -- well within the BB48R's 2A budget.

**3.3V wiring**:
```
   BB48R EXT1 pin 1 (3.3V output) ──── +3.3V_LOCAL plane on PCB
                                       ├── all 74LVC245 VCC
                                       ├── all 74LVC574 VCC
                                       ├── 74LVC14 VCC
                                       ├── 74LVC07 VCC
                                       ├── 74LVC125 VCC
                                       ├── 74LVT245 VCC
                                       └── decoupling caps (0.1uF per chip + 10uF bulk)
```

**3.3V budget estimate**:

| Consumer | Typical | Max |
|----------|---------|-----|
| 6x 74LVC chips (latches, transceivers) | ~30 mA | ~60 mA |
| 3x 74LVT245 output drivers | ~30 mA | ~75 mA |
| Pull-up resistor networks | ~5 mA | ~10 mA |
| Status LEDs (a few mA each) | ~10 mA | ~20 mA |
| BB48R itself (internal) | ~80 mA | ~150 mA |
| **Total** | **~155 mA** | **~315 mA** |

Well within the BB48R's 2A 3.3V output capability.

#### Ground Plane

A continuous **GND plane** under all chips provides low-impedance return paths. Connect to bus GND on pins A1, A11, A24, A32, B1, B11, B24, B32, C1, C11, C24, C32 (multiple parallel connections reduce inductance).

Pi Zero GND header pins 6, 9, 14, 20, 25, 30, 34, 39 all tie to the same GND plane.

#### Decoupling Capacitors

| Location | Cap |
|----------|-----|
| Each 74LVC/74LVT chip VCC pin | 0.1 uF (0603 SMD) |
| Bulk decoupling near chips | 10 uF (0805 SMD) |
| Pi Zero +5V near header | 470 uF tantalum (handles boot inrush) |
| BB48R 3.3V output | 10 uF + 0.1 uF |
| Bus +5V input | 47 uF + 0.1 uF |

#### Power Components Summary

| Item | Quantity | Cost |
|------|----------|------|
| **D1: Schottky diode** (SS14 SMA) | 1 | $0.10 |
| **F1: 1A polyfuse** (bus 5V protection) | 1 | $0.20 |
| **F2: 1A polyfuse** (Pi Zero protection) | 1 | $0.20 |
| 0.1 uF decoupling caps (one per chip) | ~15 | $0.30 |
| 10 uF bulk caps | ~5 | $0.30 |
| 47 uF bus input cap | 1 | $0.20 |
| 470 uF tantalum (Pi Zero) | 1 | $0.40 |
| **Total power components** | | **~$1.70** |

#### Power Distribution Verification

| Scenario | BB48R Power | Pi Zero Power | Logic Power | Status |
|----------|-------------|---------------|-------------|--------|
| Bus only, no Pi Zero | Bus → D1 → VDD_SYS (4.7V) | -- | BB48R 3.3V | ✓ |
| Bus only, Pi Zero populated | Bus → D1 → VDD_SYS (4.7V) | Bus → F2 → +5V (5V) | BB48R 3.3V | ✓ |
| USB only (no bus -- bench test) | USB → VBUS → VDD_SYS (5V) | None (bus 5V missing) | BB48R 3.3V | ⚠ Pi Zero off (expected) |
| Both USB and bus, no Pi Zero | USB wins (D1 reverse) → 5V | -- | BB48R 3.3V | ✓ |
| Both USB and bus, Pi Zero populated | USB wins → BB48R 5V | Bus → F2 → 5V (independent) | BB48R 3.3V | ✓ |

The Pi Zero is powered from the bus only -- it does NOT have a USB-C connection and depends entirely on bus power.

#### Reset Signal

| Signal | Source | Notes |
|--------|--------|-------|
| /BMCL | Bus pin B20 | Reset input -- use to trigger BB48R reset |

The /BMCL signal is the bus master clear. The controller must reset all device emulation state when /BMCL is asserted. The BB48R reads /BMCL via GPIO35.

The Pi Zero is **not directly affected** by /BMCL -- it's a Linux system that doesn't reset on bus events. The BB48R can optionally signal the Pi Zero via INT_FROM_BB48R or via a dedicated reset line if needed.

---

### Companion Computer: Raspberry Pi Zero Connector

For network connectivity, full ND-100 emulation, or any other heavy lifting, the controller PCB includes a **Raspberry Pi Zero header** (40-pin GPIO connector). A Pi Zero (or Pi Zero 2 W) plugs in via standoffs and a 2x20 ribbon cable or direct stacking.

#### Why Raspberry Pi Zero?

The Pi Zero is dramatically more capable than a Pi Pico W:

| Aspect | Pi Pico W | **Pi Zero 2 W** |
|--------|-----------|-----------------|
| CPU | RP2040 dual M0+ @ 133 MHz | **Quad Cortex-A53 @ 1 GHz** |
| RAM | 264 KB | **512 MB** |
| Storage | 2 MB flash | **microSD (any size)** |
| OS | bare metal / RTOS | **Full Linux (Raspberry Pi OS)** |
| WiFi | 802.11n via CYW43 | **802.11n via BCM43436** |
| Bluetooth | yes | **yes (4.2 BLE)** |
| USB | USB-C device | **micro USB (host + device)** |
| Network stack | lwIP | **Full Linux TCP/IP** (telnet, SSH, samba, NFS, etc.) |
| Cost | ~$6-8 | **~$15** |
| Power draw | ~80 mA | **~250 mA average, ~500 mA peak** |
| Form factor | 21x51 mm | **65x30 mm** |

The Pi Zero can:

1. **Run a full ND-100 emulator** (`nd100x`) directly, communicating with our card via SPI to drive the bus signals -- effectively making the controller card a "bus extension cable" for the emulator
2. **Telnet/SSH server** for terminal sessions -- modern terminal access without physical serial cables
3. **HDLC over IP bridge** -- connect ND-100 HDLC frames to remote systems over WiFi/Ethernet
4. **NFS/Samba file server** for disk images on its microSD card
5. **HTTP server** for web-based control and monitoring
6. **MQTT publisher** for telemetry
7. **Programming/firmware update host** for the BB48R

#### Connector Choice: 40-pin Pi Zero Header

The Pi Zero exposes its GPIO via a standard **40-pin 0.1" header** (2x20). Our PCB has the matching connector to accept the Pi Zero either:

1. **Directly stacked** on top of the controller card (with standoffs)
2. **Connected via ribbon cable** (40-pin IDC) for flexible placement

The 40-pin header provides:
- **Power** (5V from VBUS or 3.3V from regulator)
- **GND** (multiple)
- **SPI0** (GPIO7-11 on Pi Zero -- CS0, MISO, MOSI, SCLK)
- **SPI1** (GPIO16-21 on Pi Zero -- second SPI)
- **I2C** (GPIO2-3)
- **UART** (GPIO14-15)
- **Plenty of GPIO** for INT/RST signals

#### Power Considerations

The Pi Zero draws **~250 mA average, ~500 mA peak**. This is significant:
- **Cannot power from BB48R 3.3V regulator** (limited to 2A but we need 3.3V for level shifters too)
- **Power Pi Zero from the +5V bus rail** via the 40-pin header pin 2 or 4
- The +5V rail comes from the ND-100 backplane (which is fed by a PC PSU on our backplane design) -- has plenty of current

**5V power path**:
```
  Backplane PSU --> Bus +5V --> Controller card --> 40-pin header pin 2/4 --> Pi Zero
```

A polyfuse (1A) on the +5V to Pi Zero protects against shorts.

#### SPI Connection (BB48R ↔ Pi Zero)

**Pi Zero is the SPI master, BB48R is the SPI slave.**

Reasoning: The Raspberry Pi Zero hardware SPI controllers are master-only. To use SPI between Pi Zero and BB48R, the Pi Zero must be the master. The BB48R RP2350 has plenty of PIO state machines and can easily implement SPI slave mode in PIO.

The Pi Zero uses its hardware SPI0 peripheral as master, giving it efficient DMA-driven SPI from Linux user space (`/dev/spidev0.0`).

Pin mapping (verified against official Raspberry Pi Zero pinout):

#### Master/Slave is Software-Configurable

**SPI wiring is STRAIGHT (not crossover) regardless of which chip is master.** MOSI/MISO refer to function ("Master Out, Slave In"), not direction -- so the same physical wires work whether the BB48R or the Pi Zero is the master. **Only firmware configuration changes** when swapping master/slave roles.

> **Initial choice: Pi Zero is the master.** Reasoning:
> - Pi Zero hardware SPI is mature and master-mode is the standard Linux usage (`/dev/spidev0.0`)
> - Pi Zero runs Linux user-space apps directly with the SPI peripheral
> - BB48R RP2350 PIO is well-suited for SPI slave (lots of PIO examples)
>
> **Future option: BB48R can be the master instead.** If we later want the BB48R to drive transactions (e.g., the BB48R initiates all communication), we just:
> - Reconfigure BB48R's GPIO4-7 as **hardware SPI0 master**
> - Reconfigure Pi Zero to use **bit-banging or PIO-style SPI slave** in software (or use one of the SPI slave projects on GitHub)
> - **No PCB changes needed** -- the wiring is identical

##### Pin Direction Table (with both modes)

| Signal | Pi Zero Master Mode | BB48R Master Mode |
|--------|---------------------|-------------------|
| MOSI | Pi Zero GPIO10 = output, BB48R GPIO7 = input | BB48R GPIO7 = output, Pi Zero GPIO10 = input |
| MISO | Pi Zero GPIO9 = input, BB48R GPIO4 = output | BB48R GPIO4 = input, Pi Zero GPIO9 = output |
| SCLK | Pi Zero GPIO11 = output, BB48R GPIO6 = input | BB48R GPIO6 = output, Pi Zero GPIO11 = input |
| CE/CS | Pi Zero GPIO8 = output, BB48R GPIO5 = input | BB48R GPIO5 = output, Pi Zero GPIO8 = input |

> **Important**: SPI peripherals/PIO state machines automatically handle pin direction based on master/slave configuration. The PCB wiring is identical for both modes -- it's a software decision.

> **BB48R as SPI slave via PIO**: The BB48R RP2350's hardware SPI0 peripheral is master-only in standard usage. To act as an SPI slave, the BB48R uses a **PIO state machine** programmed for slave-side SPI. PIO doesn't care about the "SPI0_TX" / "SPI0_RX" pin labels -- we configure GPIO7 as the data-in pin and GPIO4 as the data-out pin. The Raspberry Pi Pico SDK includes example PIO SPI slave code.

##### Full Pin Mapping Table

| Signal | Pi Zero Pin | Pi Zero GPIO | BB48R GPIO | Direction |
|--------|-------------|--------------|------------|-----------|
| SPI_MOSI | Pi Zero pin **19** | **GPIO10** (SPI0_MOSI) | GPIO7 | Master → Slave |
| SPI_MISO | Pi Zero pin **21** | **GPIO9** (SPI0_MISO) | GPIO4 | Slave → Master |
| SPI_SCLK | Pi Zero pin **23** | **GPIO11** (SPI0_SCLK) | GPIO6 | Master → Slave |
| SPI_CE0 | Pi Zero pin **24** | **GPIO8** (SPI0_CE0) | GPIO5 | Master → Slave |
| (SPI_CE1 unused) | Pi Zero pin 26 | GPIO7 (SPI0_CE1) | -- | Reserved for future second slave |
| **INT_FROM_BB48R** | Pi Zero pin 11 | GPIO17 (input on Pi Zero) | GPIO0 (output on BB48R) | BB48R → Pi Zero "I have data" |
| **INT_FROM_ZERO** | Pi Zero pin 13 | GPIO27 (output on Pi Zero) | GPIO1 (input on BB48R) | Pi Zero → BB48R "I have data" (optional) |
| **RST_BB48R** (optional) | Pi Zero pin 15 | GPIO22 (output on Pi Zero) | RUN pin or reset circuit | Pi Zero can hardware-reset BB48R |
| 5V | Pi Zero pin **2** or **4** | -- | -- | Power to Pi Zero from +5V_LOCAL rail |
| GND | Pi Zero pins **6, 9, 14, 20, 25, 30, 34, 39** | -- | -- | Common ground |

> **Verified against official Raspberry Pi Zero W / Zero 2 W pinout**:
> - MOSI: GPIO10 (header pin 19)
> - MISO: GPIO9 (header pin 21)
> - SCLK: GPIO11 (header pin 23)
> - CE0: GPIO8 (header pin 24)
> - CE1: GPIO7 (header pin 26)

#### Bidirectional INT Signals

Same logic as before:
- **INT_BB48R**: BB48R signals Pi Zero "I have data ready, please initiate a SPI read"
- **INT_PICO_ZERO**: Pi Zero signals BB48R "I have data ready" (less common -- Pi Zero is master and can poll)

In practice with Pi Zero as master:
- Pi Zero polls or interrupts on INT_BB48R for incoming data from BB48R
- Pi Zero just initiates SPI writes whenever it has data to send

#### Pin Conflict Resolution (Same as Pi Pico W)

| BB48R GPIO | Function | When Pi Zero populated |
|------------|----------|------------------------|
| GPIO0 | INT_BB48R (output to Pi Zero) | Pi Zero polls or interrupts on this |
| GPIO1 | INT_PICO_ZERO (input from Pi Zero) | Optional |
| GPIO2 | *(free — was /BINT 12 direct drive; now via LE_INT latch)* | Available |
| GPIO3 | LE_INT (LOKI rev1 since 2026-12-01; was /BINT 13 direct drive) | Not available |
| GPIO4 | SPI0 MISO | Slave data out |
| GPIO5 | SPI0 CSn | Slave CS in |
| GPIO6 | SPI0 SCK | Slave clock in |
| GPIO7 | SPI0 MOSI | Slave data in |

#### Pi Zero Header on PCB

| Item | Specification |
|------|--------------|
| Connector | 2x20 pin 0.1" header (male, on our PCB) |
| Mating | Pi Zero plugs into the header via female header on Pi Zero side |
| Mounting | 4x M2.5 standoffs at the corners (Pi Zero standard) |
| Pi Zero variant | Pi Zero (no wireless), Pi Zero W (WiFi), Pi Zero 2 W (quad-core + WiFi) -- all same footprint |
| Orientation | Pi Zero stacked on top of controller card, USB and HDMI ports facing outward |
| Power | +5V from bus (not BB48R 3.3V) |
| Polyfuse | 1A polyfuse on the 5V to Pi Zero |

#### Pi Zero Footprint Layout

```
  +-----------------------------------------+
  |  Olimex BB48R (socketed)               |
  |                                         |
  |  ND-100 bus interface (SMD latches,     |
  |  level shifters, transceivers)          |
  |                                         |
  |       +============================+    |
  |       |  Pi Zero 40-pin header     |    |
  |       |  (2x20 male)               |    |
  |       |  Pi Zero stacks on top    |    |
  |       |  via standoffs            |    |
  |       +============================+    |
  |       o M2.5 mounting holes (4x)        |
  |                                         |
  +============== C connector (DIN41612) ===+
```

The Pi Zero stacks on top via 4 M2.5 standoffs, leaving its USB, HDMI, and microSD ports accessible.

#### When Pi Zero is Not Populated

- The 40-pin header is still on the PCB (cheap, ~$0.50)
- Just don't connect a Pi Zero
- The 6 BB48R GPIOs (GPIO0-1, 4-7) are free for other uses
- No power draw from the +5V rail

#### Pi Zero Software

The Pi Zero runs **Raspberry Pi OS Lite** (headless Debian) with:

##### As Network Bridge
- **Telnet server** (xinetd) for terminal sessions
- **SSH server** for secure terminal access
- **WiFi or Ethernet** (Pi Zero W has WiFi, all variants have USB Ethernet via OTG)
- **Custom Python/C app** that translates network traffic to/from BB48R via SPI

##### As Full ND-100 Emulator
- **`nd100x` emulator** (already developed in this project) runs on the Pi Zero
- The emulator's bus interface uses SPI to drive the BB48R, which in turn drives the physical bus
- The Pi Zero IS the ND-100 CPU, the BB48R is just a physical bus translator
- Perfect for testing: real ND-100 software runs on the Pi Zero, real ND-100 cards see real bus signals

##### As HDLC Bridge
- **HDLC over IP** translation
- Custom daemon that takes HDLC frames from BB48R via SPI and forwards over TCP
- Replaces physical HDLC modems with WiFi connections

#### Cost

| Item | Cost |
|------|------|
| 2x20 pin header (male) | ~$0.50 |
| 4x M2.5 mounting holes (PCB feature) | $0 |
| 1A polyfuse on +5V | $0.20 |
| Decoupling caps near header | $0.10 |
| **Total controller card additions** | **~$0.80** |

The Pi Zero itself is purchased separately:
- Pi Zero (no wireless) ~$5
- Pi Zero W ~$15
- **Pi Zero 2 W (recommended) ~$15** -- quad-core Cortex-A53, plenty for nd100x emulator

#### Programming the Pi Zero

The Pi Zero is programmed exactly like any Raspberry Pi:
1. Flash Raspberry Pi OS Lite to a microSD card
2. Configure WiFi via wpa_supplicant.conf
3. Insert microSD into Pi Zero
4. Power on (via the 5V from our PCB)
5. SSH into the Pi Zero over WiFi
6. Install your software

No JTAG or special programming needed -- just SD card and Linux.

#### Why This Is Better Than Pi Pico W

| Capability | Pi Pico W | Pi Zero 2 W |
|------------|-----------|-------------|
| Run nd100x emulator | ❌ Too small | ✓ Easy |
| Full Linux | ❌ | ✓ |
| WiFi + telnet/SSH | ✓ (limited) | ✓ (full) |
| Disk image storage | 2 MB flash | microSD (any size) |
| Code reuse with main MCU | ✓ Same family | ❌ Different arch (but easier dev) |
| Cost | ~$6-8 | ~$15 |

For our use case (full ND-100 emulator + network bridge), the **Pi Zero 2 W is the right choice**. The extra $7 buys an enormous capability boost.

---

### ND-100 CPU Emulation Mode (Same PCB, Software-Configured)

To enable safe development and testing without risking real ND-100 hardware, the **same controller PCB** can be configured to emulate the **ND-100 CPU** instead of (or in addition to) emulating I/O devices. This is critical for:

- Validating bus protocol implementations against a known CPU emulator
- Testing controller cards without a real ND-100
- Reproducing timing edge cases on demand
- Stress-testing multi-card setups

#### Goal: One PCB Design, Two Modes

Producing **10+ identical PCBs** from JLCPCB (with PCB + SMD assembly) means we cannot afford two separate designs. The same physical card must be configurable as either:

| Mode | Function |
|------|----------|
| **Device mode** (default) | Emulates I/O devices (floppy, SMD, terminal, HDLC). Responds to CPU IOX/IDENT/DMA cycles. |
| **CPU mode** | Acts as the bus master. Drives BAPR/BIOXE/BMEM/BINACK and responds to BREQ/BINT from device cards. |

#### Hardware Requirements for CPU Mode

In CPU mode the card must additionally:

1. **Drive /BAPR** (it already can -- we have BAPR_OUT for DMA)
2. **Drive /BIOXE** (new -- we don't drive this in device mode)
3. **Drive /BINACK** (new -- this is normally a CPU output; we sniff it in device mode)
4. **Drive /BMEM** (new -- BCU output during memory cycles)
5. **Generate /OUTGRANT** in response to /BREQ (we are the BCU)
6. **Generate /OUTIDENT** during IDENT PLxx instructions
7. **Watch /BINT 10-15** as inputs (the device cards drive these)

The key insight: **most of these signals already have GPIO pins assigned** (we sniff them in device mode). In CPU mode we need to **drive** them instead of just reading.

#### Pin Strategy: Sniff + Drive Pairs Already Exist

Looking at the pin allocation, we already have separate sniff (input) and drive (output) GPIOs for the bidirectional signals BAPR, BDRY, BINPUT, BDAP. For CPU mode we need to add **drive pins for BIOXE, BINACK, BMEM** (currently only sniffed).

##### Updated Pin Allocation (CPU + Device Mode Compatible)

The 6 spare GPIOs (GPIO0-1, GPIO4-7) can be repurposed for the additional drive signals:

| GPIO | Original | CPU Mode Use |
|------|----------|--------------|
| GPIO0 | spare | /BIOXE_OUT drive (CPU mode) |
| GPIO1 | spare | /BINACK_OUT drive (CPU mode) |
| GPIO4 | spare | /BMEM_OUT drive (CPU mode) |
| GPIO5 | spare | MODE_SELECT input (read once at boot) |
| GPIO6 | spare | Future or status LED |
| GPIO7 | spare | Future or status LED |

#### Mode Selection: Hardware + Software

##### Hardware: MODE_SELECT Jumper

A single GPIO pin (GPIO5) reads a **physical jumper or DIP switch** at power-up to determine the operating mode:

```
   GPIO5 ----+----[ pull-up to 3.3V (10K) ]
             |
          [JUMPER]----GND

   Jumper installed (GPIO5 = LOW) = CPU mode
   Jumper removed   (GPIO5 = HIGH) = Device mode
```

The MCU reads GPIO5 once at boot and configures itself accordingly. No further GPIO consumption -- it's a static input.

##### Software: Mode Variable

```c
typedef enum {
    MODE_DEVICE = 0,    // Default - emulates I/O devices
    MODE_CPU    = 1,    // ND-100 CPU emulation (BCU + bus master)
} controller_mode_t;

controller_mode_t controller_mode;

void mode_init(void) {
    gpio_init(MODE_SELECT_PIN);
    gpio_set_dir(MODE_SELECT_PIN, GPIO_IN);
    gpio_pull_up(MODE_SELECT_PIN);
    sleep_ms(1);  // settling
    
    controller_mode = gpio_get(MODE_SELECT_PIN) ? MODE_DEVICE : MODE_CPU;
    
    if (controller_mode == MODE_CPU) {
        // Initialize CPU emulation: BCU, bus master, refresh oscillator
        cpu_emulation_init();
    } else {
        // Initialize device emulation
        device_emulation_init();
    }
}
```

#### Bus Output Driver Differences

| Signal | Device mode | CPU mode |
|--------|-------------|----------|
| /BAPR | Drive only during DMA we initiate | **Drive for every CPU cycle** |
| /BIOXE | Sniff (CPU drives) | **Drive (we are CPU)** |
| /BINACK | Sniff (CPU drives) | **Drive in response to BINPUT** |
| /BMEM | Sniff (BCU drives) | **Drive during memory cycles** |
| /BDRY | Drive when responding | Sniff (devices drive) |
| /BINPUT | Drive during IOX read response or DMA write | Sniff (devices drive) |
| /BDAP | Drive during DMA we initiate | Drive during memory cycles |
| /BREQ | Drive to request DMA | Sniff (devices drive) |
| /OUTGRANT | Pass-through | **Generate (we are BCU)** |
| /OUTIDENT | Pass-through | **Generate during IDENT instructions** |
| /BINT 10-15 | Drive (we have interrupts) | Sniff (devices drive) |

#### Hardware: All Drivers Already Present

The good news: **the existing 74LVC07 open-drain drivers handle both modes**. The same physical pins drive the bus -- just under different software logic. The new pins (GPIO0/1/4 for BIOXE/BINACK/BMEM) need additional 74LVC07 channels.

We need to add **3 more 74LVC07 channels** (or use a second 74LVC07 chip).

| Mode | Active Drive Pins |
|------|-------------------|
| Device | BAPR_OUT, BDRY_OUT, BINPUT_OUT, BDAP_OUT, BREQ_OUT, BINT 10/11/12/13 = 9 outputs |
| CPU | BAPR_OUT, BIOXE_OUT, BINACK_OUT, BMEM_OUT, BDAP_OUT, OUTGRANT, OUTIDENT = 7 outputs |

The total set of drive signals across both modes is ~12, plus interrupts. One **74LVC07** handles 6 channels. We need **2x 74LVC07** to cover all signals.

#### Cost of Dual-Mode Support

| Item | Cost |
|------|------|
| Additional 74LVC07 chip | $0.30 |
| MODE_SELECT jumper / pin header | $0.10 |
| Extra PCB routing for 3 new drive signals | minimal |
| Firmware: dual-mode support | software effort, no hardware cost |
| **Total** | **~$0.50** |

This is a tiny additional cost for huge testing flexibility.

#### CPU Mode Limitations

The Pi Pico-based "CPU emulation" is **not a cycle-accurate ND-100 emulator**. It can:

- ✓ Drive bus signals correctly to test device cards
- ✓ Respond to IOX/IDENT/DMA cycles
- ✓ Run a simple test program (loop reading device registers, etc.)
- ✓ Simulate refresh oscillator
- ✓ Handle interrupts and IDENT cycles
- ✗ Run real SINTRAN OS (no MMU emulation)
- ✗ Execute actual ND-100 instructions
- ✗ Be cycle-accurate timing-wise

The CPU mode is a **bus protocol generator**, not a full ND-100 emulator. Sufficient for testing controller cards, validating bus protocols, and integration tests.

#### Recommended: Build BOTH Versions

When ordering 10+ PCBs from JLCPCB, build them all identically. Set the MODE_SELECT jumper to:
- **Most boards = Device mode** (controllers with floppy/SMD/terminal/HDLC emulation)
- **One or two boards = CPU mode** (test bench drivers)

You can swap the jumper to repurpose any board.

---

### Backplane Design

The Backplane is a separate PCB that holds multiple controller cards plus a CPU card (real ND-100 CPU or our CPU-mode controller). It provides bus routing, power distribution, and physical card mounting.

> **No version numbering**: This is the **Backplane**, not "Backplane V1" or similar. There is one backplane design.

#### Reference Design

The retrobrewcomputers ECB Backplane-4 is a good reference for layout principles:
- https://www.retrobrewcomputers.org/doku.php?id=boards:ecb:backplane-4:start

Key takeaways:
- Multiple slot positions on a single PCB
- Star-grounded power distribution
- Clear silkscreen labeling per slot
- Power LED + power switch
- Standard PC PSU connector for power

#### Backplane Specifications

| Feature | Value |
|---------|-------|
| Slot count | **4-8 slots** (configurable, recommend 4 for first version) |
| Slot connector | **DIN 41612 Type C, 96-pin (3 rows × 32 pins, rows A/B/C), female receptacle, vertical through-hole, 2.54 mm (0.1") pitch** |
| Connector mounting | Vertical THT -- the connector body sits perpendicular to the backplane PCB so cards plug in from above |
| Slot spacing | 0.6" (15.24 mm) standard ND-100 backplane spacing |
| Card form factor | Standard ND-100 card height + custom width |
| Power input | **Molex 15-24-4745** (Farnell 1391827) -- standard PC PSU 4-pin connector |
| Power rails | +5V, +12V (and GND) from PC PSU; -12V optional from PC PSU |
| Power switch | SPST toggle, breaks +5V (and +12V) input |
| Power LED | Green LED indicating bus power is on |

> **Connector clarification**: The receptacle is the **3 rows × 32 pins = 96-pin DIN 41612 Type C female socket, vertical through-hole, 2.54 mm pitch**. The mating part on the controller card is the corresponding male connector. JLCPCB does not stock DIN 41612 in their assembly library, so these are sourced separately (Farnell, Mouser, RS) and **hand-soldered** during board bring-up.

#### Power Connector

**Molex 15-24-4745** (Farnell order code **1391827**) is the standard PC PSU 4-pin Molex connector used for floppy/HDD power. This makes it trivial to power the backplane from any standard PC PSU.

| Pin | Wire Color | Function |
|-----|-----------|----------|
| 1 | Yellow | +12V |
| 2 | Black | GND |
| 3 | Black | GND |
| 4 | Red | +5V |

This connector mates with the standard PC floppy/HDD power cable, eliminating the need for a custom PSU.

#### Backplane Block Diagram

```mermaid
flowchart TB
    subgraph PSU["External PC PSU"]
        PWR["+5V / +12V / GND<br/>via Molex 15-24-4745"]
    end

    subgraph BP["Backplane PCB"]
        SW["SPST Power Switch<br/>(breaks +5V)"]
        LED["Power LED<br/>(green)"]
        FUSE["Fuse / polyfuse<br/>(optional protection)"]

        subgraph SLOTS["Card Slots (4-8x DIN 41612)"]
            S1["Slot 1: CPU card<br/>(real ND-100 or<br/>our CPU mode card)"]
            S2["Slot 2: Device card<br/>(floppy/SMD/term/HDLC)"]
            S3["Slot 3: Device card"]
            S4["Slot 4: Device card<br/>(last in chain)"]
        end

        BUS["96-pin C bus signals<br/>(routed to all slots)"]
    end

    PWR --> SW
    SW --> FUSE
    FUSE --> BUS
    SW --> LED
    BUS --> S1
    BUS --> S2
    BUS --> S3
    BUS --> S4

    style PSU fill:#FFF3E0,stroke:#E65100,color:#E65100
    style BP fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
    style SLOTS fill:#E8F5E9,stroke:#2E7D32,color:#2E7D32
```

#### Signal Routing Categories

The 96 pins on the C connector fall into **four** routing categories on the backplane. Mixing them up will silently break the bus, so this is the most important section in the backplane design.

| Category | How it is routed | Signals |
|----------|------------------|---------|
| **A. Shared bus** (parallel) | Single net per signal, bussed across **all** slot positions | BD 0-23, BAPR, BMEM, BIOXE, BINPUT, BINACK, BDAP, BDRY, BMCL, BREF, BREQ, BPERR, BINT 10-13, +5 V, +12 V, GND |
| **B. Daisy chain** (slot-to-slot) | OUTPUT of slot N → INPUT of slot N+1. **No shared net.** Last slot's output is unconnected. | INGRANT/OUTGRANT, INIDENT/OUTIDENT, INCONTR/OUTCONTR |
| **C. Slot-unique hard-wired** | Per-slot fixed wiring to GND or +3.3 V/+5 V. Different on every slot. | PA 0, PA 1, PA 2, PA 3 (Position Address) |
| **D. CPU-crate-only** (optional) | Bussed across slots **only if** you have a control panel; otherwise pulled to safe levels | LOAD, RESTART, RUN, CONTINUE, STOP |

Each category gets its own subsection below.

#### Category A -- Shared Bus Signals

The bulk of the C connector is shared bus -- one net per signal, every slot connector pin tied to it. These are the data lines, address strobes, IO control, interrupts, refresh, and power rails. Just bus them across.

| Group | Signals | Notes |
|-------|---------|-------|
| Data/address lines | BD 0-23 | All 24 lines, tri-state, bussed parallel |
| Bus cycle control | BAPR, BMEM, BIOXE, BINPUT, BINACK, BDAP, BDRY, BMCL | All wired-OR or active drive |
| Refresh + DMA | BREF, BREQ | BREF is CPU-out shared, BREQ is wired-OR DMA request |
| Interrupts | BINT 10, BINT 11, BINT 12, BINT 13 | Wired-OR, shared across all slots |
| Memory error | BPERR | Memory cards drive, CPU listens |
| Power rails | +5 V, +12 V (and -12 V if PSU has it), GND | Distributed every slot |

**Bus pull-ups** for the wired-OR signals (BAPR, BREQ, BINT 10-13, BDRY, BINPUT, BMCL) live on the **backplane** in this design (rather than relying on the CPU card). A 4.7 kΩ resistor to +5 V on each wired-OR signal makes the bus well-behaved even before the CPU card is plugged in. Place these in a single resistor array near the CPU slot.

> **Superseded by ND's own rule (2026-11-30):** ND's "ND-100-BUS termination" sheet (General Product Information, 30 June 1988; typed out in NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`) terminates the real backplane at **both ends** of the bus, not with one 4.7 kΩ array: BD0-23 220 ohm to +5V / 330 ohm to GND (idle 3.0 V); 20 control lines 180/390 ohm to +5V (idle 3.4 V); BREF, BDRY, BINACK, BMCL, BMEM, BMINH 180/390 ohm to **+5V standby**; PA0-3, INCONTR/OUTCONTR, INIDENT/OUTIDENT, INGRANT/OUTGRANT not terminated. A backplane built to match the real machine uses those values; cards then need about 50 mA (control) / 40 mA (BD) of sink per line. The ND-Schematics 4-slot backwiring (`src/sheets/nd-100/324409-nd-100-backwiring-4-slot.rsc`) is wired from that sheet. In the list above, BPERR is named BPARERR on the 1988 sheet.

#### Category B -- Daisy-Chain Signals

There are **three** daisy-chain pairs on the C connector. Each one originates at the CPU slot and walks through every slot in physical order. **Each pair is a sequence of point-to-point links, NOT a shared net.**

| Pair | Input pin (A row) | Output pin (C row) | Purpose |
|------|-------------------|--------------------|---------|
| **INGRANT / OUTGRANT** | A23 | C23 | DMA bus-grant priority chain |
| **INIDENT / OUTIDENT** | A22 | C22 | Interrupt-IDENT priority chain |
| **INCONTR / OUTCONTR** | A21 | C21 | Bus-control priority chain (reserved for future, route it anyway so future cards work) |

**Routing rule** -- this is what the user explicitly called out:

```
                    Slot 1 (CPU)        Slot 2              Slot 3              Slot 4 (last)
                   ┌────────────┐     ┌────────────┐      ┌────────────┐      ┌────────────┐
  (chain head) ─── │ OUTGRANT   │ ──> │ INGRANT    │      │ INGRANT    │      │ INGRANT    │
   from CPU's      │            │     │ OUTGRANT   │ ──>  │ OUTGRANT   │ ──>  │ OUTGRANT   │ ──> n/c (chain end)
   internal logic  └────────────┘     └────────────┘      └────────────┘      └────────────┘
```

Same pattern, **independently**, for INIDENT/OUTIDENT and INCONTR/OUTCONTR.

**Concrete net naming** (for the schematic):

```
  GRANT_S1_OUT = CPU.OUTGRANT  ───>  Slot2.INGRANT
  GRANT_S2_OUT = Slot2.OUTGRANT ──>  Slot3.INGRANT
  GRANT_S3_OUT = Slot3.OUTGRANT ──>  Slot4.INGRANT
  GRANT_S4_OUT = Slot4.OUTGRANT ──>  (no connect)

  IDENT_S1_OUT = CPU.OUTIDENT  ───>  Slot2.INIDENT
  IDENT_S2_OUT = Slot2.OUTIDENT ──>  Slot3.INIDENT
  IDENT_S3_OUT = Slot3.OUTIDENT ──>  Slot4.INIDENT
  IDENT_S4_OUT = Slot4.OUTIDENT ──>  (no connect)

  CONTR_S1_OUT = CPU.OUTCONTR  ───>  Slot2.INCONTR
  CONTR_S2_OUT = Slot2.OUTCONTR ──>  Slot3.INCONTR
  CONTR_S3_OUT = Slot3.OUTCONTR ──>  Slot4.INCONTR
  CONTR_S4_OUT = Slot4.OUTCONTR ──>  (no connect)
```

For an **N-slot backplane**, this is **3 × N nets** (or 3 × (N-1) point-to-point links plus 3 dangling chain ends). Do not be tempted to short these together "just in case" -- the OUTGRANT driver on the original 3202D is **74F00 push-pull** and will fight any other driver. Wiring two OUTGRANTs to the same net will damage chips.

The **CPU slot is always the chain head** by convention. By construction, **slot N has higher priority than slot N+1** for all three chains. Plan slot ordering accordingly: put performance-critical or latency-sensitive controllers (HDLC, SMD) close to the CPU slot.

#### Category C -- Slot-Unique Hard-Wired Pins (PA 0-3)

The Position Address pins are inputs to every controller card and tell the card which physical slot it lives in. They are **not connected** to a shared bus net; instead, the backplane PCB has **per-slot fixed wiring** to GND or +3.3 V/+5 V (level matches the card's input buffer).

| Signal | Pin | Encodes |
|--------|-----|---------|
| **PA 0** | C13 | bit 0 |
| **PA 1** | A13 | bit 1 |
| **PA 2** | C14 | bit 2 |
| **PA 3** | A14 | bit 3 |

A 4-bit code allows **up to 16 distinct slot addresses**, plenty for any homebrew backplane.

**Encoding scheme** (active LOW = 0, pull-up = 1):

| Slot | PA3 | PA2 | PA1 | PA0 | Hex |
|------|-----|-----|-----|-----|-----|
| 1 (CPU) | 1 | 1 | 1 | 1 | F |
| 2 | 1 | 1 | 1 | 0 | E |
| 3 | 1 | 1 | 0 | 1 | D |
| 4 | 1 | 1 | 0 | 0 | C |
| 5 | 1 | 0 | 1 | 1 | B |
| ... | ... | ... | ... | ... | ... |
| 16 | 0 | 0 | 0 | 0 | 0 |

> Note: the exact encoding (Gray code, binary, hex) is not pinned down by the bus spec -- I/O cards typically use these bits as a *tag* and the OS configures the device-number-to-slot mapping. The simplest scheme is **straight binary**, with slot 0 = CPU.

On the PCB, each slot connector's PA0-3 pins go to **per-slot 0-ohm jumper pads** that select GND or +5 V. To change the slot address, depopulate the wrong jumper and populate the right one. No DIP switch, no rework -- just one resistor pad per bit.

#### Category D -- CPU-Crate-Only Signals (LOAD/RESTART/RUN/CONTINUE/STOP)

These are control-panel signals on Row B pins 12-16. They are wired-OR shared bus signals, but only meaningful if you have a physical control panel or a diagnostic device.

| Signal | Pin | Notes |
|--------|-----|-------|
| LOAD | B12 | Activate load microprogram (STOP mode only) |
| RESTART | B13 | Start at address 20₈ (STOP mode only) |
| RUN | B14 | CPU is currently running (CPU output) |
| CONTINUE | B15 | Resume from STOP |
| STOP | B16 | Force STOP mode |

Backplane handling:

- **If you have no control panel**: leave these as a **2x5 pin header** at one edge of the backplane. Pull LOAD/RESTART/CONTINUE/STOP to +5 V via 10 kΩ (inactive). Bring RUN out as an output. The header is for plugging in a panel later.
- **If you have a control panel**: route the panel ribbon cable to that header.
- **For our CPU-mode controller card**: the BB48R can drive these signals via firmware (it lives in the CPU slot). The header is still a useful debug interface.

#### Slot Layout (visual)

```
  +─── DIN 41612 socket per slot (vertical THT, 96-pin) ───+
  │                                                       │
  │  Slot 1     Slot 2     Slot 3     Slot 4              │
  │  (CPU)      (Floppy)   (HDLC)     (last/SMD)          │
  │  ┌───┐      ┌───┐      ┌───┐      ┌───┐               │
  │  │   │ ───> │   │ ───> │   │ ───> │   │ ───> n/c      │  GRANT chain
  │  │   │ ───> │   │ ───> │   │ ───> │   │ ───> n/c      │  IDENT chain
  │  │   │ ───> │   │ ───> │   │ ───> │   │ ───> n/c      │  CONTR chain
  │  │   │      │   │      │   │      │   │               │
  │  └───┘      └───┘      └───┘      └───┘               │
  │   ====     ====        ====       ====                │
  │   |||| Shared bus signals (BD 0-23, BAPR, ...) ||||   │
  │   ====     ====        ====       ====                │
  │  PA=F      PA=E       PA=D       PA=C                 │  (slot-unique)
  │                                                       │
  │  +5V/+12V/GND distribution (every slot)               │
  │                                                       │
  +─── Control Panel header (LOAD/RESTART/RUN/...)  ──────+
  +─── Molex 15-24-4745 PSU connector  ───────────────────+
```

> **Slot ordering matters**: higher priority cards go closer to the CPU slot (left in the diagram). Once the slot order is fixed in the PCB it is hard to change because the IDENT/GRANT chains are physically wired between specific connector positions.

#### Slot Position Coding (PA 0-3)

Per the bus spec, each slot has **Position Address (PA) 0-3** signals that are hard-wired on the backplane. The card reads these to know its physical slot number.

| Slot | PA0 | PA1 | PA2 | PA3 | Binary | Decimal |
|------|-----|-----|-----|-----|--------|---------|
| 1 | 0 | 0 | 0 | 0 | 0000 | 0 |
| 2 | 1 | 0 | 0 | 0 | 0001 | 1 |
| 3 | 0 | 1 | 0 | 0 | 0010 | 2 |
| 4 | 1 | 1 | 0 | 0 | 0011 | 3 |
| ... | ... | ... | ... | ... | ... | ... |

The PA pins are simple GND or pull-up jumpers per slot, encoded according to the slot position.

#### Backplane Power Distribution

| Rail | Source | Distribution |
|------|--------|--------------|
| +5V | Molex pin 4 (red) | All bus pins 2/31 (every slot) |
| +12V | Molex pin 1 (yellow) | Bus pin 28 (memory rail) |
| GND | Molex pins 2/3 (black) | All bus GND pins 1/11/24/32 (every slot) |
| -12V | Optional Molex (depends on PSU) | Bus pin 27 (analog supply) |
| +15V | LDO from +12V (or external) | Bus pin 25 (analog +) |
| -15V | LDO from -12V (or external) | Bus pin 27 (analog -) |
| 5V Standby | Optional, external | Bus pin 30 |

For simplicity, **+15V/-15V are optional** -- only needed if analog process I/O cards are used. Most digital controller cards don't need them.

#### Power Switch and LED

| Component | Notes |
|-----------|-------|
| Power switch | SPST toggle, rated 5A @ 12V minimum, panel mount |
| Power LED | Green 0805 SMD, 1K resistor to +5V (LED on when bus powered) |
| Optional: per-rail LEDs | Separate LEDs for +5V and +12V rails to verify both present |
| Optional: polyfuse | 3A polyfuse on +5V rail to protect against short circuits |

#### Backplane Components List

| Item | Quantity | Part |
|------|----------|------|
| DIN 41612 Type C female receptacle (96-pin) | 4-8 | Standard part, sourced from Farnell/Mouser |
| Molex 15-24-4745 PC PSU connector | 1 | Farnell **1391827** |
| SPST toggle switch | 1 | Panel mount, 5A rating |
| Power LED (green, 0805 SMD) | 1 | Standard |
| Current limiting resistor (1K) | 1 | 0805 SMD |
| Polyfuse (3A) | 1 (optional) | 0805 SMD or through-hole |
| Decoupling caps (10uF + 0.1uF per slot) | 2 per slot | 0805/0603 SMD |
| Mounting holes | 4 | M3 standoff |

#### PCB Notes

- **Power distribution**: Star-grounded, with the Molex connector as the central point
- **Signal routing**: Bus signals run as parallel traces across the slot array
- **Decoupling**: 10uF + 0.1uF caps per slot, close to the connectors
- **Trace impedance**: Not critical at the bus speeds, but keep traces short
- **Layer count**: **2-layer is sufficient** for the backplane (no high-speed signals; everything is at the ND-100 bus rate of ~8 MHz). Top = signals, bottom = ground pour + power distribution.
- **Mechanical**: Mounting holes for case, optional rack mount
- **Dimensions**: depends on slot count -- 4 slots = ~150 mm x 100 mm

#### Test Setup with Backplane

```
   +-----------------+         +-----------------+
   | Backplane PCB   |         | PC PSU          |
   |  4 x slots      |<--Molex-| (5V + 12V out)  |
   |  Power switch   |         +-----------------+
   |  Power LED      |
   +-----------------+
        |    |    |    |
        |    |    |    +- Slot 4: Controller (Device mode, last)
        |    |    +- Slot 3: Controller (Device mode)
        |    +- Slot 2: Controller (Device mode)
        +- Slot 1: Controller (CPU mode, MODE_SELECT jumper IN)
                  OR real ND-100 CPU card if available
```

This setup lets you:
- Run integration tests without a real ND-100
- Validate bus protocol on real hardware
- Develop and debug controller firmware safely
- Stress test with multiple devices

---

### Complete Bill of Materials (BOM)

This is the consolidated BOM for one controller card with the **recommended configuration**: Olimex BB48R socketed, BD bus interface (Design 2), Pi Zero header (optional populate), and all support circuitry.

#### Modules (Pre-built Boards)

| Item | Part | Qty | Cost (USD) | Notes |
|------|------|-----|-----------|-------|
| MCU module | **Olimex RP2350-PICO2-BB48R** | 1 | ~$15 | Socketed via female pin headers |
| Wireless companion (optional) | **Raspberry Pi Zero 2 W** | 0-1 | ~$15 | Plugs into 40-pin header |

#### Bus Interface ICs (SMD)

| Item | Part | Qty | Cost (USD) | Function |
|------|------|-----|-----------|----------|
| Input latches | **74LVC574** (SOIC-20 or TSSOP-20) | 3 | $1.50 | Capture BD 0-23 on /BAPR |
| Output latches | **74LVC574** | 3 | $1.50 | Hold MCU output before driving |
| Output drivers | **74LVT245** | 3 | $2.40 | 3.3V to 5V level shift, drive bus |
| Schmitt input buffer | **74LVC14** (SOIC-14) | 1 | $0.30 | Clean control signal inputs |
| Open-drain output | **74LVC07** (SOIC-14) | 1 | $0.30 | Drive wired-OR signals (BREQ, BINT, BDRY, BINPUT, BDAP) |
| Daisy-chain bypass | **74LVC125** (SOIC-14) | 1 | $0.30 | INIDENT/INGRANT pass-through |
| **Subtotal Bus Interface** | | **12 chips** | **$6.30** | |

#### Power Distribution (SMD)

| Item | Part | Qty | Cost (USD) | Function |
|------|------|-----|-----------|----------|
| Schottky diode | **SS14** (SMA) | 1 | $0.10 | D1: BB48R VDD_SYS source OR-ing |
| Ideal diode IC | **LTC4412** or **MAX40200** | 1 | $1.50 | D2: Pi Zero +5V source OR-ing (low Vdrop) |
| Polyfuse | **MF-MSMF200** (2A, 0805) | 2 | $0.60 | F1 (bus 5V), F2 (Pi Zero 5V) |
| TVS diode | **SMBJ5.0A** | 1 | $0.20 | TVS clamp on +5V_LOCAL |
| Bulk cap (Pi Zero) | **1000 uF aluminum polymer** (low ESR) | 1 | $0.80 | WiFi TX burst handling |
| Bulk cap (Pi Zero) | **470 uF tantalum** | 1 | $0.40 | Boot inrush |
| Mid cap (Pi Zero) | 10 uF ceramic 1206 X5R | 1 | $0.05 | Mid-frequency decoupling |
| HF cap (Pi Zero) | 0.1 uF ceramic 0603 X7R | 1 | $0.01 | Switching noise |
| BB48R input cap | 47 uF ceramic 1210 | 1 | $0.30 | Bus 5V input |
| BB48R output cap | 10 uF + 0.1 uF ceramic | 2 | $0.06 | 3.3V output decoupling |
| Per-chip decoupling | 0.1 uF ceramic 0603 | ~15 | $0.30 | One per IC |
| Bulk decoupling | 10 uF ceramic 0805 | ~5 | $0.30 | Distributed bulk caps |
| **Subtotal Power** | | | **~$4.62** | |

#### Pull Resistors

| Item | Part | Qty | Cost (USD) | Function |
|------|------|-----|-----------|----------|
| Pull-up resistor arrays | 10K x 4 SMD network (0603 x4) | 4 | $0.40 | Pull-ups for BD output OE, /BD_OE_BUS, etc. |
| Pull-down resistor arrays | 10K x 4 SMD network | 2 | $0.20 | Pull-downs for daisy-chain enables |
| Discrete pull resistors | 10K 0603 SMD | ~10 | $0.10 | Misc. pull-ups/downs |
| **Subtotal Resistors** | | | **~$0.70** | |

#### Connectors

| Item | Part | Qty | Cost (USD) | Function |
|------|------|-----|-----------|----------|
| **C connector** | **DIN 41612 Type C, 96-pin male right-angle** | 1 | $5.00 | Bus connection (THT) |
| BB48R sockets | 2x 27-pin female header (0.1" pitch, 0.6" row spacing) | 2 | $0.80 | BB48R module socketing |
| Pi Zero header | 2x20 pin male header (0.1" pitch) | 1 | $0.50 | Pi Zero connection |
| Standoffs (Pi Zero) | M2.5 nylon standoff + screw | 4 | $0.50 | Pi Zero mechanical mount |
| **Subtotal Connectors** | | | **~$6.80** | |

#### LEDs and Misc

| Item | Part | Qty | Cost (USD) | Function |
|------|------|-----|-----------|----------|
| Status LEDs | 0805 SMD (assorted colors) | ~10-15 | $1.00 | Power, activity, error indicators |
| LED current limiters | 1K 0603 SMD | ~10-15 | $0.20 | LED resistors |
| **Subtotal LEDs** | | | **~$1.20** | |

#### PCB

| Item | Part | Qty | Cost (USD) | Notes |
|------|------|-----|-----------|-------|
| **PCB** (LOKI rev1: 4-layer, 99.8 x 98.46 mm, JLCPCB) | -- | 1 | not re-priced | Rev1 is routed on 4 layers (signals outside, GND and +3V3 planes inside). The earlier estimate of $2-5 was for a 2-layer board and has not been checked for 4 layers. |

#### Total Cost per Controller Card

| Configuration | Cost |
|---------------|------|
| **Base card** (Olimex BB48R + bus interface + power, no Pi Zero) | **~$33-43** |
| **Full card** (with Pi Zero 2 W populated) | **~$48-58** |
| **Quantity 10** (PCB unit cost drops) | **~$30-50 per card** |

#### Optional Components (Not in Base BOM)

| Item | When to Add | Cost |
|------|-------------|------|
| 74HC595 shift register | If you want to free GPIOs by multiplexing slow signals via SD SPI bus | $0.30 |
| ATF1502 CPLD or 74LVC02 NOR | V2 hardware IDENT comparator (not needed for V1 "last card" simplification) | $0.30-3.00 |
| Additional SMD pull resistors | For custom features | <$0.50 |
| Through-hole headers | For debug probes (SWD, UART) | $0.50 |

#### Backplane BOM (Separate Card)

The backplane is a separate PCB. Its BOM is:

| Item | Part | Qty | Cost (USD) | Notes |
|------|------|-----|-----------|-------|
| **PCB** (2-layer, ~150 x 100 mm) | -- | 1 | $5-15 | Larger area for slot count |
| DIN 41612 Type C female receptacles | -- | 4-8 | $5 each | One per slot |
| Power connector | **Molex 15-24-4745** (Farnell 1391827) | 1 | $1.00 | PC PSU 4-pin Molex |
| Power switch | SPST toggle, 5A | 1 | $2.00 | Panel mount |
| Power LED | Green 0805 + 1K resistor | 1 | $0.20 | Bus power indicator |
| Polyfuse | 3A polyfuse (optional) | 1 | $0.30 | Short circuit protection |
| Decoupling caps | 10uF + 0.1uF per slot | 8-16 | $0.50 | Per-slot decoupling |
| **Backplane total** | | | **~$30-50** | (4-slot configuration) |

#### Total Project Cost (10 Controllers + 1 Backplane)

| Item | Quantity | Unit Cost | Subtotal |
|------|----------|-----------|----------|
| Controller cards (full config) | 10 | $50 | $500 |
| Pi Zero 2 W modules | 10 (or fewer if mixed) | $15 | $150 |
| Backplane | 1 | $40 | $40 |
| PC PSU (used) | 1 | $20 | $20 |
| Cables and standoffs | 1 set | $20 | $20 |
| **Total** | | | **~$730** |

This buys you a fully working ND-100 emulator + multi-device controller test setup.

---

### JLCPCB Parts and KiCad Integration

For PCB manufacturing and assembly via **JLCPCB**, we need to use parts from JLCPCB's parts library. JLCPCB sources from **LCSC** (their parts catalog at lcsc.com) and offers two categories:

| Type | Cost | Notes |
|------|------|-------|
| **Basic parts** | No setup fee | ~700 most-common parts (resistors, caps, transistors, common ICs). Always available. |
| **Extended parts** | **$3 setup fee per design + part cost** | Larger catalog (~50K parts). One-time fee per BOM, applies even if you use 1 of them. |

#### Workflow

1. **Browse parts** at https://jlcpcb.com/parts/componentSearch -- search by name, MPN, or LCSC number
2. **Note LCSC part numbers** (format: `Cnnnnnn`) for each component
3. **Convert LCSC parts to KiCad libraries** using `easyeda2kicad` or `JLC2KiCadLib`
4. **Use the KiCad-JLCPCB-Tools plugin** to manage BOM and Component Placement List (CPL)
5. **Generate BOM and CPL** files for JLCPCB assembly upload
6. **Submit gerbers + BOM + CPL** to JLCPCB for PCB + assembly

#### Recommended KiCad Tools

| Tool | Purpose | Source |
|------|---------|--------|
| **easyeda2kicad** | Convert LCSC parts to KiCad symbols/footprints/3D models | [PyPI](https://pypi.org/project/easyeda2kicad/) -- `pip install easyeda2kicad` |
| **JLC2KiCadLib** | Same purpose, alternative tool | [PyPI](https://pypi.org/project/JLC2KiCadLib/) |
| **Pre-built JLCPCB KiCad Library** | Ready-to-use library of basic parts | [GitHub: CDFER/JLCPCB-Kicad-Library](https://github.com/CDFER/JLCPCB-Kicad-Library) |
| **KiCad-JLCPCB-Tools** | KiCad plugin for BOM/CPL generation and JLCPCB workflow | KiCad PCM (Plugin and Content Manager) |

##### Using easyeda2kicad

```bash
# Install
pip install easyeda2kicad

# Download a single component (symbol + footprint + 3D)
easyeda2kicad --full --lcsc_id=C6097    # 74LVC574 example
easyeda2kicad --full --lcsc_id=C2480    # SS14 Schottky example

# Or just symbol/footprint/3D individually
easyeda2kicad --symbol --footprint --3d --lcsc_id=C6097
```

This generates:
- `easyeda2kicad.kicad_sym` -- KiCad 7+ symbol library
- `easyeda2kicad.pretty/` -- footprint library folder
- `easyeda2kicad.3dshapes/` -- 3D models (.STEP and .WRL)

> ⚠ **Always verify** the converted symbols/footprints against datasheets before committing to PCB. Tool conversions are not always perfect, especially for unusual packages.

#### LCSC Part Numbers for Our BOM

**Note**: LCSC stock and prices change. Always verify each part on jlcpcb.com/parts/componentSearch before finalizing the BOM. The numbers below are common variants and starting points -- substitutes may be needed.

##### Bus Interface ICs

| Part | Recommended LCSC | Package | Type | Notes |
|------|-----------------|---------|------|-------|
| **74LVC574** (input/output latch) | **C6097** (Nexperia) | SOIC-20 | Extended | ~$1.20 each. Multiple manufacturers available. |
| **74LVT245** (output driver) | **C82393** (Nexperia 74LVT245A) | SOIC-20 | Extended | Alternative: 74LVC8T245 (C32431) |
| **74LVC14** (Schmitt input) | **C5181** (Nexperia 74LVC14A) | SOIC-14 | Extended | |
| **74LVC07** (open-drain output) | search "74LVC07" | SOIC-14 | Extended | Sometimes harder to find -- alt: 74HC07 (C7501) |
| **74LVC125** (3-state buffer) | **C6087** (Nexperia 74LVC125A) | SOIC-14 | Extended | |

##### Power Distribution

| Part | LCSC | Package | Type | Notes |
|------|------|---------|------|-------|
| **SS14** (Schottky D1) | **C2480** | SMA (DO-214AC) | **Basic** | Very common, no extended fee |
| **LTC4412** (ideal diode D2) | search "LTC4412" | SOT-23-6 or MSOP-8 | Extended | Linear Tech / ADI part |
| **MAX40200** (alternative D2) | search "MAX40200" | SOT-23-6 | Extended | Maxim/ADI part |
| **MF-MSMF200** (2A polyfuse F1, F2) | search "polyfuse 2A" | 1812 SMD | Extended | Bourns or Littelfuse |
| **SMBJ5.0A** (TVS clamp) | **C8466** | SMB | Extended | |
| **1000 uF aluminum polymer** | search by value | various | Extended | Panasonic SP-Cap or similar |
| **470 uF tantalum** | search by value | Case D or E | Extended | -- |
| **47 uF / 10 uF / 0.1 uF ceramic caps** | various | 0603/0805/1206 | **Basic** | Standard JLCPCB basic library |

##### Resistors

| Part | LCSC | Package | Type |
|------|------|---------|------|
| **10K resistor 0603** | **C25804** | 0603 | **Basic** |
| **1K resistor 0603** | **C21190** | 0603 | **Basic** |
| **10K x 4 resistor network** | search "10K array 4x" | 0804 / 0612 | Extended |

Most resistors are JLCPCB basic parts -- no extra fee.

##### LEDs

| Part | LCSC | Package | Type |
|------|------|---------|------|
| **Green LED 0805** | **C84256** | 0805 | **Basic** |
| **Red LED 0805** | **C84257** | 0805 | **Basic** |
| **Yellow LED 0805** | **C72038** | 0805 | **Basic** |
| **Blue LED 0805** | **C72041** | 0805 | **Basic** |

LEDs are commonly basic parts.

##### Connectors (Often NOT in JLCPCB Library)

JLCPCB's parts library is mainly SMD components. **Through-hole connectors** like the DIN 41612 and 0.1" headers are usually NOT in the JLCPCB library. You need to:
- **Hand-solder** these after JLCPCB returns the PCB
- **Or source separately** and assemble yourself
- **Or specify "PCBA with through-hole assembly"** (extra cost) if JLCPCB offers it for your design

| Part | Source | Notes |
|------|--------|-------|
| **DIN 41612 Type C 96-pin male right-angle** | Mouser, Farnell, Digi-Key | Search "DIN 41612 male right angle 96 pin C". Try Harting or ept brand. |
| **2x 27-pin female header (BB48R sockets)** | Pollin, Farnell, Mouser, Adafruit | Standard 0.1" 0.6" row spacing |
| **2x20 pin male header (Pi Zero)** | Farnell, Mouser, Digi-Key | Standard 40-pin 2x20 0.1" header |

> **JLCPCB hand-assembly note**: For 10-card runs, hand-soldering 3-4 through-hole connectors per card is feasible (~5 minutes per card). For larger runs, consider JLCPCB's PCBA service which now supports some through-hole parts.

#### KiCad-JLCPCB-Tools Plugin

This KiCad plugin streamlines the JLCPCB assembly workflow:

| Feature | Benefit |
|---------|---------|
| Per-component LCSC field | Add LCSC numbers directly in KiCad symbol properties |
| BOM generation | Generates JLCPCB-compatible BOM CSV |
| CPL generation | Generates Component Placement List with rotation correction |
| Part stock checking | Real-time stock status from JLCPCB |
| Rotation database | Built-in database of rotation corrections for common parts (JLCPCB uses different orientation conventions than KiCad) |

**Install**: KiCad → Tools → Plugin and Content Manager → search "JLCPCB"

**Usage**: Right-click any component → JLCPCB Tools → Set LCSC Part. The plugin saves the LCSC number in the symbol's `LCSC` custom field. When generating production files, it creates `bom.csv` and `cpl.csv` automatically.

#### Per-Design Workflow

1. **Start KiCad project**, add the standard libraries
2. **Run easyeda2kicad** for each LCSC part you'll use:
   ```bash
   for lcsc in C6097 C82393 C5181 C2480 C25804 C84256; do
       easyeda2kicad --full --lcsc_id=$lcsc
   done
   ```
3. **Add the generated libraries** to KiCad project (Preferences → Manage Symbol/Footprint Libraries)
4. **Place components** in schematic, using the converted symbols
5. **Set LCSC numbers** in each symbol's properties (or use KiCad-JLCPCB-Tools plugin to automate)
6. **Run DRC** to verify the PCB
7. **Generate gerbers** + drill files (KiCad → File → Plot)
8. **Generate BOM and CPL** via KiCad-JLCPCB-Tools plugin
9. **Upload to JLCPCB** at jlcpcb.com → Order Now → upload zip + BOM + CPL
10. **Verify** the JLCPCB part placement preview before confirming order

#### Cost Considerations for Extended Parts

JLCPCB charges a **$3 setup fee per BOM** that contains extended parts. Most of our specialty parts (74LVC family, ideal diode IC, polyfuse) are extended parts. So:

- **One-time $3 extra** per design submission (not per part)
- This is per **order**, so 10 boards in one order share the $3 fee
- The design becomes economical at quantity 5+

**Typical assembly cost for 10 controller cards** (estimated):
- PCB cost (2-layer, ~100 x 100 mm, HASL): **~$5-10 for 10** (JLCPCB 2-layer is dramatically cheaper than 4-layer)
- SMD assembly (10 boards, ~30 components each): ~$50-80
- Components (extended): ~$5 setup + ~$50 = ~$55
- Components (basic): ~$10
- **Total**: ~$140-185 for 10 fully-assembled cards (without modules)

Plus: 10x Olimex BB48R (~$150) + optional Pi Zero 2 W (~$150) = ~$440-485 total.

#### Verification Before Ordering

Before submitting to JLCPCB, verify:
- [ ] Every component in the BOM has an LCSC number
- [ ] Stock check shows >0 for all extended parts at the order time
- [ ] CPL placements are correct (use the JLCPCB preview)
- [ ] Pin 1 markers and rotation match the parts (rotation corrections applied via plugin)
- [ ] Through-hole connectors are NOT in the BOM (assemble manually after delivery)
- [ ] Polarized parts (diodes, electrolytic caps, LEDs) have correct orientation
- [ ] No DRC errors in KiCad

---

### Open Design Questions

Most of the V1 critical questions have been resolved (see "Resolved decisions" below). What remains is mostly validation work that has to wait until we have a real PCB on a real bus.

#### Resolved decisions (V1 locked in)

| Question | Decision | Where it lives in this doc |
|----------|----------|----------------------------|
| MCU module | Olimex RP2350-PICO2-BB48R | "Selected Hardware Module" section |
| BD bus interface architecture | Design 2: 8-bit shared MCU↔latch bus, PIO-driven | "BD 0-23 Bus Interface Architecture" |
| Trigger detection | PIO sample-on-change with mask compare (no external NOR) | "PIO Architecture" |
| /BINT 10-13 drive | 4-bit mask on DBUS latched by LE_INT (GPIO3; GPIO39 until 2026-12-01) into a 4th 74LVC574 (output enable /OE_INT = GPIO40, 10K pull-up) → 74LVC06 inverting open-drain; frees GPIO2, 3 | Pin Allocation Summary + DESIGN UPDATE banner |
| IDENT/GRANT pass-through | 74LVC125 quad 3-state buffer, hardware default pass + PIO override | "IDENT/GRANT Daisy-Chain Pass-Through Chip" |
| Level shifters | 74LVC574 (input latches), 74LVT245 (output drivers), 74LVC14 (input sniff buffers), 74LVC07 (open-drain outputs) | "Design 2 Detailed Implementation" |
| SD card | Use the on-board BB48R microSD slot via SPI1 (already wired GPIO9-11/24) | "SD Card Support" |
| Companion computer | Optional Raspberry Pi Zero on a 40-pin header, Pi Zero is SPI master | "Companion Computer: Raspberry Pi Zero Connector" |
| Power | Dual-source (USB-C OR backplane 5 V) Schottky-OR'd, separate ideal-diode for Pi Zero | "Power Distribution Design" |
| CPU emulation mode | Same PCB, jumper-selected at boot | "ND-100 CPU Emulation Mode" |
| Backplane | Separate PCB, PC PSU power, 4 slots V1 | "Backplane Design" |

#### Still open -- needs hardware validation

These cannot be answered from datasheets alone. They need a real PCB on a real ND-100 backplane:

1. **Daisy-chain pass-through delay** -- measure actual `/INIDENT` → `/OUTIDENT` propagation through the 74LVC125. Datasheet says 3-5 ns; we need to confirm we stay well under the 100 ns IDENT window even with two cards in series.
2. **Bus loading** -- how many of these cards can hang off a real ND-100 backplane before signal integrity degrades? Need to measure rise/fall times on /BAPR with 1, 2, 4, 8 cards installed.
3. ~~**Pull-up resistors** -- are the CPU card's existing bus pull-ups sufficient, or do we need additional bus termination on the backplane? This depends on bus length and card count.~~ **Settled 2026-11-30 by ND's "ND-100-BUS termination" sheet (30 June 1988; NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`):** the backplane terminates both ends of the bus (BD 220/330 ohm, control 180/390 ohm to +5V or +5V standby). LOKI adds no bus pull-ups. What remains open is the other side of it: whether LOKI's bus drivers can sink about 50 mA per control line and 40 mA per BD line at a valid LOW (see `BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`, "Backplane Termination").
4. **DMA throughput at full SMD rate** -- we calculate ~1.5-2 MB/s on the BD path, which should be plenty. Need to confirm with a real SMD-class transfer (256 KB sustained).
5. **Pi Zero peak current during WiFi TX** -- 500 mA peak is the spec, but the 1A polyfuse and bulk caps need to be verified on a scope under real WiFi load.
6. **Schottky OR-ing forward drop** -- SS14 has Vf ≈ 0.45 V at 1 A. With both USB and bus 5V present, the higher rail wins. Confirm both rails stay above 4.75 V at the Olimex VBUS pin under full Pi Zero + level-shifter load.
7. **PIO trigger latency end-to-end** -- from /BAPR falling edge on the bus to PIO IRQ in the MCU. Calculated ~70-90 ns; needs real measurement.

#### Nice to have (not blocking)

8. **Card detect signal** -- the BB48R microSD slot has a card-detect line; expose it to the application as a status flag.
9. **Per-device status LEDs** -- one LED per emulated device on the front edge of the card. Driven via 74HC595 to keep GPIO cost at 3 pins. Already designed in the LED Indicator section.
10. **Console UART** -- USB CDC is the primary debug channel; UART0 on GPIO0/1 is taken by the Pi Zero handshake. Live with USB CDC.
11. **JTAG/SWD header** -- BB48R already exposes SWDIO/SWCLK on the SWD1 connector at the top of the module. No additional header needed on the controller card.

---

### Pin Allocation Summary

> **This is the locked-in pin map for the Olimex RP2350-PICO2-BB48R.** Six GPIO are reserved by the module itself (GPIO8 PSRAM, GPIO9-11 SD, GPIO24 SD, GPIO25 LED). The remaining 42 GPIO are allocated below. Detailed reasoning is in the "Pin Layout for Latched Architecture" and "BD 0-23 Bus Interface Architecture" sections earlier in this document — this section is the single-page reference.

```
BB48R MODULE-RESERVED (do not touch):
  GPIO8      -> PSRAM CS (QMI_CS1n) ............... 8 MB QSPI PSRAM
  GPIO9      -> SD card CS (SPI1_CSn) ............. on-board microSD
  GPIO10     -> SD card CLK (SPI1_SCK / SD_CLK) ... on-board microSD
  GPIO11     -> SD card CMD (SPI1_TX / SD_CMD) .... on-board microSD
  GPIO24     -> SD card DAT0 (SPI1_RX / SD_DAT0) .. on-board microSD
  GPIO25     -> User LED (User_Led) ............... on-board green LED

LOW BANK (GPIO0-31) -- Time-critical bus interface:

  Pi Zero companion (optional, populated if Pi Zero is fitted):
  GPIO0      -> INT_BB48R         (output to Pi Zero, "I have data")
  GPIO1      -> INT_FROM_ZERO     (input from Pi Zero, optional)

  Bus interrupts (LATCHED via LE_INT - see DESIGN UPDATE banner):
  GPIO2      -> (free)            (was /BINT 12 direct drive)
  GPIO3      -> LE_INT            (strobe /BINT 10..13 mask + CAPTURE on DBUS into 4th 74LVC574; was GPIO39)

  SPI0 to Pi Zero (optional, also pUEXT-compatible):
  GPIO4      -> SPI0_RX  / MISO   (Pi Zero SPI master mode)
  GPIO5      -> SPI0_CSn / CS     (Pi Zero SPI master mode)
  GPIO6      -> SPI0_SCK          (Pi Zero SPI master mode)
  GPIO7      -> SPI0_TX  / MOSI   (Pi Zero SPI master mode)

  PIO read group -- single contiguous 12-bit block (atomic IN PINS, 12):
  GPIO12-19  -> DBUS 0-7          (shared 8-bit MCU<->latch bus)
  GPIO20     -> /BAPR_IN  (sniff) (PIO trigger bit 8)
  GPIO21     -> /BIOXE_IN (sniff) (PIO trigger bit 9)
  GPIO22     -> /BDAP_IN  (sniff) (PIO trigger bit 10)
  GPIO23     -> /BDRY_IN  (sniff) (PIO trigger bit 11)

  Latch control (LOW bank end -- close to PIO read group):
  GPIO26     -> /OE_IN_0          (read-enable input latch 0, BD 0-7)
  GPIO27     -> /OE_IN_1          (read-enable input latch 1, BD 8-15)
  GPIO28     -> /OE_IN_2          (read-enable input latch 2, BD 16-23)
  GPIO29     -> LE_OUT_0          (latch-enable output latch 0, BD 0-7)
  GPIO30     -> LE_OUT_1          (latch-enable output latch 1, BD 8-15)
  GPIO31     -> LE_OUT_2          (latch-enable output latch 2, BD 16-23)

HIGH BANK (GPIO32-47) -- Slower signals, no PIO timing constraint:

  Bus drive enable:
  GPIO32     -> /BD_OE_BUS        (master OE for 3x 74LVT245 output drivers)

  Other input sniffs (read directly via gpio_get(), no PIO):
  GPIO33     -> /BMEM_IN          (74LVC14 buffered)
  GPIO34     -> /BINACK_IN        (74LVC14 buffered)
  GPIO35     -> /BMCL_IN          (74LVC14 buffered, master clear)
  GPIO36     -> /BINPUT_IN        (74LVC14 buffered)
  GPIO37     -> /INGRANT_IN       (daisy chain in)
  GPIO38     -> /INIDENT_IN       (daisy chain in)

  Bus error + interrupt latch enable:
  GPIO39     -> BERROR_IN          (74LVC14 buffered, active high; LE_INT moved to GPIO3 2026-12-01)
  GPIO40     -> /OE_INT            (output enable of the interrupt latch, active-low; HIGH = all /BINT released)

  Bus output drives (74LVC07 open-drain, except where noted):
  GPIO41     -> /BAPR_OUT         (drive BAPR during DMA cycles)
  GPIO42     -> /BDRY_OUT         (drive BDRY when responding)
  GPIO43     -> /BINPUT_OUT       (drive BINPUT during IOX read / DMA write)
  GPIO44     -> /BDAP_OUT         (drive BDAP during DMA cycles)
  GPIO45     -> /BREQ_OUT         (drive BREQ to request DMA)

  Daisy-chain pass-through control (74LVC125 OE):
  GPIO46     -> /OE_DAISY_GRANT   (controls grant pass-through)
  GPIO47     -> /OE_DAISY_IDENT   (controls ident pass-through)
```

#### Pin Budget Check

| Group | Pins | GPIOs |
|-------|------|-------|
| Module reserved | 6 | 8, 9, 10, 11, 24, 25 |
| Pi Zero INT pair | 2 | 0, 1 |
| Bus interrupts (4 levels) | 4 | 2, 3, 39, 40 |
| Pi Zero SPI0 | 4 | 4, 5, 6, 7 |
| **PIO read group (8 DBUS + 4 trigger)** | **12** | **12-23 (contiguous)** |
| Latch control (3 OE + 3 LE) | 6 | 26-31 |
| /BD_OE_BUS master enable | 1 | 32 |
| Other input sniffs | 6 | 33-38 |
| Bus output drives | 5 | 41-45 |
| Daisy chain control | 2 | 46-47 |
| **Total used** | **48** | **all 48 GPIO** |

> **Every GPIO is allocated.** No spares. If a future requirement needs another pin, the candidates to free up are: GPIO0/1 (Pi Zero INT — collapse to a single bidirectional handshake), or one of the "other input sniffs" (e.g. fold /BINACK and /BMEM into a single PIO read group at the cost of one more PIO state machine). Anything beyond that requires moving to a different RP2350 module or adding an I/O expander.

#### Bank-by-bank Justification

| Why this pin lives where it lives | |
|---|---|
| **GPIO12-23 contiguous** | The 8 DBUS lines + 4 trigger sniffs **must** be one contiguous block in the LOW bank so a single PIO `IN PINS, 12` instruction can sample them atomically with mask-compare. This is the entire reason DBUS is on GPIO12-19 instead of GPIO0-7 -- moving it gets it adjacent to the trigger group. |
| **Latch control GPIO26-31** | LE/OE pulses must be deterministic (PIO sideset or PIO `out pins`). LOW bank is required for PIO sideset to share a state machine with the DBUS read instruction. GPIO26-31 is the next contiguous block after the read group with no module reservations in the way. |
| **/BD_OE_BUS on GPIO32** | Master output enable does not pulse per byte -- it goes LOW once at the start of a drive cycle and HIGH once at the end. HIGH bank (GPIO32) is fine; no PIO timing constraint. |
| **Bus output drives in HIGH bank** | /BAPR_OUT, /BDRY_OUT, /BINPUT_OUT, /BDAP_OUT, /BREQ_OUT all change at human-perceptible bus-cycle granularity (hundreds of ns minimum). HIGH bank GPIO via standard SDK calls is fast enough -- no PIO needed. |
| **Daisy chain GPIO46-47** | /OE_DAISY_GRANT and /OE_DAISY_IDENT switch state at most a few times per IDENT/DMA cycle. HIGH bank is fine. |

---

### Next Steps

Architecture is locked in. Remaining work:

1. **KiCad schematic capture** -- translate this document into a real schematic. Use the LCSC parts from the JLCPCB section. Apply Schottky OR-ing for power, 1A polyfuse on Pi Zero 5 V, decoupling caps per IC.
2. **PCB layout** -- **2-layer board**, HASL, ~100 × 100 mm, JLCPCB. Top layer = signals + components. Bottom layer = ground pour with star ground at the regulator + a few crossover traces + power distribution. Place latches/drivers near the DIN 41612 connector to keep BD stub lengths short (<50 mm). Place the BB48R EXT1 header close to the input latches so DBUS 0-7 routing stays under 30 mm. Pi Zero header on the opposite edge from the DIN connector.
3. **First firmware skeleton** -- pico-sdk project with the three PIO state machines (SM_SIGNAL, SM_ADDR, SM_DATA), the Central Bus Drive API, and a stub IOX/IDENT responder. No device emulation yet.
4. **Bench bring-up** -- power up alone (no backplane), verify 3.3 V rail, USB CDC console, GPIO sanity. Then plug into a single-slot test backplane with no real CPU and prove the level shifters and latches work end-to-end.
5. **Backplane design + manufacture** -- 4-slot backplane PCB, PC PSU power, debug access for the logic analyzer. Ordered separately from JLCPCB.
6. **First real bus cycle** -- plug into a real ND-100 CPU on the backplane, prove we can respond to a single IOX read with a known constant. This is the first "alive" milestone.
7. **Terminal device emulation** -- simplest device class. Implements IOX read/write only, no DMA, no IDENT initially.
8. **IDENT/interrupt support** -- add /BINT drive + IDENT response for the terminal device.
9. **Floppy device emulation** -- next-simplest. Adds DMA but small transfer sizes.
10. **DMA throughput tuning** -- benchmark word/sec on the BD path, tune PIO program if needed.
11. **HDLC and SMD device emulation** -- the high-bandwidth devices. Validate at full SMD throughput.
12. **CPU mode firmware** -- prove the same PCB can act as the bus master (ND-100 CPU emulator side).

## The BB48R BOM gap (moved from the README's open issues)

**The BB48R BOM is not in the Olimex repo.** `PICO2-BB48_Rev_A_BOM.csv` is the
   **base BB48**: `U1 W25Q16` (2 MB) assembled, while `U4 W25Q128` (16 MB flash),
   `U5 APS6404L` (8 MB PSRAM) and `R19-R23` (10 k SD pull-ups) are all `NA` — not
   assembled. One schematic covers both variants. So `HARDWARE.md (was CONTROLLER-DESIGN.md)`'s claim that
   the BB48R has *"pull-ups already populated (R19-R23)"* is **unverified** — the only
   BOM we have says otherwise. Check the actual board before relying on it for SD.
