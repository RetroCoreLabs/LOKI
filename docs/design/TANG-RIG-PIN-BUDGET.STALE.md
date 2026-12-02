>**⚠ STALE (renamed 13-Sep-2026).** This 34-wire pin-budget analysis is
> **superseded by the latched-interrupt rig (31 wires, 32 with BERROR since 2026-12-02).** In the real design the
> four interrupts are NOT dedicated pins: the Pico writes a 4-bit mask on DBUS and
> pulses `LE_INT`, so only 31 signal wires are needed and the daisy question below is
> moot. Kept as the reasoning trail only. Authoritative current wiring:
> `nd-120/Verilog/fpga/tang-nano-20k/rig/WIRING-AND-BRINGUP-PLAN.md` + `wiredef.json`,
> and `nd120_tang20k_rig.cst`/`.v` in this folder.

# Tang Nano 20K rig — pin-budget analysis (do NOT silently trim)

**Purpose:** the full ND-120 bus needs **36 signals**; the Tang Nano 20K's 0.1″
header exposes **34** usable IO. That 2-pin gap is a hardware limit, and *which*
signals (if any) get dropped is an engineering decision with real test-coverage
consequences — this doc lays out the options and their costs so the choice is
deliberate, not a silent cut. Nothing here changes the `.cst`/`.v` yet.

Marked **[verified]** = read from the Sipeed pin-label sheet / `nd_bus_pins.h`;
**[UNVERIFIED]** = needs the Tang schematic (not in the tree).

---

## DECISION (2026-07-28): keep all 4 interrupts, drop only the daisy

The blocker in the earlier analysis was the SD card taking balls 80/85. **That is a
non-issue in rig mode** because of the two-mode architecture (Ronny):

- **Rig / interface mode** (what the `.cst`/`.v`/diagram describe): the Pico is
  connected and **is** the device set; the **Pico's** SD streams the data across the
  bus. The Tang's onboard SD is **off**, so balls 80/85 (SD DAT1/DAT2) are free →
  they carry **/BINT12 and /BINT13**. All four interrupt levels kept.
- **Standalone mode** (a *separate* FPGA bitstream, not this wiring): no Pico, no
  external bus — the Tang boots **4-bit from its own SD** (80/85 = DAT1/DAT2) and an
  ESP32 over SPI adds WiFi. Same physical pins, different build; the two never run at
  once, so no conflict.

**Result:** 34 header signal balls, 36 bus functions → drop the **2 daisy-chain OE
lines** only (a single-card rig can't exercise the daisy anyway). BINT12/13 on 80/85.
No merge, no open-drain change, no electrical risk (every wire stays point-to-point,
single-driver — see the electrical analysis below for why merging *would* have needed
open-drain). Applied to `nd120_tang20k_rig.cst`, `.v`, and the rig-wiring diagram.

The merge/open-drain and 4-bit-SD analyses below are kept as the reasoning trail.

---

## 1. What the bus needs — 36 signals [verified: nd_bus_pins.h]

| Group | Count | Signals |
|---|---|---|
| Data bus (bidir) | 8 | DBUS0..7 |
| Trigger sniffs (in) | 4 | /BAPR /BIOXE /BDAP /BDRY |
| Input-latch /OE (out) | 3 | /OE_IN_0..2 |
| Output-latch LE (out) | 3 | LE_OUT_0..2 |
| Master drive OE (out) | 1 | /BD_OE_BUS |
| Slow sniffs (in) | 6 | BMEM BINACK BMCL BINPUT INGRANT INIDENT |
| Interrupt drives (out) | 4 | /BINT10 /BINT11 /BINT12 /BINT13 |
| Control drives (out) | 5 | /BAPR_OUT /BDRY_OUT /BINPUT_OUT /BDAP_OUT /BREQ_OUT |
| Daisy-chain OE (out) | 2 | /OE_DAISY_GRANT /OE_DAISY_IDENT |
| **Total** | **36** | |

Plus `clk` + `rst_n` (2) — those are non-negotiable and come from dedicated balls
(4, 88), not the signal budget.

## 2. What the Tang physically offers [verified: pin-label sheet]

- **2×20 header:** 40 pins = 6 power/GND + **34 signal balls**. This is the only
  cleanly dupont-reachable IO.
- Of those 34, **balls 80 and 85** are SDIO_D2/D1 — shared with the onboard
  microSD. Free **only if the rig gateware doesn't use the Tang's SD card**
  (a latch-model bring-up does not; a CPU that boots from SD would). Assume free.
- **Not on the header (not dupont-reachable):** clk(4), S1(88), S2(87), UART(69,70),
  SD clk/cmd/dat0/dat3(83,82,84,81). clk+S1 we already use for clk/rst.
- **LCD 40-pin FPC connector:** exposes more FPGA pins **[UNVERIFIED]** — the LCD_*
  labels *overlap* header ball numbers (LCD_CLK=77, LCD_B3..7=31/30/29/28/27,
  LCD_R3/4=42/41, LCD_DE=48, LCD_BL=49…), which *suggests the FPC shares the same
  balls as the header* → would give **no** new IO. If it instead breaks out
  independent balls, it could cover the 2-pin gap. **Must be read off the Tang
  schematic before relying on it.** Also needs an FPC breakout board.

**Bottom line:** on the header alone, **34 signals max, 36 needed → 2 short. Hard.**

## 3. Signal-by-signal: what can actually be dropped on a *single-card* rig

The rig has exactly **one** device (the Pico). That changes what's testable:

| Signal(s) | Droppable? | What you lose if dropped |
|---|---|---|
| DBUS0..7, triggers, /OE_IN, LE_OUT, /BD_OE_BUS | **No** | the latch-sequencing this rig exists to test |
| BINPUT, BINACK, BMEM | No (per function) | IOX-direction / IDENT-handshake / DMA-cycle sniff |
| INGRANT, INIDENT | No (per function) | DMA-grant / IDENT-in — needed for those tests |
| /BAPR/BDRY/BINPUT/BDAP/BREQ_OUT | No (per function) | DMA-master + slave-response drive |
| **/OE_DAISY_GRANT, /OE_DAISY_IDENT** | **Yes-ish** | the firmware's daisy-**break timing**. BUT on a one-card rig there is **no downstream slot to pass the token to**, so the Tang can just deliver grant/ident to the sole card directly — the "forward vs capture" path can't be meaningfully exercised with one card anyway. Lowest real-fidelity loss. |
| **/BINT12, /BINT13** | **Yes** | interrupt **levels 12 & 13** (HDLC/SCSI @12, Octobus/ND-500 @13). Real device functionality you otherwise *can* test. |
| BMCL | Maybe | bus-master-clear/reset observation (reset can also come via `rst_n`). |

**Key insight:** the two 2-pin candidates trade off cleanly —
- Drop **daisy** → keep all 4 interrupt levels; lose daisy-break timing (which a
  1-card rig can barely test).
- Drop **BINT12/13** → keep daisy-break timing; lose two interrupt levels.

My earlier trim dropped **both** (4 pins) *and* did it silently — wrong on both
counts. At most **2** need to go.

## 4. Options

| # | Option | Signals kept | Cost |
|---|---|---|---|
| A | **Verify + use the LCD FPC** | all 36 | needs schematic check [UNVERIFIED] + FPC breakout; may yield nothing if it shares header balls |
| B | **Drop daisy OE (×2)**, reclaim SD pins | 34 incl. all 4 INT | no daisy-break timing test (low value on 1 card) |
| C | **Drop BINT12/13 (×2)**, reclaim SD pins | 34 incl. daisy | no level-12/13 interrupt test |
| D | **Two wiring configs, one top** | all 36 defined | keep every port in `.v`; ship two `.cst`s (config-INT drops daisy, config-DAISY drops BINT12/13) and **swap 2 dupont cables** per test session. Nothing permanently lost; the numbered-cable diagram already supports add/remove. |
| E | **Bigger FPGA board** | all 36 | changes rig BOM |

## 5. Recommendation (for discussion, not yet applied)

- **If you want zero compromise now:** **D** — define all 36 ports in the top, keep
  two `.cst` variants, swap 2 cables. The rig is slow and manually wired, so
  swapping 2 dupont between an "interrupt-levels" session and a "daisy-timing"
  session costs nothing and trims nothing permanently.
- **If you want one fixed wiring:** **B** (drop daisy) reads better than my original
  **C** (drop BINT12/13), because a single-card rig can't really exercise the daisy
  pass-through anyway, whereas all four interrupt levels are genuinely testable.
- **Before any of it:** settle two facts — (1) does the rig gateware use the Tang's
  microSD? (frees 80/85 or not); (2) what does the LCD FPC actually break out?
  (Option A lives or dies on it).

## 6. Open items to verify (do not guess)

1. **[UNVERIFIED]** LCD FPC connector: independent balls or shared with the header?
   → needs the Tang Nano 20K schematic.
2. Rig gateware microSD usage → decides whether balls 80/85 are free.
3. Whether the ND-120 CPU model on the Tang needs its own UART/SD (would consume
   dedicated balls, but not header signal balls).
