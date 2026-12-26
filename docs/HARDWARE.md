# LOKI hardware — board rev1

The board rev1: the files to order from, every chip and why it was chosen, the GPIO map,
the connectors, the logic-analyser header, mechanics and routing, the module facts, ideas for future
cards (CPU mode, LOKI-CPU, a backplane), and what still has to be measured on real hardware.

## Board documents

Made 2026-12-15 from `hardware/kicad/rev1/LOKI.kicad_pcb` (re-placed and re-routed 2026-12-15; both modules on sockets: Olimex on J2 and J3, ESP32-S3 mini on J4 and J5; planes 1 mm inside
the edges; silkscreen text 1.0 mm) with KiCad 9.0.

> **Regenerated 2026-12-15.** The board was re-placed and re-routed on
> 2026-12-15 for the 2026-11-30 schematic changes: the bus drivers were too weak for the backplane's termination and were replaced (control lines and
> BINT10-13 by N-MOSFETs Q1-Q9, BD0-23 by two 74LVT16245B, U14 by a 74AHCT125 on 5V_BUS), BERROR is now read
> on GPIO39 (LE_INT moved to GPIO3), and LED4/R37/J9 and U6/U13 are gone. The PCB, gerbers, drill files, placement file, BOM
> and interactive BOM are all from that board (DRC 0 violations, 0 warnings, 0 unconnected, schematic parity
> clean). Details: [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "LOKI rev1 - bus drive review".

| Document | What it is |
|---|---|
| [`loki-rev1-ibom.html`](hardware/loki-rev1-ibom.html) | **Interactive HTML BOM**: the board front and back with every part, track and net; click a row to light up its parts, tick off "Sourced" and "Placed". Download it and open it in a browser; GitHub shows only its source. |
| [`hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing) | Gerbers, drill files, placement file and bill of materials for JLCPCB |
| This file, below | Every chip and why it was chosen; the GPIO map; orientation in the crate, edge distances, routing |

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

**github.io:** the documents of the repository are published at
<https://retrocorelabs.github.io/LOKI/> by `.github/workflows/docs.yml` on every push to `main`
(MkDocs, set up in `docs-site/`). The interactive BOM is at
<https://retrocorelabs.github.io/LOKI/docs/hardware/loki-rev1-ibom.html>; its earlier address,
<https://retrocorelabs.github.io/LOKI/loki-rev1-ibom.html>, is forwarded. Every file to download is
listed in [FILES.md](FILES.md).

## Manufacturing files

Folder `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`:

| File | For |
|---|---|
| `LOKI-gerbers.zip` | The upload for the bare board: 4 copper layers, paste, silkscreen and mask for both sides, the outline, and the two drill files (plated, not plated) |
| `gerbers/` | The same files unzipped, plus a drill map of each drill file |
| `positions.csv` | Placement file in JLCPCB's columns (Designator, Mid X, Mid Y, Layer, Rotation), 110 parts, all on the top side |
| `bom-jlcpcb.csv` | Bill of materials in JLCPCB's columns (Comment, Designator, Footprint, LCSC Part #), 31 rows: the parts that have a row in `positions.csv` (J10 is DNP) |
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
| Via drill / diameter | 0.35 / 0.6 mm (862 vias) | 0.15 / 0.25 mm; no surcharge from 0.3 mm drill |
| Via ring | 0.125 mm | 0.05 mm |
| Plated pad ring | 0.275 mm (J1) | 0.15 mm |
| Hole to hole | 0.285 mm (two GND vias) | 0.2 mm |
| Copper to board edge | 0.63 mm (J7 mounting pads), 0.93 mm (a via), 1.0 mm (inner planes, all four sides) | 0.2 mm |
| Silkscreen text height / line | 1.0 / 0.15 mm | 1.0 / 0.15 mm |

  Holes: 862 of 0.35 mm, 214 of 1.0 mm, 2 of 2.85 mm (not plated). Limits re-read 2026-12-15 from
  `jlcpcb.com/capabilities` (4 layers, 1 oz): unchanged.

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
3. **Rotation and position checked against JLCPCB's own part models (2026-12-26).** The first
   `positions.csv` was KiCad's placement with JLCPCB's column names, and JLCPCB's preview showed most
   chips and connectors turned or off their pads. It was regenerated from the board with the corrections
   found by TDV2USB's
   [`jlcpcb_placement_check.py`](https://github.com/RetroCoreLabs/TDV2USB/blob/master/hardware/kicad/tools/jlcpcb_placement_check.py)
   (how it works: TDV2USB `docs/JLCPCB-PLACEMENT.md`), which lays JLCPCB's footprint for each LCSC number
   on the board's pads and matches every pin by number. The check now exits 0: all 110 parts on their
   pads, pin 1 on pin 1.

   | Parts | LCSC | JLCPCB footprint | Correction to KiCad's row |
   |---|---|---|---|
   | U1-U3, U7-U9, U16 74LVC574A | C2677739 | SOIC-20 | +270 |
   | U4, U5 74LVT16245B | C458772 | TSSOP-48 | +270 |
   | U10-U12 74LVC14A, U14 74AHCT125 | C6065, C155176 | SOIC-14 | +270 |
   | U17, U18 USBLC6-2SC6 | C7519 | SOT-23-6 | +270 |
   | U19 74LVC1G86 | C52350 | SC-70-5 | +180 |
   | Q1-Q9 DMG1012T | C20512 | SOT-523 | +180 |
   | J1 C connector | C53054908 | DIN 41612 3x32 | +180, placed by its pad centre |
   | J2, J3 Olimex sockets 1x27 | C56435451 | 1x27 female header | +270 |
   | J4, J5 S3 Mini sockets 2x8 | C30734 | 2x8 female header | +270 |
   | J8 logic analyser header 2x10 | C109406 | IDC 2x10 | +270, placed by its pad centre |
   | J6 UART MX1.25 | C7430470 | MX1.25-4P | Mid X 104.55 (0.55 mm from KiCad's pad centre) |

   - **J6:** the board has the Molex 53261 land pattern, the part is the Megastar ZX-MX1.25-4PWT (see
     item 4). At X 104.55 the four signal pins land exactly; the two retention tabs sit 0.4 mm toward
     the back, inside LOKI's larger tab pads. ODIN rev1 has the Megastar pattern itself; LOKI rev2
     should take it over.
   - **LED1-LED3** (C2297, C2296): the check reports JLCPCB's pin 1 on the board's pin 2. JLCPCB's
     `LED0805-R-RD` footprint numbers its pads the other way round (its pad 2 is the cathode); the
     cathode lands on the board's pad 1, GND. Correct as it is; check the cathode mark in the preview.
   - The file before the check is kept nowhere in the repository on purpose: do not use an older
     `positions.csv` from a fork or a download made before 2026-12-26.
   - Still look at every chip's pin 1 mark in JLCPCB's preview before paying.
4. **Stock**, read from JLCPCB's parts list on 2026-11-28 for the 27 lines of that day; the parts added
   since (74LVT16245B, DMG1012T, 74AHCT125, 74LVC1G86, 100 k, 100 pF) were checked when chosen. Not
   re-read when the 31-line `bom-jlcpcb.csv` of 2026-12-15 was made. Stock moves; the order page has the last word. The parts that were short were swapped
   the same day:

   | Part | Was | Now | JLCPCB stock |
   |---|---|---|---|
   | U12 74LVC07A (since 2026-11-30 U12 is a 74LVC14A, chips §6; this row is history) | Nexperia 74LVC07AD,118 (C6049) | TI SN74LVC07ADR (**C7659**) | 2748 |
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
  [`docs/BUS-INTERFACE-HW.md`](BUS-INTERFACE-HW.md). This document summarises them.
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
| U19 | Latch clock gate: BAPR_IN XOR CAP_STROBE | TI SN74LVC1G86DCKR | C52350 | SC-70-5 (SOT-353) | +3V3 |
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
| Output | VOH ≥ 2.62 V, VOL ≤ 0.5 V at the selected drive (2/4/8/12 mA; default 4 mA) | loads are CMOS inputs plus the 4.7 k and 10 k pull resistors on the enable and strobe lines (at most 0.7 mA; values in "GPIO map (rev1)") |
| Total GPIO current | 100 mA sourced and 100 mA sunk, all pins together | far under; the heartbeat LED is the module's own (GPIO25) |
| Internal pull-up / pull-down | 32–86 kΩ / 36–113 kΩ | too weak to hold power-up states on their own: LOKI holds every enable with an external 4.7 k or 10 k resistor ("GPIO map (rev1)") |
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

**Does:** drives BD0–23 from the output latches, enabled by BD_OE_BUS_n (R3, 4.7 k pull-up = off at
power-up). **B side = latches (OBUF), A side = bus (BD), DIR tied to GND (B→A)** since 2026-12-15: the
two ports are identical in this part (same 64 mA drive, 5 V tolerance, IOFF, Nexperia datasheet), and
this way round the bit order on the board runs straight from U7–U9 through U4/U5 to J1 with no
crossing (A side wired to the latches reversed it twice). U5's unused second half: 2OE high, 2DIR GND.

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
| VIH / VIL | ≥ 2.0 V / ≤ 0.8 V | B side is fed by the 74LVC574A latches (3.3 V) |
| Output low | VOL ≤ 0.5 V at 32 mA (typ. 0.3 V), ≤ 0.55 V at 64 mA (typ. 0.4 V), VCC 3.0 V | a BD line needs 38 mA at 0.5 V: worst case ≈ 0.51 V, typical ≈ 0.32 V, inside ND's 0–0.5 V |
| Output current, recommended | IOL 32 mA continuous; 64 mA at ≤ 50 % duty and ≥ 1 kHz; IOH −32 mA (VOH ≥ 2.0 V) | 38 mA only while LOKI drives its own cycle: well under 50 % duty |
| Output current, abs. max. | 128 mA low, −64 mA high per pin | 38 mA per line |
| Ground pins | 8 GND, 4 VCC for 16 outputs | U4 with all 16 lines low: 16 × 38 mA = 608 mA, ≈ 76 mA per GND pin |
| Power | Ptot 500 mW (TSSOP-48) | U4 with all 16 lines low: 16 × 38 mA × 0.51 V ≈ 0.31 W, only for the length of a cycle |
| Power-off leakage | IOFF ±100 µA (VCC = 0, pins 0–4.5 V) | with LOKI off, at most 0.1 mA per BD line against ND's 0.8 mA per slot |
| Power-up | outputs 3-state while VCC ramps | plus /OE pulled up (R3, 4.7 k): no glitch onto BD at power-up |
| Bus hold | none on the 74LVT16245B (the LVTH version has it: 75 µA hold, 500 µA overdrive) | the receive side does not load BD |
| Propagation delay | 1.0–3.3 ns either direction, /OE→output (enable) ≤ 4.5 ns at 3.0–3.6 V | negligible next to the ~40 ns BD set-up ND's CPU needs |

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVTH16245B (C549074) | Drop-in | Bus hold adds up to 500 µA per line; works, uses most of the 0.8 mA load budget |
| TI SN74LVTH16245A (C44028) | Drop-in | Same family, bus hold, small stock |
| 3 × 74LVT245 (SOIC-20) | Redesign | One GND pin per 8 lines: over onsemi's 128 mA rating (TI gives no figure) |
| 74LVC245A / 74LVC16245 | – | 24 mA at 0.55 V: too weak (this was rev1's original part) |
| 74ABT16245 on 5 V | Redesign | Same 64 mA class; needs a 5 V domain and its /OE must be held off while 3.3 V is still rising |
| 74F244 / 74S240 on 5 V (ND's own choice) | Redesign | 64 mA; 5 V domain, TTL input currents from 3.3 V logic |


**Compared with ND's own SCSI/floppy controller (3207)**

The 3207 meets BD0–23 with two sets of 74S240 and a set of 74S374 (3207 readings; SCSI half 5A/6A/7A
drive, floppy half 3A/6C/7C). LOKI does the same jobs with fewer chips:

| Job | 3207 | LOKI |
|---|---|---|
| BD in | 74S240, always on, inverting, then a 74S374 latch on its outputs | U1–U3 74LVC574A straight off BD, clocked by `LATCH_CLK` (BAPR, or the CAPTURE strobe) |
| BD out | a second set of 74S240, three-state, inverting | U4, U5 74LVT16245B, direction fixed toward the bus, on only in LOKI's own cycles |
| Load on each BD line | one 74S240 input | one 74LVC574A input (≤ 5 µA) plus U4/U5's switched-off output |
| Inversion (BD is active low) | in the 74S240s | in firmware (`~` on the word read or written) |

- **Why the 3207 needs a buffer before its latch and LOKI does not:** a 74S374 input is a real TTL
  load, so ND buffered BD to one input per line and inverted it to positive logic at the same time.
  The 74LVC574A inputs accept 5 V and draw almost nothing, so each BD line still sees one light input.
  The '374 and the '574 are the same function (eight rising-edge D flip-flops, three-state outputs);
  the '574 has inputs and outputs on opposite sides, which routes better.
- **Input hysteresis:** the '240 family has a little on its inputs; the 74LVC574A has none. On BD this
  matters little, because LOKI samples a BD line only at a clock edge, while the sender holds it
  steady. The strobes and control lines, where ND recommends hysteresis (ND-06.016.01 App. F), reach
  LOKI through the 74LVC14A Schmitt inputs (§5).
- **Drive strength:** both drivers are 64 mA parts. That size is set by the backplane termination,
  not by the receivers: ND's termination sheet (30 June 1988, `NDInsight/SINTRAN/Devices/BusSignals/
  ND-100-BUS-TERMINATION.md`) gives BD0–23 220 Ω / 330 Ω at each end of the backplane, so a BD line
  rests at 3.0 V and a driver must sink about 38 mA to hold it at 0.5 V. The CPU board's 74AS648 sits
  directly on BD with no resistor of its own; the termination is on the backplane. This is from the
  sheet and photos of the 322650 backwiring's resistor packs, not measured on our crate: a BD pin at
  about 3.0 V with the bus idle confirms it. If a backplane had no BD termination, the 74LVT16245B
  would still work.
- **Where LOKI differs on purpose:** a 74S240 runs on 5 V, has no protection when the card is
  unpowered (its outputs can load the live bus through the supply), and carries 8 × 38 mA through one
  ground pin. Bipolar parts of that time gave no ground-pin rating; the 3.3 V octal 74LVT245 does
  (onsemi: 128 mA), hence the 16-bit part with 8 ground pins. The 74LVT16245B stays off and leaks
  ≤ 0.1 mA per line with LOKI unpowered.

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

### 11. Latch clock gate — TI SN74LVC1G86 (U19)

**Does:** makes the clock of the input latches U1–U3: `LATCH_CLK` = `BAPR_IN` XOR `CAP_STROBE`.
With `CAP_STROBE` low (R46 pull-down) it is plain `BAPR_IN`, so the address is captured in hardware
on the BAPR falling edge. Firmware pulses `CAP_STROBE` (U16 bit 5) in the data phase to re-clock the
same latches with the data word. Background and firmware rules:
[`docs/BUS-INTERFACE-HW.md`](BUS-INTERFACE-HW.md).

**Why this part**
- U1–U3 were clocked by BAPR only, so the data word could never be read. One gate fixes that without
  a second set of latches and without a GPIO.
- XOR, not OR, as a margin: a pulse on one XOR input always gives one rising edge at the output,
  whether BAPR is asserted or released. BAPR is never active in the data phase, so an OR would also
  work; the XOR costs nothing more and does not depend on that.
- A single gate in a 5-pin package, fast enough to sit in the one time-critical path on the board.

Datasheet numbers (TI SN74LVC1G86, SCES222R, the part fitted since 2026-12-15) and what they mean
on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 1.65–5.5 V | +3V3 |
| Input voltage | −0.5 to 6.5 V abs. max., 5.5 V tolerant | both inputs are 3.3 V signals (U10 output, U16 output) |
| Power-off leakage Ioff | ±10 µA | – |
| Output | ±24 mA drive, ±50 mA abs. max. | three latch clock inputs |
| Supply current | ≤ 10 µA | – |
| Propagation delay at 3.3 V | 1.3–5 ns at 50 pF (0.6–4 ns at 15 pF) | Address path: U10 ≤ 6.4 ns + U19 ≤ 5 ns + 2 ns latch hold = 13.4 ns after BAPR falls; the CPU holds the address about 25 ns |
| Pinout (5-pin) | 1 A, 2 B, 3 GND, 4 Y, 5 VCC | A and B are interchangeable for an XOR |

Changed 2026-12-15 from Nexperia 74LVC1G86GW,125 (C12513): web search reported only 15 left at LCSC
(it showed 3 313 on 2026-11-30). TI SN74LVC1G86DCKR (C52350, extended part): 2 953 reported on
JLCPCB's part page and 43 850 at LCSC on 2026-12-15, as reported by web search; confirm on the order
page. Same SC-70-5 footprint and pinout, so the board does not change; the timing above was already
taken from the TI sheet.

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVC1G86GW,125 (C12513) | Drop-in (same SC-70-5 footprint) | The first choice; stock ran low (15 reported 2026-12-15) |
| TI SN74LVC1G86DBVR (C402161, SOT-23-5) | Redesign (footprint) | Bigger, easier by hand; no stock figure shown |
| 74LVC1G32 (OR) | Drop-in | Also works, because BAPR is always released before the data phase; no margin if it ever were not |
| 3 × 74LVC16374 + 74LVC138 + clock mux | Redesign | Address and data in separate registers, data captured on the strobe edge in hardware; about four more packages. See the "not built" section of BUS-INTERFACE-HW.md |

---

### Not chips, but chosen for the same reasons

- **F1** 2 A PTC (JDT ASMD1812-200-30V) on the bus 5 V, **F2** 500 mA PTC on the J6 5 V output.
- **J1** HCTL HC-CZ254-3-32-W-12.89-G0-M DIN 41612 type C; **J2–J5** module sockets; **J6–J8** — see
  "Board documents" above and the connector notes in `hardware/kicad/rev1/vector-rev1/`.


## GPIO map (rev1) — the complete pin allocation

Read from the rev1 schematic: a netlist exported with `kicad-cli sch export netlist` from
`hardware/kicad/rev1/LOKI.kicad_sch`, module pins J2 (EXT1, pins 1–27) and J3 (EXT2, pins 28–54).
The firmware names are in `src/hal/rp2350-card/nd_bus_pins.h`; if this table and that header ever
disagree, check the schematic and fix the one that is wrong.

| GPIO | Net | Goes to | Pull on LOKI | Notes |
|---|---|---|---|---|
| 0 | `INT_BB48R` | S3 mini IO7 (J4 B5) | R21 4.7 k down | RP2350 → S3 "I have data" |
| 1 | `INT_FROM_ESP` | S3 mini, through R32 470 Ω | R22 4.7 k down | S3 → RP2350 |
| 2 | `ESP_RESET_n` | S3 mini EN, through R30 1 k | – (Olimex 2.2 k up) | resets the companion |
| 3 | `LE_INT` | U16 clock | – (Olimex 2.2 k up; R10 removed 2026-12-15) | strobes the BINT10–13 mask and the CAPTURE bit into U16 |
| 4–7 | `SPI_MISO`, `SPI_CSn`, `SPI_SCK`, `SPI_MOSI` | S3 mini (MISO through R31 470 Ω) | – | SPI0 to the companion |
| 8–11 | – | module: PSRAM CS, SD CS/CLK/CMD | – | not connected on LOKI |
| 12–19 | `DBUS0`–`DBUS7` | U1–U3 Q, U7–U9 D, U16 D | – | the shared 8-bit latch bus |
| 20–23 | `BAPR_IN`, `BIOXE_IN`, `BDAP_IN`, `BDRY_IN` | U10 outputs (`BAPR_IN` also to U19) | – | the four trigger inputs, next to DBUS for one `IN PINS, 12` |
| 24, 25 | – | module: SD DAT0, user LED | – | not connected on LOKI |
| 26–28 | `OE_IN_0_n`..`OE_IN_2_n` | U1–U3 /OE | R7–R9 4.7 k up | 0 = that input latch drives DBUS |
| 29–31 | `LE_OUT_0`..`LE_OUT_2` | U7–U9 clock | R4–R6 4.7 k down | rising edge loads the output latch |
| 32 | `BD_OE_BUS_n` | U4, U5 /OE | R3 4.7 k up | 0 = BD drivers on |
| 33 | `BMEM_IN` | U10 | – | |
| 34 | `BINACK_IN` | U10 | – | |
| 35 | `BMCL_IN` | U11 | – | |
| 36 | `BINPUT_IN` | U11 | – | |
| 37 | `INGRANT_IN` | U11 | – | |
| 38 | `INIDENT_IN` | U11 | – | |
| 39 | `BERROR_IN` | U11 | – | bus BERROR (J1 B21), active high |
| 40 | `OE_INT_n` | U16 /OE | R11 10 k up | 1 = all BINT released |
| 41–45 | `BAPR_OUT_n`, `BDRY_OUT_n`, `BINPUT_OUT_n`, `BDAP_OUT_n`, `BREQ_OUT_n` | U12 → Q1–Q5 | R12–R16 10 k up | GPIO low = line asserted |
| 46 | `OE_DAISY_GRANT_n` | U14 | R2 4.7 k down | 0 = GRANT passes |
| 47 | `OE_DAISY_IDENT_n` | U14 | R1 4.7 k down | 0 = IDENT passes |

The resistor values are the schematic's. Every pull-down on an RP2350 pin is 4.7 kΩ because of
erratum RP2350-E9 (see [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "IDENT: no CPLD, BD drive,
RP2350-E9"). On GPIO2 and GPIO3 the Olimex module has its own 2.2 kΩ pull-ups (I²C). A pull-down
could not hold `LE_INT` low against it, so R10 was removed on 2026-12-15 and `LE_INT` rests high;
`OE_INT_n` keeps U16's outputs off through a reset. Details in
[BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "Pin swap: LE_INT and BERROR".

## Signal polarity

- **On the bus**, every control line is active low: idle high, pulled low to assert. Idle high is
  about **3.0 V on BD0–23 and 3.4 V on the control lines**, not 5 V: the backplane terminates every
  line at both ends with a 220/330 Ω or 180/390 Ω divider (ND "ND-100-BUS termination", 30 June 1988,
  typed out in NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`).
- **Inputs:** U10/U11 are inverters, so every `_IN` GPIO is **active high** (1 = asserted). The
  inversion is also what gives the input latches a rising clock edge when BAPR falls.
- **Control outputs (GPIO41–45):** GPIO → U12 inverter → MOSFET gate. GPIO **low** = MOSFET on =
  line asserted. The 10 k pull-ups hold the GPIOs high during reset, so nothing is asserted.
- **Interrupts (U16 → Q6–Q9):** mask bit n = 1 → U16 Qn high → MOSFET on → BINT(10+n) asserted.
  `OE_INT_n` high (R11) keeps U16's outputs off, and R17–R20 (10 k) hold the gates low.
- **Enables** with the `_n` suffix (`OE_IN_*_n`, `BD_OE_BUS_n`, `OE_INT_n`, `OE_DAISY_*_n`) are
  active low.

Timing diagrams in these documents show the **bus side** (active low), as the ND manuals do.

## Design changes since the original controller design

The original design was a single document (`docs/design/CONTROLLER-DESIGN.md`, deleted in commit
`e11eda8`; read it with `git show e11eda8^:docs/design/CONTROLLER-DESIGN.md`). These are the
changes made to the board since then, newest first. The GPIO map above is the result.

| When | Change | Why | Where |
|---|---|---|---|
| 2026-12-01 | `LE_INT` moved to GPIO3, `BERROR_IN` to GPIO39 | a PIO block reaches GPIO0–31 or GPIO16–47 only; with `LE_INT` on GPIO3 one block does address read, U16 strobe and data read | [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "Pin swap" |
| 2026-11-30 | Control lines and BINT10–13 driven by DMG1012T MOSFETs (Q1–Q9, gates from U12 and U16); BD0–23 by two 74LVT16245B; U14 a 74AHCT125 on 5V_BUS; U6, U13, LED4, R37 and J9 removed | the 74LVC07/06/245 drivers of the first schematic (24 mA) cannot hold a line low against the backplane termination (about 49 mA control, 38 mA BD) | [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "LOKI rev1 - bus drive review" |
| by 2026-12-01 | U19 (74LVC1G86) clocks the input latches with `BAPR_IN` XOR `CAP_STROBE` | the latches could only capture the address, never the data word | chips §11 |
| 2026-11-28 | GPIO40 = `OE_INT_n`, the /OE of the interrupt latch U16, with R11 pull-up | a 74LVC574 powers up with random contents; with its outputs off until firmware has cleared the mask, no interrupt is asserted at power-up | GPIO map |
| 2026-11-28 | Both modules socketed (Olimex on J2/J3, S3 mini on J4/J5); companion is the LOLIN S3 mini, not a Raspberry Pi Zero | JLCPCB fits everything else | chips §1–2 |
| 2026-07-28 (commit `1894caa`) | BINT10–13 are latched: firmware writes a 4-bit mask on DBUS and pulses `LE_INT` into a fourth 74LVC574 (U16) | frees the four GPIOs that drove BINT10–13 directly | [PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md) §2a, [BUS-SCENARIOS.md](BUS-SCENARIOS.md) §6 |
| from 2026-07-17 | Every pull-down on an RP2350 pin is 4.7 kΩ, not 10 kΩ | erratum RP2350-E9 on the A2 chip measured on the bench board | [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md) |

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
> *can* be used on the bench. See `HARDWARE.md`.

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
signal-integrity notes and JLC/hand-solder options: `HARDWARE.md`.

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

> **2026-12-15: the board was re-placed and routed again for the new bus drivers** (2× TSSOP-48
> 74LVT16245B, 9 SOT-523 MOSFETs, U19, U6/U13/LED4/R37/J9 gone). What changed against the description
> below:
> - **Data path in columns:** U7–U9 output latches (x 137) → U4/U5 drivers (x 153) → U1–U3 input latches
>   (x 170) → J8 → J1. U8 and U9 swapped places (U8 = OBUF1 feeds U4's lower half), U2 and U3 swapped
>   (U2 = BD8–15 sits in the middle), so every bus runs in order with no crossing.
> - **BD0–15 are laid by hand:** front copper from U4 to the input latch, one via beside each D pin,
>   back copper under the latch body, two lines through each gap of J8, then into J1 (even bits to the
>   C pin, odd bits through the C/B gap below their row to the A pin). OBUF0–23 and BD16–23's fan-out
>   are also by hand; everything else by the grid search with rip-up.
> - **Q1–Q9 / R38–R42 / R17–R20** sit below J8's shroud (y 92–103); their designators are replaced by the
>   labels "Q1-5 R38-42", "Q6-9 R17-20" and "R25" at the board's rear edge.
> - **Decoupling:** each 74LVC574A has its own 100 nF, but C10 (U1) sits below U1 and C11 (U3) beside U5;
>   both reach their chip through the planes (about 14 and 19 mm away). U2, U4, U5, U7–U9, U19 have theirs
>   next to the chip.
> - **Edges:** no part pad in the 5 mm strips (U1's courtyard reaches 0.27 mm into the top strip, its body
>   does not). Nearest copper 2.8 mm from the top edge (a via), track centres ≥ 2.9 mm from the bottom.
>   **Behind J1** the 5 V trunk is still the only back-copper run beyond x 196.7, but signal tracks now
>   use the front copper behind the A column up to x 197.7 (2.3 mm from the rear edge): needed to reach
>   the A-column control pins.
> - **Numbers:** 9.8 m of track, 862 vias (the old board: 8.0 m, 502). KiCad DRC with schematic parity:
>   0 errors, 0 warnings, 0 unconnected, 0 parity differences, both planes filled.
> - The manufacturing files in the repo (Gerber, drill, BOM, CPL, iBOM) were generated again from this
>   board on 2026-12-15; the CPL was checked against JLCPCB's footprints and corrected on 2026-12-26
>   ("Before ordering", item 3).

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
- **BD0–23** (J1 → J8 → the 74LVC245 drivers of the routed board → input latches) and **OBUF** (output latches → those drivers) run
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

## LOKI CPU mode — feasibility with one RP2350-PICO2-BB48R

*(Was `hardware/kicad/rev1/vector-rev1/CPU-MODE-ANALYSIS.md`.)*

Status: analysis / proposal (not yet in the schematic). Source of bus facts:
[ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) in NDInsight (ND-120 3202D CPU card traces). Current LOKI wiring taken
from the rev1 netlist (`hardware/kicad/rev1/vector-rev1/LOKI.net`).

> **Written before the 2026-11-30 drive review and the 2026-12-01 pin swap; not updated since.**
> Read it with these changes in mind: GPIO3 is now `LE_INT`; J5 is now a socket for the S3 mini;
> U17, U18 and U19 are now the two ESD arrays and the latch clock gate; and a 74LVC07 cannot hold a
> line low against the backplane termination (about 49 mA needed, chips §7), so the open-drain
> drivers proposed here would be MOSFETs as on rev1. On rev1 itself the control lines go
> GPIO → U12 ('14) → MOSFET.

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
| BAPR | A20 | drive + read back | GPIO41 → '14 + MOSFET, GPIO20 ← '14 | none |
| BDAP | C18 | drive (mem write) + read | GPIO44 → '14 + MOSFET, GPIO22 ← '14 | none |
| BDRY | A19 | read (and drive as memory) | GPIO42 → '14 + MOSFET, GPIO23 ← '14 | none |
| BINPUT | A18 | read (and drive) | GPIO43 → '14 + MOSFET, GPIO36 ← '14 | none |
| **BIOXE** | C19 | **drive** | input only (GPIO21) | **driver** |
| **BINACK** | B19 | **drive** | input only (GPIO34) | **driver** |
| **BMEM** | C20 | **drive** | input only (GPIO33) | **driver** |
| **BMCL** | B20 | **drive** (reset) | input only (GPIO35) | **driver** |
| **BREF** | A12 | drive (only if ND DRAM cards fitted) | not connected | **driver** |
| **RUN** | B14 | drive (status, optional) | not connected | driver (optional) |
| **OUTIDENT** | C22 | **originate** IDENT chain | U14 pass-through only | **generator** |
| **OUTGRANT** | C23 | **originate** GRANT chain | U14 pass-through only | **generator** |
| **BREQ** | C12 | **read** | output only (GPIO45 → '14 + MOSFET) | **input** |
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
| **U19** | open-drain drivers (proposed as a 74LVC07, C6049: too weak, see the note above) | 6 open-drain bus drivers fed from U17 |
| (U14) | existing 74LVC125, 2 spare gates | OUTIDENT / OUTGRANT generators |

#### U17 control latch → bus

| Bit | Net | Driver | Bus |
|---|---|---|---|
| Q0 | CTL_BIOXE_n | U19 | /BIOXE (C19) |
| Q1 | CTL_BINACK_n | U19 | /BINACK (B19) |
| Q2 | CTL_BMEM_n | U19 | /BMEM (C20) |
| Q3 | CTL_BREF_n | U19 | /BREF (A12) |
| Q4 | CTL_BMCL_n | U19 | /BMCL (B20) |
| Q5 | CTL_RUN_n | U19 | /RUN (B14) |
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
| Open-collector outputs | BAPR, BINPUT, BDAP, BMEM, BREF, BMCL, RUN, BMINH, PANREQ | open drain ('07 / '06 / '38 style on ND's cards; MOSFETs on LOKI, chips §7) |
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
[ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) in NDInsight (ND-120 3202D CPU traces); LOKI facts from the rev1 netlist.
Companion to `HARDWARE.md` (which compared dual-mode LOKI vs. separate card).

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
| BD0–23 | A/C 3–10, B 3–10 | drive addr+data / read data | 74AS648 3-state / 74ALS534 | 3× 74LVC574 out-latch + 74LVT16245B (as rev1; a 74LVC245 is too weak) / 3× 74LVC574 in-latch | muxed (DBUS) |
| BAPR | A20 | drive + read back | 7407 OC | open drain (MOSFET; a 74LVC07 is too weak) | fast direct |
| BDAP | C18 | drive + read back | 7438 OC | open drain (MOSFET; a 74LVC07 is too weak) | fast direct |
| BMEM | C20 | drive | 7438 OC | open drain (MOSFET; a 74LVC07 is too weak) | fast direct |
| BINPUT | A18 | drive + read back | 7407 OC | open drain (MOSFET; a 74LVC07 is too weak) | fast direct |
| BIOXE | C19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BINACK | B19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BDRY | A19 | read; drive only when the card answers as memory | 74F241 3-state / '244 in | 74LVC125 (enable only in own phase) + '14 in | fast direct |
| OUTIDENT | C22 | originate IDENT chain | 74F241 3-state | 74LVC125 | fast direct |
| OUTGRANT | C23 | originate GRANT chain | 74F00 push-pull | 74LVC125 (always enabled) | fast direct |
| BREQ | C12 | read (arbiter) | 74F244 + pull-up | 74LVC14 + 4.7 k pull-up | fast direct |
| BREF | A12 | drive | 7407 OC | open drain (MOSFET; a 74LVC07 is too weak) | control latch |
| BMCL | B20 | drive + read back | 7406 OC | open drain (MOSFET; a 74LVC07 is too weak) | control latch / status |
| RUN | B14 | drive | 7407 OC | open drain (MOSFET; a 74LVC07 is too weak) | control latch |
| BMINH | B23 | drive (power sequencing) | 7407 OC | open drain (MOSFET; a 74LVC07 is too weak) | control latch |
| BERROR | B21 | drive (reserved) | 74F241 | 74LVC125 | control latch |
| PANREQ | A17 | drive + read | 7438 OC / '244 | open drain (MOSFET) + status | control latch / status |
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
 │  FPGA /  │ strobes │ 74LVC1T45/ │ strobes   ├─ ctrl 574 → OD  / '125 ─────┤──► BREF BMCL RUN BMINH BERROR
 │  RP2350  │────────►│ 2T45 / 4T  │──────────►├─ status 245 ◄─ '14 ◄────────┤◄── BINT, panel, BPERR (+pull-ups)
 │          │ fast IO │            │ fast IO   ├─ OD  / '125 / '14 ──────────┤◄─► BAPR BDAP BMEM BINPUT BIOXE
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
| BD path: 74LVC574 ×6, 74LVT16245B ×2 (first written as 74LVC245 ×3) | 8 |
| Control: open-drain MOSFETs (one per driven line; first written as 74LVC07 ×2), 74LVC125 ×2 (or '244 ×1 + '125 ×1), 74LVC14 ×1, control 574 ×1, status 245 ×2 | 8 |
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
no crossover cable. See `HARDWARE.md` for the shared rule set.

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

## The Olimex RP2350-PICO2-BB48R module

The chip ratings and the reasons for the module are in chips §1. This section keeps the module
facts the pin map and the firmware depend on. The Olimex documents are in `docs/olimex/`.

### Pin reservation analysis

From the Olimex BB48R user manual (September 2025). Six GPIOs are used on the module itself:

| GPIO | Function on the module |
|---|---|
| 8 | PSRAM chip select (`QMI_CS1n`), 8 MB QSPI PSRAM |
| 9 | microSD CS (`SPI1_CSn`) |
| 10 | microSD CLK (`SPI1_SCK`) |
| 11 | microSD CMD / MOSI (`SPI1_TX`) |
| 24 | microSD DAT0 / MISO (`SPI1_RX`) |
| 25 | user LED |

USB, RESET (RUN), BOOTSEL and the QSPI flash use dedicated pins, not GPIOs. That leaves 42 GPIOs,
and LOKI uses all 42. GPIO0–7 also reach the module's pUEXT and Qwiic connectors; GPIO2 and GPIO3
carry the module's 2.2 kΩ I²C pull-ups to 3.3 V, always fitted.

### Critical finding: no 24-bit contiguous block

The reserved pins split the low bank: GPIO0–7 free, 8–11 reserved, 12–23 free, 24–25 reserved,
26–31 free, and GPIO32–47 is the high bank. No block of 24 pins in one bank is free, so BD0–23
cannot be read or written in one GPIO operation. That is why the card moves the 24-bit word through
the 8-bit DBUS (GPIO12–19) and six latches, in three steps; and why the four trigger inputs sit on
GPIO20–23, so one PIO `IN PINS, 12` reads a DBUS byte and the triggers together.

### The microSD slot is SPI only

4-bit SDIO is not possible on the BB48R. Checked three ways on 29 July 2026 (firmware pin map,
schematic net trace, Olimex pinout `docs/olimex/RP2350-PICO2-BB48-pinout.png`): the socket
(`MICRO_SD1` in `docs/olimex/PICO2-BB48_Rev_A.kicad_sch`) brings out only CLK, CMD, DAT0 and CS.
Socket pin 2 (CD/DAT3/CS) is the SPI chip select (GPIO9); DAT1 (pin 8) and DAT2 (pin 1) end at the
10 k pull-ups R22/R23 and reach no GPIO. The schematic's "Option for 1-bit MMC Data" note is still
one data line. The RP2350 has no SDIO block, so 4-bit would need a PIO driver competing with the
bus engine. The 4-bit SD reader mentioned elsewhere is the Tang FPGA's `sd_file_reader`, not the
Pico's.

### Powering the module

The Olimex manual warns: *"If you want to use VDD_SYS as input to feed power from external 5V to
this line, make sure board is not connected to USB!"* So bus 5 V must not be tied straight to the
module. On LOKI, D1 (chips §10) feeds 5V_LOCAL into the module's VSYS pin (J3 pin 29), and USB power
cannot flow back into the backplane. The module's own regulator makes the +3V3 that all LOKI logic
runs from (J2 pin 1).

### The BB48R BOM gap

The BB48R BOM is not in the Olimex repository. `PICO2-BB48_Rev_A_BOM.csv` is the **base BB48**:
`U1 W25Q16` (2 MB) fitted, while `U4 W25Q128` (16 MB flash), `U5 APS6404L` (8 MB PSRAM) and
`R19`–`R23` (10 k SD pull-ups) are all `NA`, not fitted. One schematic covers both variants. So the
original design's claim that the BB48R has *"pull-ups already populated (R19-R23)"* is
**unverified**: the only BOM we have says otherwise. Check the actual board before relying on it
for SD.

## Backplane (a separate future board)

The Backplane is a separate PCB that holds multiple controller cards plus a CPU card (real ND-100 CPU or our CPU-mode controller). It provides bus routing, power distribution, and physical card mounting.

> **No version numbering**: This is the **Backplane**, not "Backplane V1" or similar. There is one backplane design.

### Reference Design

The retrobrewcomputers ECB Backplane-4 is a good reference for layout principles:
- https://www.retrobrewcomputers.org/doku.php?id=boards:ecb:backplane-4:start

Key takeaways:
- Multiple slot positions on a single PCB
- Star-grounded power distribution
- Clear silkscreen labeling per slot
- Power LED + power switch
- Standard PC PSU connector for power

### Backplane Specifications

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

### Power Connector

**Molex 15-24-4745** (Farnell order code **1391827**) is the standard PC PSU 4-pin Molex connector used for floppy/HDD power. This makes it trivial to power the backplane from any standard PC PSU.

| Pin | Wire Color | Function |
|-----|-----------|----------|
| 1 | Yellow | +12V |
| 2 | Black | GND |
| 3 | Black | GND |
| 4 | Red | +5V |

This connector mates with the standard PC floppy/HDD power cable, eliminating the need for a custom PSU.

### Backplane Block Diagram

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

### Signal Routing Categories

The 96 pins on the C connector fall into **four** routing categories on the backplane. Mixing them up will silently break the bus, so this is the most important section in the backplane design.

| Category | How it is routed | Signals |
|----------|------------------|---------|
| **A. Shared bus** (parallel) | Single net per signal, bussed across **all** slot positions | BD 0-23, BAPR, BMEM, BIOXE, BINPUT, BINACK, BDAP, BDRY, BMCL, BREF, BREQ, BPERR, BINT 10-13, +5 V, +12 V, GND |
| **B. Daisy chain** (slot-to-slot) | OUTPUT of slot N → INPUT of slot N+1. **No shared net.** Last slot's output is unconnected. | INGRANT/OUTGRANT, INIDENT/OUTIDENT, INCONTR/OUTCONTR |
| **C. Slot-unique hard-wired** | Per-slot fixed wiring to GND or +3.3 V/+5 V. Different on every slot. | PA 0, PA 1, PA 2, PA 3 (Position Address) |
| **D. CPU-crate-only** (optional) | Bussed across slots **only if** you have a control panel; otherwise pulled to safe levels | LOAD, RESTART, RUN, CONTINUE, STOP |

Each category gets its own subsection below.

### Category A -- Shared Bus Signals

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

### Category B -- Daisy-Chain Signals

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

### Category C -- Slot-Unique Hard-Wired Pins (PA 0-3)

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

### Category D -- CPU-Crate-Only Signals (LOAD/RESTART/RUN/CONTINUE/STOP)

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

### Slot Layout (visual)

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

### Slot Position Coding (PA 0-3)

Per the bus spec, each slot has **Position Address (PA) 0-3** signals that are hard-wired on the backplane. The card reads these to know its physical slot number.

| Slot | PA0 | PA1 | PA2 | PA3 | Binary | Decimal |
|------|-----|-----|-----|-----|--------|---------|
| 1 | 0 | 0 | 0 | 0 | 0000 | 0 |
| 2 | 1 | 0 | 0 | 0 | 0001 | 1 |
| 3 | 0 | 1 | 0 | 0 | 0010 | 2 |
| 4 | 1 | 1 | 0 | 0 | 0011 | 3 |
| ... | ... | ... | ... | ... | ... | ... |

The PA pins are simple GND or pull-up jumpers per slot, encoded according to the slot position.

### Backplane Power Distribution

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

### Power Switch and LED

| Component | Notes |
|-----------|-------|
| Power switch | SPST toggle, rated 5A @ 12V minimum, panel mount |
| Power LED | Green 0805 SMD, 1K resistor to +5V (LED on when bus powered) |
| Optional: per-rail LEDs | Separate LEDs for +5V and +12V rails to verify both present |
| Optional: polyfuse | 3A polyfuse on +5V rail to protect against short circuits |

### Backplane Components List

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

### PCB Notes

- **Power distribution**: Star-grounded, with the Molex connector as the central point
- **Signal routing**: Bus signals run as parallel traces across the slot array
- **Decoupling**: 10uF + 0.1uF caps per slot, close to the connectors
- **Trace impedance**: Not critical at the bus speeds, but keep traces short
- **Layer count**: **2-layer is sufficient** for the backplane (no high-speed signals; everything is at the ND-100 bus rate of ~8 MHz). Top = signals, bottom = ground pour + power distribution.
- **Mechanical**: Mounting holes for case, optional rack mount
- **Dimensions**: depends on slot count -- 4 slots = ~150 mm x 100 mm

### Test Setup with Backplane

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

## To measure on real hardware

These cannot be settled from datasheets. They need a built card on a real ND-100 backplane.

1. **Daisy-chain delay:** INIDENT → OUTIDENT through U14 (datasheet ≤ 8.5 ns, chips §8), with two
   cards in series.
2. **Bus loading:** rise and fall times on BAPR with 1, 2, 4 and 8 cards fitted.
3. **DMA throughput at SMD rate:** a sustained SMD-sized transfer (256 KB).
4. **5 V margins:** 5V_LOCAL behind D1 under full load (chips §10 gives about 0.35–0.45 V drop).
5. **Trigger latency:** from BAPR falling on the bus to the PIO seeing it.
