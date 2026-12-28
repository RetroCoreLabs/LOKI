# LOKI rev2 notes

Findings from a review of the saved rev1 files on 2026-12-19
(`LOKI.kicad_sch` hierarchy and `LOKI.kicad_pcb`, git `ebdea01`).
Nothing in rev1 was changed by the review.

Reports: `vector-drafts/review-2026-12-19/` (`LOKI-erc.json`, `LOKI-drc.json`, `LOKI.net`, `LOKI-board-overview.png`).

## State of rev1

- ERC: 0 errors, 16 warnings. All 16 are `pin_to_pin` on U5's grounded unused half (A8-A15, B8-B15) meeting a power flag. Harmless.
- DRC: 0 violations, 0 unconnected, schematic parity clean. 114 footprints, 200 nets, 4 layers, 862 vias.
- Inner planes (In1 GND, In2 +3V3) are unbroken: no track crosses either, no slot crossings.
- Reset behaviour is safe: every bus driver is off by default (pull-ups on the OE lines, pull-downs on the MOSFET gates), and the IDENT/GRANT daisy chain passes through by default (R1/R2 pull U14's enables low).

## To change in rev2

### 1. Decoupling of the input latches U1 and U3
- Nearest 100 nF to U1.20 (VCC) is 13.3 mm away; to U3.20 it is 15.2 mm.
- C10 and C12 both sit beside U2 (5.8 mm and 2.1 mm from U2.20).
- Every other chip has a capacitor within about 2-6 mm of its VCC pin.
- Rev2: one 100 nF at pin 20 of each of U1, U2, U3 (move C10 to U1, add one for U3).

### 2. Decoupling of the bus transceivers U4 and U5 (74LVT16245B)
- Two capacitors for four VCC pins on each chip; distances 5.5-10.6 mm (worst: U5.18 to C11).
- C29 and C30 sit side by side on the same side of U4.
- Rev2: one 100 nF per VCC pin pair, at the pins, on both sides of each chip.

### 3. 5 V distribution after D1 (net 5V_LOCAL)
- D1 to the BB48R VSYS pin (J3.29): 122 mm, 0.3 mm at its narrowest, about 124 milliohm.
- D1 to D4 (ESP32-S3 branch): 153 mm, 0.3 mm at its narrowest, about 159 milliohm.
- At an assumed 1 A that is a 0.12 V drop, on a track at the IPC-2221 width for a 10 degC rise (0.30 mm needed for 1 A in 35 um outer copper).
- The backplane side is fine: J1 to F1 is 0.8 mm wide (64 and 16 milliohm from the two pin groups).
- The ESP32-S3 is behind two Schottkys in series (D1 then D4), so its VBUS has the least headroom on the card.
- Rev2: 5V_LOCAL trunk at 0.8 mm like 5V_BUS, or a pour; consider a bulk capacitor at J3.29 (C1 22 uF sits at D1, 122 mm of track from the module).
- The 1 A figure is an assumption, not a measurement: measure the card's real current on rev1.

### 4. J6 UART connector
- TX/RX go to ESP32-S3 IO43/IO44 through 1 k (R33, R34), with U17 clamping to the UART_5V rail.
- A 5 V-logic device on RX would push roughly 1 mA into the ESP32's input protection.
- The "5V" pin is fed through F1, D1, F2 and D5, so it sits well below 5 V.
- Rev2: decide whether J6 is for 3.3 V or 5 V devices. For 5 V, add a level shifter or a divider on RX; either way label the pin with what it really delivers.

### 4b. J6 land pattern (added 2026-12-26)
- J6 still has the Molex PicoBlade 53261-0471 land pattern, but the part ordered is the Megastar ZX-MX1.25-4PWT (C7430470).
- JLCPCB's footprint check (`jlcpcb_placement_check.py`, TDV2USB repo): with the placement row at Mid X 104.55 the four signal pins land exactly, but the two retention tabs sit 0.4 mm toward the back, inside LOKI's larger Molex tab pads. Workable for rev1, not a match.
- Rev2: use ODIN's `ODIN:Megastar_ZX-MX1.25-4PWT` footprint (ODIN `hardware/kicad/rev1/footprints/ODIN.pretty`, drawn to the Megastar drawing: four 0.7 x 1.7 mm signal pads at 1.25 mm, two 1.8 x 2.5 mm tabs 2.45 mm outside the end pins and 2.5 mm behind the pin row), then regenerate `positions.csv` and run the check again.

### 4c. S3 mini direction is printed the wrong way round (found on the first board, 2026-12-28)
- The silkscreen ("USB-C THIS END", "ANTENNA" arrow) and the MOD2 outline put the module's USB-C at the left board edge. The J4/J5 pads need the opposite: EN (A1) is at the module's antenna end, 3V3 (A8) and VBUS (D8) at its USB-C end (WEMOS pinout picture, s3_mini_v1.0.0). The pads are right, the text and outline are wrong.
- Proved on the board: fitted as printed, no reset and no link; turned half a turn, the link runs and ESP_RESET_n restarts the S3.
- The antenna keep-out (x 128.9-139.3, y 117.6-144.8) is therefore under the USB-C end, and the antenna sits over copper near the left edge. The effect on Wi-Fi range is not measured.
- Rev2: turn the MOD2 outline and the text round (or turn J4/J5), and put the keep-out under the real antenna end. With the pads as they are, the USB-C opens towards J1: check there is room for the plug.

### 4d. Program the S3 from LOKI whatever is on it (decided by Ronny, 2026-12-28)
- Wanted: the RP2350 loads the ESP32-S3 when it is empty, runs demo code, LOKI code or a broken program. Rev1 can only update an S3 that already runs a LOKI program (`link update`).
- That needs the S3's ROM loader, so the RP2350 must control EN (there already, ESP_RESET_n) **and GPIO0** (low at reset = loader), and reach U0TXD / U0RXD (IO43 / IO44).
- **The LOLIN S3 mini does not bring GPIO0 out to its pin rows** (WEMOS pinout picture s3_mini_v1.0.0: only the "0" button has it). Extra wires on LOKI are not enough. Choose one: an ESP32-S3 module soldered on LOKI, or another plug-in S3 board that has GPIO0 on a pin.
- IO43 / IO44 go to J6 (UART) today through R33 / R34: decide how J6 and the loader share them.
- LOKI uses all 42 free RP2350 pins. GPIO0 and GPIO1 (REQ / RDY) can also be UART0 TX / RX and the link is idle while loading, so sharing them is worth checking; the S3's ROM prints on U0TXD at start and must not look like RDY. NOT VALIDATED.
- Firmware: the ROM loader's serial protocol (what esptool speaks) on the RP2350.

### 5. Title block against outline
- Title block: "280 x 100 mm", "depth 280 mm".
- Board outline as drawn: 99.8 x 98.46 mm.
- Rev2: correct whichever is wrong.

## Housekeeping

- Net classes `3V3`, `VCC` and `USB_DIFF_90` exist but have no nets assigned; every net is in `Default` (0.15 mm). DRC therefore does not guard supply widths. Assign the supply nets, drop `USB_DIFF_90` if no USB pair is planned.
- Board minimums are not a manufacturer's numbers: minimum clearance 0.0 mm, minimum via annular ring 0.05 mm, silk clearance 0.0. Set them to the chosen manufacturer's limits.
- No stackup is defined in the board file. Define it (layer thicknesses from the manufacturer).
- The 16 ERC warnings on U5 can be excluded in the ERC dialog so a new warning stands out.
- DRC severities set to ignore: `footprint_filters_mismatch`, `missing_courtyard`, `npth_inside_courtyard`, `pth_inside_courtyard`.

## Not checked in this review

- The custom footprints against their drawings: Olimex BB48R sockets (J2, J3), LOLIN S3 mini sockets (J4, J5; checked 2026-12-28, see 4c), DIN41612 (J1).
- J1 pin assignment against the backplane.
- Bus timing.
- Part stock.
- Chip pinouts were compared with the standard pinouts from memory, not re-read from the datasheets.
