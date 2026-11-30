# LOKI rev1 — mechanical orientation in the ND-100 crate (noted 2026-11-28)

## What we know (observed by Ronny on the machine)

- The **C connector is at the bottom of the backplane** (lowest of the A/B/C positions).
- Cards are inserted **with the component side facing right** (seen from the front of the crate).
- LOKI connects to **C only**. It is 100 × 100 mm, much smaller than an original ND card (367 × 280 mm,
  A + B + C, with a metal U-frame that goes 3–4 mm into the card guides). LOKI is deliberately kept small
  and cheap: no A/B connectors, no ejector levers, no U-frame. It must just be light enough not to fall
  out. Some support may be added in a later revision.

## What that means for the board (KiCad top view = component side)

| KiCad board edge | Direction in the crate | Notes |
|---|---|---|
| Right edge, x = 200 (J1, DIN 41612 C) | **Rear**, into the backplane | Only mechanical support. |
| Left edge, x = 100 | **Front** of the crate | LEDs, J6 UART, J7 Qwiic, Olimex and ESP32 USB. Deep inside the slot, so only reachable with the crate open or on an extender. |
| Top edge, y = 50 | **Up** | Free space above (the rest of the slot). |
| Bottom edge, y = 150 | **Down**, toward the bottom card guide / support | Sits at or near the bottom of the slot because C is the lowest connector. |

## Consequences

1. **J10 is a debug breakout, not a Pmod port.** Near the bottom edge, a right-angle Pmod socket would
   point down into the bottom support, so a plugged-in Pmod can never work in the crate, and none will
   be fitted. J10 was therefore changed to a plain 2×6 hole footprint labelled **"ESP32 DEBUG"** and
   moved up, so its pads end about 6.3 mm from the bottom edge, outside the 5 mm clear strip. The 8 spare ESP32-S3 signals plus GND/3V3
   remain for bench debugging (scope probe, Dupont pins). The Pmod pin order is kept only as a convention.
2. **Board edges match the original card, at both ends of the connector** (see the next section).
3. **Nothing may stick out past the top or bottom edge.** Whichever of the two ends up in a card guide,
   anything that must stick out of the board in its own plane belongs on the front edge.

## Edge distances and clear strips (decided 2026-11-28)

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

## Routing (rev1, routed 2026-11-28)

Picture: `loki-routed.png` (front copper red, back copper blue). KiCad's design rules check with
schematic parity on the routed board: **0 unconnected, 0 errors, 0 warnings**, both planes filled.

### Layers and rules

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
> **before** that change; they must be redone. See `docs/design/BUS-DRIVE-REVIEW.md`.

### Where copper is kept away from the edges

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

### Supplies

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

### Signals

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

### Copper under parts

- Tracks run under the **Olimex** on both sides (the module is socketed about 11 mm above the board).
- Tracks run under the **ESP32-S3 module** outside the antenna keep-out.
- The 5 V trunk runs on the back under the body of **J1**.
- The drawings of these three parts were not checked for areas where copper is not allowed.

### How it was routed

With a scripted grid search (0.3175 mm grid, rip-up and re-route), not by hand: ground and supply
pads first, then the supplies, then the data bus, BD, OBUF and the rest, then passes that take each
net up and lay it again shorter with fewer vias. Every track was measured against the rules as it was
laid, and KiCad's own check decided at the end. The tracks were not reviewed one by one by hand.
