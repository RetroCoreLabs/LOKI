# LOKI rev1 — board documents

Made 2026-11-28 from `hardware/kicad/rev1/LOKI.kicad_pcb` (routed; both modules on sockets: Olimex on J2 and J3, ESP32-S3 mini on J4 and J5; planes 1 mm inside
the edges; silkscreen text 1.0 mm) with KiCad 9.0.

> **⚠ Do not order from these files yet (2026-11-30).** The schematic has changed after the board below was
> made: the bus drivers were too weak for the backplane's termination and were replaced (control lines and
> BINT10-13 by N-MOSFETs Q1-Q9, BD0-23 by two 74LVT16245B, U14 by a 74AHCT125 on 5V_BUS), BERROR is now read
> on GPIO39 (LE_INT moved to GPIO3), and LED4/R37/J9 and U6/U13 are gone. The PCB, gerbers, placement file and BOM in this folder are
> from **before** that change and must be redone. Details: `docs/design/BUS-DRIVE-REVIEW.md`.

| Document | What it is |
|---|---|
| [`loki-rev1-ibom.html`](loki-rev1-ibom.html) | **Interactive HTML BOM**: the board front and back with every part, track and net; click a row to light up its parts, tick off "Sourced" and "Placed". Download it and open it in a browser; GitHub shows only its source. |
| [`../../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](../../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/) | Gerbers, drill files, placement file and bill of materials for JLCPCB |
| [`../../hardware/kicad/rev1/vector-rev1/LOKI-MECHANICAL.md`](../../hardware/kicad/rev1/vector-rev1/LOKI-MECHANICAL.md) | Orientation in the crate, edge distances, routing |
| [`CHIP-SELECTION.md`](CHIP-SELECTION.md) | Every chip on the board: what it does, why it was chosen, and the alternatives |

![Interactive BOM](loki-rev1-ibom.png)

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
