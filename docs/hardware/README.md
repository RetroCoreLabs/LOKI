# LOKI rev1 — board documents

Made 2026-11-28 from `hardware/kicad/rev1/LOKI.kicad_pcb` (routed, Olimex sockets split into J2 and J3) with KiCad 9.0.

| Document | What it is |
|---|---|
| [`loki-rev1-ibom.html`](loki-rev1-ibom.html) | **Interactive HTML BOM**: the board front and back with every part, track and net; click a row to light up its parts, tick off "Sourced" and "Placed". Download it and open it in a browser; GitHub shows only its source. |
| [`../../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](../../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/) | Gerbers, drill files, placement file and bills of materials for JLCPCB |
| [`../../hardware/kicad/rev1/vector-rev1/LOKI-MECHANICAL.md`](../../hardware/kicad/rev1/vector-rev1/LOKI-MECHANICAL.md) | Orientation in the crate, edge distances, routing |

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
the same numbers. The logo and the module outline (MOD1) are left out of the list.

**github.io:** this folder, and only this folder, is published at
<https://retrocorelabs.github.io/LOKI/> by `.github/workflows/pages.yml` on every push that changes it.
The interactive BOM is at <https://retrocorelabs.github.io/LOKI/loki-rev1-ibom.html>.

## Manufacturing files

Folder `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`:

| File | For |
|---|---|
| `LOKI-gerbers.zip` | The upload for the bare board: 4 copper layers, paste, silkscreen and mask for both sides, the outline, and the two drill files (plated, not plated) |
| `gerbers/` | The same files unzipped, plus a drill map of each drill file |
| `positions.csv` | Placement file in JLCPCB's columns (Designator, Mid X, Mid Y, Layer, Rotation), 94 parts, all on the top side |
| `bom-jlcpcb.csv` | Bill of materials in JLCPCB's columns (Comment, Designator, Footprint, LCSC Part #), 27 rows: the parts that have a row in `positions.csv` |
| `bom.csv` | The full list with manufacturer and manufacturer's part number, 30 rows |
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
| Copper to board edge | 0.2 mm (inner planes) | 0.2 mm |

  Holes: 502 of 0.35 mm, 217 of 1.0 mm, 2 of 2.85 mm (not plated).

## Before ordering

1. **Order form** (not in the files): 4 layers, 1.6 mm, and the choice of copper weight, surface finish and
   mask colour. The backplane connector is a soldered DIN 41612, so no gold fingers and no bevel.
2. **Parts JLCPCB will not place from these files:**
   - **A1** (LOLIN S3 mini): a module with no LCSC number. Leave it unselected and fit it by hand.
   - **J9, J10**: holes only, no part.
   - **J8** (logic analyser header) is optional; it has a row and an LCSC number.
   - The two Olimex sockets are separate parts, **J2** (row EXT1, module pins 1–27) and **J3** (row EXT2,
     module pins 28–54), each with its own row in the placement file at the middle of its pin row, and one
     line of two in `bom-jlcpcb.csv`. They are through-hole: JLCPCB charges for those separately.
3. **Rotation and position are not checked against JLCPCB's own part models.** `positions.csv` is KiCad's
   placement with JLCPCB's column names; no correction table is applied. Confirm in JLCPCB's placement
   preview, package by package: SOIC-20W (U1–U9, U16), SOIC-14 (U10–U14), SOT-23-6 (U17, U18), the diodes
   D1, D3, D4, D5, the LEDs LED1–LED4, J6 (placed 0.6 mm off the middle of its pads), J7, J1, J2, J3 and J8.
4. **Stock** on 2026-11-28, from JLCPCB's order page for 5 boards: short of the 1×27 socket (J2, J3:
   C2883744), the PicoBlade header (J6: C240847), the 74LVC07A (U12: C6049), and 15 of the 35 74LVC574A
   (C6097). Candidates found on LCSC, not yet confirmed in JLCPCB's stock and not yet in the schematic:
   SN74LVC574ADWR (C2677739), 74LVC07AS14-13 (C176925), ZX-MX1.25-4PWT (C7430470, footprint not checked
   against ours), DW254R-11-27-85 (C7506625).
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
