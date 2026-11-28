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

1. **J10 is a debug breakout, not a Pmod port.** J10 is on the bottom edge, so a right-angle Pmod socket
   would point down into the bottom support. A plugged-in Pmod can never work in the crate. A Pmod
   connector will most likely never be fitted. J10 stays as **DNP holes** because the 8 spare ESP32-S3
   signals plus GND/3V3 are useful for bench debugging (scope probe, Dupont pins). The Pmod pin order
   is kept only so a Pmod *could* be used on the bench.
2. **Bottom-edge clearance is an open check.** The ESP32-S3 mini (A1) footprint reaches y = 149.3
   (0.65 mm from the edge), and J10's outline and the bottom edge of J1 are also close to it. If LOKI's
   bottom edge enters the bottom card guide, or rests against the bottom support, parts within roughly
   4 mm of that edge could collide.
   **To measure on the machine before ordering:** the distance from the lowest pin of the C connector
   (or the end of its body) to the bottom card guide. Also measure the guide depth and width, and the
   slot pitch. LOKI's J1 body ends about 2.5 mm above the board's bottom edge. If the guide reaches the
   board, keep a component-free strip of about 4 mm along the bottom edge. That would mean moving A1 and
   J10 up, or reducing the board height.
3. **The top edge is free.** Anything that must stick out of the board in its own plane belongs on the
   top or front edge, never the bottom edge.
