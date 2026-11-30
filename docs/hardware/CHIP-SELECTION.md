# LOKI rev1 — the chips, why each was chosen, and the options

Every active part on the LOKI rev1 schematic (`hardware/kicad/rev1`, state of 2026-11-30): what it
does, why this part, the numbers that decided it, and what else could do the job. Passive parts,
connectors and LEDs are not covered.

- The bus drive changes of 2026-11-30 are argued in detail, with sources, in
  [`../design/BUS-DRIVE-REVIEW.md`](../design/BUS-DRIVE-REVIEW.md). This document summarises them.
- **"Datasheet"** after a number means it was read from the maker's datasheet during the review
  (all chips in sections 3–10 were checked on 2026-11-30, except the SMBJ5.0A);
  everything else is stated as general knowledge of the part family and should be checked before it
  is relied on.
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

## Summary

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
| U14 | IDENT/GRANT daisy-chain pass-through | TI SN74AHCT125DR | C155176 | SOIC-14 | 5V_BUS |
| U17 | ESD protection, J6 UART | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| U18 | ESD protection, J7 Qwiic | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| D1 | Bus 5 V → 5V_LOCAL, blocks back-feed into the backplane | MDD SS34 | C8678 | SMA | – |
| D4 | 5V_LOCAL → S3 mini VBUS, blocks back-feed from the S3's USB | MDD SS34 | C8678 | SMA | – |
| D5 | 5V_LOCAL → J6 pin 1 (UART 5 V out), blocks back-feed from the cable | MDD SS34 | C8678 | SMA | – |
| D3 | Surge/ESD clamp on 5V_LOCAL | MDD SMBJ5.0A | C113974 | SMB | – |

---

## 1. MCU module — Olimex RP2350-PICO2-BB48R (on J2/J3)

**Does:** runs the ND bus protocol (PIO state machines), the device emulation and the storage.

**Why this one**
- **RP2350B: 48 GPIO.** LOKI uses 42 of them, and the module itself takes 6 (PSRAM CS, SD card ×4,
  user LED). The RP2350A (Pico 2) has 30 GPIO — not enough.
- **PIO** gives cycle-exact bus timing in hardware, which is what the asynchronous ND handshake needs.
- On the module already: 16 MB flash, **8 MB PSRAM**, microSD slot, USB-C, buttons, industrial
  temperature grade.
- **Socketed:** JLCPCB does not have to place an RP2350 and its support parts, and the module can be
  replaced. Two 1×27 2.54 mm sockets (J2/J3, YIXINYING YXY-PM2.54-1X27PIN-DIP-H8.5Y, C56435451).

**Options**

| Option | For | Against |
|---|---|---|
| Bare RP2350B (QFN-80) on the board, assembled by JLCPCB | Lowest height and cost per board; no sockets | Flash, PSRAM, crystal, 1.1 V regulator, USB and SD to design and route; the project already has `RP2350_80QFN_minimal` footprints |
| Pimoroni PGA2350 (RP2350B + flash + PSRAM on a small PGA module) | Much smaller than the BB48R | Different footprint and pin map; check its PSRAM/flash sizes and availability |
| Raspberry Pi Pico 2 / Pico 2 W | Cheap, everywhere | RP2350A, 30 GPIO — does not fit the 42-pin map |
| FPGA (e.g. the Tang Nano used for the rig) | Bus logic in gates, could absorb all the latches | Different toolchain; the firmware model is built around the RP2350 |

---

## 2. Companion module — WEMOS/LOLIN S3 mini (on J4/J5)

**Does:** Wi-Fi/Bluetooth link and the host-side services; talks to the RP2350 over SPI (plus INT,
reset on GPIO2), has the J6 UART and J7 Qwiic connectors.

**Why this one**
- **ESP32-S3**, the same chip and module as the HDLC gateway project, so firmware and tools carry over.
- Small (34 × 25 mm), USB-C on board, its own 3.3 V regulator, cheap and widely sold.
- **Socketed** on two 2×8 2.54 mm sockets (J4/J5, BOOMELE 2.54-2*8P, C30734): JLCPCB fits the sockets,
  the module is plugged in.

**Options**

| Option | For | Against |
|---|---|---|
| ESP32-S3-WROOM-1 / MINI-1 module soldered by JLCPCB | No sockets, lower profile, one less hand-assembled part | USB, boot/reset circuit and antenna keep-out to design; JLCPCB stock of the module to check |
| Seeed XIAO ESP32-S3 | Smaller | Fewer pins; castellated, different footprint |
| ESP32-C3 / C6 mini boards | Cheaper; C6 has Wi-Fi 6 | Fewer GPIO, slower; different firmware target from the HDLC gateway |
| No companion | Fewer parts, no 5 V back-feed questions | Loses network/host access |

---

## 3. Latches — 74LVC574A (U1–U3 in, U7–U9 out, U16 interrupt mask)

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

## 4. BD bus drivers — Nexperia 74LVT16245B (U4 BD0–15, U5 BD16–23)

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

## 5. Bus receivers — Nexperia 74LVC14A (U10, U11)

**Does:** Schmitt-trigger inverters from the bus (BAPR, BIOXE, BDAP, BDRY, BMEM, BINACK, BMCL,
BINPUT, INGRANT, INIDENT, BERROR) to the RP2350. Inverting, so every `_IN` GPIO is **active high**.
U10A's output also clocks the input latches.

**Why this part**
- **Hysteresis**, which ND recommends for bus inputs (ND-06.016.01 App. F).
- Inputs rated −0.5 to +6.5 V with no supply condition (datasheet, Nexperia), so 5 V bus levels and
  the 3.4 V standby-terminated lines while LOKI is off do not exceed the rating.
- Input leakage ±5 µA (datasheet): nothing against the 0.8 mA per slot.
- Fast (a few ns), so the input latches see BAPR promptly.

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

## 6. Gate driver — Nexperia 74LVC14A (U12)

**Does:** inverts GPIO41–45 (BAPR_OUT … BREQ_OUT) and drives the gates of Q1–Q5.

**Why this part**
- The inversion keeps the firmware polarity of the old 74LVC07 design: GPIO LOW = line asserted;
  during boot the 10 k pull-ups (R12–R16) hold the inputs high, so the gates are low.
- Push-pull 3.3 V output (≥ 3.1 V at light load) is above the 2.5 V at which the MOSFET's
  on-resistance is specified.
- Same pinout and footprint as the 74LVC07A it replaced, and the same part as U10/U11: one BOM line.

**Options:** 74LVC04A (inverter without hysteresis, also drop-in); drive the gates straight from the
RP2350 (one chip less, but inverted firmware polarity and the boot state then rests on the gate
pull-downs alone).

---

## 7. Open-drain bus drivers — Diodes DMG1012T (Q1–Q9)

**Does:** pulls BAPR, BDRY, BINPUT, BDAP, BREQ (Q1–Q5, gates from U12) and BINT10–13 (Q6–Q9, gates
from U16) low; releases them to the backplane terminations otherwise.

**Why this part** (datasheet DS31783)
- RDS(on) ≤ 0.5 Ω at VGS 2.5 V → **VOL ≤ 28 mV** at the worst-case 55 mA. The requirement is 0.5 V.
- VDSS 20 V, ID 0.63 A continuous, IDSS ≤ 100 nA: nothing flows when off, also with LOKI unpowered.
- Small gate (Ciss 61 pF, Qg 0.74 nC), so a logic gate drives it directly. Typical switching at
  4.5 V/10 Ω: on 5 + 7 ns, off 27 + 12 ns. Release (~40 ns) is slower than the old buffer; ND gives
  no limit.
- No shared ground pin: each MOSFET has its own source to the plane.
- Stock 2026-11-30: 14 350 (C20512).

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

## 8. Daisy-chain pass-through — TI SN74AHCT125 (U14)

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

**Options**

| Option | Kind | For / against |
|---|---|---|
| 74LVC125A on 3.3 V (rev1 original) | – | Up to 1.7 mA back-feed into 3.3 V from a downstream pull-up |
| 74HCT125 on 5 V | Drop-in | Slower, 4 mA |
| SN74LV4T125 (1.6–5.5 V, translating inputs) | Redesign (TSSOP at JLCPCB) | Its outputs in Hi-Z are rated only to 4.6 V: R23/R24 to 5 V exceed that |
| 74AHCT1G125 singles | Redesign | One per chain, placed at J1 |
| Bus switch / relay that conducts unpowered | Redesign | Would keep the chain closed even with the crate's LOKI dead; not needed since U14 runs on backplane power |

---

## 9. ESD protection — ST USBLC6-2SC6 (U17 on J6 UART, U18 on J7 Qwiic)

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

## 10. Power diodes — MDD SS34 (D1, D4, D5) and SMBJ5.0A (D3)

**Does:**
- **D1:** 5V_BUS → F1 → D1 → 5V_LOCAL. When the Olimex is powered from its own USB, nothing flows back
  into the backplane.
- **D4:** 5V_LOCAL → the S3 mini's VBUS (J5 D8). The S3's own USB cannot feed LOKI.
- **D5:** 5V_LOCAL → F2 → D5 → J6 pin 1 (5 V for a UART device). A powered cable cannot feed LOKI.
- **D3:** TVS clamp on 5V_LOCAL against surges and ESD from the backplane.

**Why these parts:** SS34 is a 3 A / 40 V Schottky in SMA, far above the currents here, a JLCPCB
basic-library part. SMBJ5.0A is the standard 5 V-standoff TVS in SMB (its ratings not re-read here).

SS34 datasheet numbers (MDD SS32 thru SS3200, Rev 2024A5) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Reverse voltage VRRM / VDC | 40 V | the highest reverse voltage here is ~5 V |
| Average forward current | 3.0 A | D1 carries the whole card (the 5 V path is sized for 1 A, F1 holds 2 A) |
| Forward voltage | ≤ 0.55 V at 3.0 A (SS32–SS34) | at the card's ≤ 1 A, roughly 0.35–0.45 V from the typical curve: this is why 5V_LOCAL is below 4.5 V at times and U14 runs from 5V_BUS |
| Reverse leakage IR | ≤ 0.5 mA at 40 V, 25 °C; ≤ 5 mA at 125 °C | at the ~5 V seen here far less (typical curve); the back-feed it allows is negligible |
| Surge IFSM | 80 A (8.3 ms half sine) | inrush into C1 and the module capacitors |
| Thermal | RθJA 70 °C/W (5 × 5 mm pads), TJ ≤ 125 °C | D1 at 1 A ≈ 0.4 W → about 28 °C rise |

**Options**

| Option | For / against |
|---|---|
| SS14 / SS24 (1–2 A) | Smaller rating, same footprint class; D1 carries the whole card |
| Ideal-diode / power-mux ICs (e.g. TI LM66100, TPS2116) | No 0.3–0.4 V drop, so 5V_LOCAL stays near 5 V; more parts and a chip to source |
| SMAJ5.0A | Smaller TVS (400 W class) for D3 |

---

## Not chips, but chosen for the same reasons

- **F1** 2 A PTC (JDT ASMD1812-200-30V) on the bus 5 V, **F2** 500 mA PTC on the J6 5 V output.
- **J1** HCTL HC-CZ254-3-32-W-12.89-G0-M DIN 41612 type C; **J2–J5** module sockets; **J6–J8** — see
  [`README.md`](README.md) and the connector notes in `hardware/kicad/rev1/vector-rev1/`.
