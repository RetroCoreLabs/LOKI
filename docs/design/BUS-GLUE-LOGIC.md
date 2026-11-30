# LOKI rev1 — bus glue logic: data latches, drive interlock, master clear, chain latches

**Status: PROPOSAL, 2026-11-30. Not in the schematic yet.** Capture waits for the answers to the
questions in the last section. Source of the findings: the ND-Schematics review of ND's 3207
controller, the ND-120 Verilog and ND-06.016.01, forwarded 2026-11-30.

Signal names: `X_IN` is the bus line X~ after its 74LVC14 inverter (U10/U11), so **`X_IN` = 1 means
X~ is asserted**. `_n` means active low on the board.

## What is wrong today

| # | Problem | Consequence |
|---|---|---|
| 1 | U1–U3 are clocked by BAPR only | The address is captured, the data word never is |
| 2 | BD driver enable is one firmware GPIO | A firmware fault leaves LOKI driving BD0–23 |
| 3 | BMCL~ only reaches a GPIO | A stuck firmware ignores master clear |
| 4 | U14's enables are firmware GPIOs | INIDENT/INGRANT leak to the next card before firmware blocks them |
| 5 | LOKI has no BMEM~ driver | A DMA master must assert BMEM~; LOKI cannot |
| 6 | Enables rely on 10 k pull-ups in reset | RP2350 pins leave reset with an internal pull-down (≥ 36 kΩ): 3.3 V × 36/46 = 2.58 V, only 0.58 V above the 2.0 V threshold |

There are no free RP2350 GPIOs, so everything below uses existing pins: GPIO26–28 (today OE_IN_0..2),
GPIO40 (OE_INT), GPIO46/47 (the two U14 enables) and the four unused outputs of U16.

## 1. Data capture

- **U1–U3: 74LVC574A → 74LVC16374** (TSSOP-48). Each chip has two independent 8-bit registers.
  Register 1 keeps the address, clocked by `BAPR_IN` as today. Register 2 takes the data, clocked
  by `DATA_CLK`.
- **`DATA_CLK` = `DSEL` ? `BDRY_IN` : `BIOXE_IN`** (one 74LVC1G157).
  - `DSEL` = 0, LOKI is a slave: the CPU's write data is latched on the BIOXE~ falling edge.
  - `DSEL` = 1, LOKI is DMA master: memory's read data is latched on the BDRY~ falling edge.
  - BAPR is never part of this clock. BDAP~ (LOKI acting as memory) is **not** supported in rev1: it
    would need a third select and is not a LOKI function.
- **`DSEL` and `BMEM_OUT`** are two of U16's spare outputs (Q5, Q4), each with a pull-down, so they
  are 0 whenever U16 is disabled. `BMEM_OUT` drives a new open-drain driver Q10 (DMG1012T) on BMEM~.
- **Read enables through a 74LVC138.** GPIO26–28 become a 3-bit code: 0–2 address bytes, 3–5 data
  bytes, 6 status buffer, 7 nothing. The pull-ups give code 7 in reset, so nothing drives DBUS.

**Why the select cannot make a false clock edge.** A 2:1 mux can only produce a rising edge on a
select change if the input it switches *to* is high. `DSEL` is written by LOKI alone, and only while
LOKI owns the bus and both `BIOXE_IN` and `BDRY_IN` read 0:

| Change | When firmware does it | State of the strobes |
|---|---|---|
| 0 → 1 | After LOKI has the grant, before it asserts BAPR~ | The CPU has given the bus away, so BIOXE~ is high; the previous cycle's BDRY~ has been released (PIO checks both pins first) |
| 1 → 0 | After LOKI released BDAP~ and saw BDRY~ go high, in the same latch write that releases BMEM~ | Both high. The CPU cannot assert BIOXE~ until it has the bus back and has run an address phase: ≥ 76 ns gap plus ≥ 25 ns address phase, against ~10 ns for the select to settle |

With both inputs low the mux output is low for either select, so there is no edge. As a second
guard, firmware always reads the data registers before it changes `DSEL`.

**Timing.** Clock path: U10 ≤ 6.4 ns + mux ≈ 5 ns. The latch needs 2 ns set-up and 2 ns hold. The CPU
holds write data until LOKI answers with BDRY~; memory holds read data until LOKI releases BDAP~.

## 2. Armed flip-flop and master clear

One half of a 74LVC74: D = 1, CLK = `ARM_CLK` (GPIO47), CLR~ = `BMCL_n` AND `ARM_EN` (GPIO46).
`BMCL_n` comes from the spare inverter in U11.

- RP2350 in reset: GPIO46 is low → the flip-flop is held cleared. No power-on guess.
- BMCL~ asserted: cleared at once, in hardware, whatever firmware is doing.
- Only firmware can set it again (raise `ARM_EN`, pulse `ARM_CLK`), and only after BMCL~ is released.
  A stuck firmware never re-arms, so the card stays off the bus. No reboot.
- BMCL~ still goes to GPIO35 as an interrupt, so firmware clears its own state.

**Not armed means, in hardware:**

| Driver | How it is switched off |
|---|---|
| BD0–23 (U4, U5) | `ARMED` is an input of the drive gate in section 3 |
| BAPR, BDRY, BINPUT, BDAP, BREQ (Q1–Q5) | U12 becomes a 74LVC540A (inverting, with output enable); OE~ = `ARMED_n`; the 100 k gate pull-downs turn the MOSFETs off |
| BINT10–13, BMEM (Q6–Q10), `DSEL`, chain wishes | U16's OE~ = `ARMED_n`; pull-downs on every U16 output |
| OUTIDENT, OUTGRANT | The chain flip-flops are held cleared, so U14 passes both chains |

U16's OE~ no longer needs its own GPIO (firmware loads the latch with 0, then arms), which frees
GPIO40.

## 3. BD drive gate

`BD_OE_n` = NOT( `ARMED` AND `FW_DRIVE` AND ( `BINACK_IN` OR `IDENT_ACT` OR `GRANT_TAKEN` ) )

- `FW_DRIVE` is the existing firmware enable (GPIO32). It stands for "LOKI is addressed": the address
  decode is in firmware, so hardware cannot know that by itself.
- `BINACK_IN`: an IOX read may only drive BD after the CPU's BINACK~. **BIOXE~ alone never opens the
  drivers** (the CPU still drives the A register on BD when BIOXE~ falls).
- `IDENT_ACT` = `IDENT_TAKEN` AND `INIDENT_IN`: LOKI is the card answering this IDENT.
- `GRANT_TAKEN`: LOKI holds the DMA grant. Firmware keeps `FW_DRIVE` off in the data phase of a
  DMA read.
- BMCL~ acts through `ARMED`.

## 4. Chain latches

The other 74LVC74 package. U14's two enables come from these flip-flops, not from GPIOs.

| Chain | D | Clock | Result |
|---|---|---|---|
| IDENT | `WANT_IDENT` (U16 Q6: LOKI has an interrupt pending) | `BAPR_IN` rising (BAPR~ leading edge) | `IDENT_TAKEN` = 1 blocks INIDENT → OUTIDENT for this cycle |
| GRANT | BREQ asserted by LOKI (the Q5 gate signal) | `BMEM_IN` rising (BMEM~ leading edge) | `GRANT_TAKEN` = 1 blocks INGRANT → OUTGRANT |

Both are cleared while not armed. Each is reloaded on its next clock edge, so a wish that arrives in
the middle of a cycle cannot cut a chain pulse short.

**IDENT level.** The latch blocks whenever LOKI has *any* interrupt pending. If the IDENT turns out
to be for a level LOKI is not interrupting on, firmware passes it on late (U16 Q7 `IDENT_HOLD` = 0
clears the flip-flop). Passing late is safe; blocking late is not. A hardware level compare is
possible but needs the facts asked for below.

## 5. Status buffer and BERROR

- A 74LVC125A on read code 6 puts `IDENT_TAKEN`, `GRANT_TAKEN`, `ARMED` and `BERR_SEEN` on DBUS0–3.
- `BERR_SEEN` is the spare flip-flop: set by `BERROR_IN` rising, cleared by GPIO40. BERROR~ is a
  ~76 ns pulse, so a latched copy is safer than sampling. GPIO3 still reads the live line.

## 6. Pull-ups

R3 and R7–R9 change from 10 k to 4.7 k: 3.3 V × 36/40.7 = 2.92 V in reset.

## Pins and parts

| Pin | Today | New |
|---|---|---|
| GPIO26–28 | OE_IN_0..2 (one per latch) | `RD_SEL0..2`, code into the 74LVC138 |
| GPIO32 | BD_OE_BUS_n | `FW_DRIVE_n`, one input of the drive gate |
| GPIO40 | OE_INT_n | `BERR_CLR_n` |
| GPIO46 | OE_DAISY_GRANT_n | `ARM_EN` |
| GPIO47 | OE_DAISY_IDENT_n | `ARM_CLK` |
| U16 Q4–Q7 | unused | `BMEM_OUT`, `DSEL`, `WANT_IDENT`, `IDENT_HOLD` |

| Change | Part |
|---|---|
| U1–U3 | 74LVC574A → 74LVC16374 (TSSOP-48) |
| U12 | 74LVC14A → 74LVC540A (SOIC-20) |
| New | 74LVC138A, 74LVC1G157, 2 × 74LVC74A, 74LVC125A, about two small gate packages, Q10 + gate pull-down, pull-downs on U16 Q4–Q7, decoupling |

That is about eight new packages on a 100 × 100 mm board that is already full. Placement has to be
checked before this is committed to; LCSC numbers are chosen from stock at capture.

## Firmware

Done 2026-11-30: (a) the control inputs are read through the inverters, 1 = asserted
(`nd_bus_gpio.c`); (b) the slave no longer asserts BDAP~ (`nd_bus_slave.c`); (h) BDRY~ is released on
the BIOXE~ rising edge, which the code already did.

Open: (c) BINPUT~ on IDENT and (g) BD16–23 wait for the answers below; (d) is solved by section 4;
(e) the ~100 ns BDRY~ delay and the rule that PIO owns every bus-facing output come with the PIO bus
engine, which has to match the final hardware; (f) clear the interrupt enable on IDENT; watchdog on.

## Questions that must be answered before capture

1. **DMA grant, edge by edge, as the 3207 does it.** Who drives BMEM~, and when, relative to BREQ~,
   INGRANT~, BAPR~, BDAP~ and BDRY~? What is on the D input and the clock of 27A/5B, and what clears
   them? Does the winning card drive BMEM~ itself during its cycle, and would that edge re-clock its
   own grant latch? When does it release BREQ~? What exactly ends the grant?
2. **IDENT, edge by edge.** Where is the level (which BD bits, valid at which edge)? How is the D
   input of 13A formed (level compare, interrupt-pending flip-flop)? Is BINACK~ asserted in an IDENT
   cycle? Which signal opens the card's BD drivers for the ident code, and when does the card assert
   and release BDRY~? Does the 3207 assert BINPUT~ in an IDENT cycle? What clears 13A?
3. **IOX read.** The card opens BD on BINACK~. Does it close BD on BIOXE~ high or on BINACK~ high?
4. **BD16–23.** What does the 3207 drive there on an IOX read and on IDENT?
5. **BMCL~.** Minimum pulse width from the software bit and at power-up. Is it asserted while only
   standby power is present?
6. **BERROR~ against BDRY~.** By how much does BERROR~ lead BDRY~ in a timeout, measured?
