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
    8.5 mm sockets the module clears the board by about 11 mm, and it unplugs. For that reason J2's
    courtyard covers only the two socket strips.
- **Drill holes:** every through-hole pad is 1.0 mm (J1 solder pins and all 0.64 mm square header pins),
  and J1's mounting holes are 2.85 mm. J2 was checked against Olimex's own board file
  (`docs/olimex/PICO2-BB48_Rev_A.kicad_pcb`): 27 + 27 pins, 2.54 mm pitch, rows 15.24 mm apart, 1.0 mm drill.
- **Still worth a caliper check before ordering:** on a real card, measure from the end of the C
  connector's plastic body to the card edge. Expected: about 2.5 mm. Also measure the depth of the guide groove.
