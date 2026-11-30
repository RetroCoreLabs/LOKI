# LOKI CPU mode — feasibility with one RP2350-PICO2-BB48R

Status: analysis / proposal (not yet in the schematic). Source of bus facts:
`docs/design/ND-100-BUS-C-CONNECTOR.md` (ND-120 3202D CPU card traces). Current LOKI wiring taken
from the rev1 netlist (`hardware/kicad/rev1/vector-rev1/LOKI.net`).

## 1. What "CPU mode" has to be

A test-rig bus master that replaces the ND-100/120 CPU card in slot 1 so that LOKI device cards can
be exercised without a real CPU. It must:

- generate **IOX/IOXT** read/write cycles and **IDENT PLxx** cycles,
- act as the **BCU**: grant DMA (BREQ → OUTGRANT chain), optionally generate **refresh** (BREF),
- **watch interrupts** BINT10–13, 15,
- do **master clear** (BMCL) at start-up,
- optionally **answer memory cycles** itself when no ND memory card is fitted (DMA targets).

Out of scope: running SINTRAN / executing ND instructions, cycle-exact timing, the front-panel
lines (LOAD, STOP, CONTINUE, RESTART, PANREQ), BMINH power sequencing.

## 2. Signal inventory (CPU card's view) vs. what LOKI rev1 has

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

## 3. GPIO budget

All 48 GPIOs are allocated or owned by the module (rev1 netlist):

- 8 internal data bus (DBUS0–7), 7 latch/OE strobes, 5 bus inputs + 6 more inputs via U11,
  5 open-drain outputs, 2 daisy OE, LE/OE for the interrupt latch, 7 for the ESP32 link/reset.
- GPIO8 = module PSRAM CS, GPIO9/10/11/24 = module microSD, GPIO25 = module status LED.
- GPIO3 = MODE jumper.

So 15 extra **direct** GPIOs are impossible. The way LOKI already solves this for BD0–23 and BINT —
put slow/strobe signals on **latches hanging off the 8-bit internal bus DBUS** — also solves CPU mode.

## 4. Proposed design (fits one BB48R)

Three extra chips, all part numbers already in the rev1 BOM (no new LCSC numbers):

| New | Part (LCSC) | Function |
|---|---|---|
| **U17** | 74LVC574 (same as U1) | **CPU control latch**, D = DBUS0–7, CLK = `LE_CTL` |
| **U18** | 74LVC245 (C6080, DIR fixed B→A) | **CPU status buffer**, A side → DBUS0–7, /OE = `OE_STAT_n` |
| **U19** | 74LVC07 (C6049) | 6 open-drain bus drivers fed from U17 |
| (U14) | existing 74LVC125, 2 spare gates | OUTIDENT / OUTGRANT generators |

### U17 control latch → bus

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

### U18 status buffer ← bus

| Bit | Input |
|---|---|
| 0 | /BREQ (C12) |
| 1–4 | /BINT10, /BINT11, /BINT12, /BINT13 |
| 5 | /BINT15 (C17) |
| 6 | /BPERR (B18) |
| 7 | MODE strap (J5) |

LVC inputs are 5 V tolerant, as for the existing 245s. Bonus: in device mode LOKI can also *monitor*
BREQ/BINT (useful for diagnostics).

### Hardware interlock and GPIOs

- **J5 MODE jumper drives U17 /OE directly** (10 k pull-up; jumper fitted = CPU mode = outputs
  enabled). With the jumper open, U17 can never drive anything, whatever the firmware does — a real
  ND crate is protected from a CPU-mode bug.
- Pull-ups on the six U19 inputs and the two U14 /OE inputs keep every new driver released while U17
  is disabled or at power-up (~8 resistors, or two 4× arrays).
- The MODE strap is read through U18 bit 7, which **frees GPIO3**.
- New strobes: `OE_STAT_n` on **GPIO3** (module 2.2 k pull-up keeps U18 off at boot) and `LE_CTL` on
  **GPIO25** (the module LED acts as a weak pull-down, so CLK idles low; the LED flickers on writes).
- **Net GPIO cost: 0** beyond GPIO3 + GPIO25.

## 5. Timing reality

The handshake inputs (BDRY, BINPUT, BAPR, BDAP) and BAPR/BDAP/BDRY/BINPUT outputs stay on direct
GPIOs, so PIO can react to them in tens of ns. BIOXE/BINACK/BMEM/BREF/IDENT/GRANT go through U17, so
each change is one DBUS write (~20–40 ns at 150 MHz PIO), time-shared with the BD data path.

Estimated IOX output cycle: 3 address writes + 3 data writes + 2 control writes + BDRY wait →
roughly 0.5–1.5 µs, versus 200–320 ns on a real ND-100. That is protocol-correct and well inside the
8 µs bus timeout, but **not cycle-exact** — acceptable for a test bench driver. A refresh cycle every
15 µs (only needed with real ND DRAM cards) costs a few % of bus time.

## 6. Things CPU mode needs outside LOKI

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

## 7. Cost on the board

| Item | Amount |
|---|---|
| ICs | +2 SOIC-20, +1 SOIC-14 (all existing LCSC parts) |
| Passives | +3 × 100 nF, ~9 resistors |
| Area | ≈ 420 mm² incl. courtyards (fits the empty top-left area of the 99.8 × 99.8 mm board) |
| Routing | DBUS to 2 more chips (9 loads total), ~14 more J1 nets (A12, B14, B18, C17 new; BIOXE, BINACK, BMEM, BMCL, BREQ, BINT10–13 get a second connection) |
| Layers | realistic on 4 layers; very tight on 2 |
| Firmware | PIO cycle generator, software BCU (BREQ → GRANT), refresh timer, IDENT sequencer |

## 8. Verdict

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

# Part 2 — Which board should be the CPU? (dual LOKI vs. Olimex CPU card vs. Tang CPU card)

## 9. What a CPU card is, electrically (ND-120 3202D, from the C-connector reference)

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

## 10. The three options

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

## 11. Recommendation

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
