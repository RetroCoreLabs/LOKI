# VERIFIED-FACTS — ND hardware ground truth (with sources)

One page of facts that were each **verified against a primary source** (RTL, manual, oracle
emulator, or a real diagnostic run). Every entry says where the proof is. If you are about to
act on an ND-bus or SMD "fact" that is NOT on this page and not in the cited sources, treat it
as a guess and verify it first.

Facts are point-in-time (dated). If code and this page disagree, re-check the cited source —
then fix whichever one is wrong.

## ND-100 bus (proven against the nd-120 RTL, 2026-07)

- The bus is **active-low and inverted**. All BD capture/drive is inverted (`~`); an idle bus
  reads `0xFFFFFF`. Source: `ND_BUS_SLAVE.v` (see `docs/design/ND-100-BUS-PROTOCOL.md`).
- A cycle has **two phases: address, then data**. IDENT is its own phase (INIDENT).
- Transfer **direction comes from the address LSB**, not from /BINPUT. (This fixed a real bug
  in the old gpio decode.)
- **IDENT poll codes are octal 004 / 011 / 022 / 043** for levels 10 / 11 / 12 / 13. The value
  on BD is a *code*, not the level number, and not `& 0x3F`. Source: RTL + Ronny's doc dump
  2026-07-26.
- **DMA re-request recovery gap is a TIME (~1.4 µs), not a tick count.** Tick numbers like "32"
  are sim-clock-specific — never copy a tick count between implementations.
- **DMA read capture: latch the LAST DRIVEN bus value, do not strobe exactly at BDRY.** A
  capture one beat late reads 0 on every word.
- **/BINT 10..13 are driven via one latched line (LE_INT = GPIO3; GPIO39 until 2026-12-01** into a 4th 74LVC574),
  not four direct GPIOs. Old direct-drive text in the design docs is stale. Authority:
  `src/hal/rp2350-card/nd_bus_pins.h`.
- The IDENT decision is bounded by the **8 µs cycle**; the "100 ns window" is a soft target.
  There is **no CPLD** — `CONTROLLER-DESIGN.md`'s "add CPLD" text is superseded (README issue #1).

## SMD / ECC disk controller (proven against manuals + nd100x oracle + real diagnostics, 2026-08)

- **Max 4 drives per controller.** The control-word unit field is 3 bits, but units 4-7 do not
  exist → REJECT, don't wrap `&3`. Proof: ND-11.020 sec.1; and FILSYS-INV-Q04.BPUN run on real
  DISC-75MB-1 reported max unit 3 (Ronny, 2026-08-02).
- **Two controller generations answer the same IOX base/ident (1540/1550, 017/020):**
  - **15 MHz SMD** (ND-11.020.01 sec.2.8): word counter is a two-write HI8/LO16 **flip-flop** —
    a single write loads only the HI byte (count 0).
  - **ECC Disk Controller** (ND-11.013.01A sec.8.1): core address and word counter load in a
    **single write**, 16-bit count.
- **The boot microcode writes the word counter ONCE** (delilah MASS path, `:5909`), so booting
  only works on the single-write (ECC) card. This was the root cause of the 2026-08 SMD boot
  hang. **Default in both C and Verilog is therefore ECC / no flip-flop; 15 MHz is opt-in**
  (`nd_smd_set_controller`, RTL `HAS_WC_FLIPFLOP` parameter). Contract:
  `docs/design/SMD-CONTROLLER-TYPE-SEAM.md`.
- **There is NO SMD hardware autoload.** Boot = a plain microcode-driven M0 read of block 0 to
  memory 0 (ALD entry `21540` = mass-storage-DMA + IOX base 01540). Both oracles agree; nd100x's
  `SMD_Boot` is an emulator shortcut, not controller hardware.
- **seek_error clears on M4, M6 AND M7** (nd100x oracle `deviceSMD.c` is the authority — when a
  comment and the code disagree, the oracle wins).
- **We do NOT model physical seek timing** (real drives: 3600 RPM, ~30 ms seek, 500 ms
  seek-timeout — CDC 976x / Fujitsu Eagle class). Fast-seek model, Ronny's decision 2026-08-02,
  documented at the M4/M6/M7 site in all three codebases.

## RP2350 / board

- **RP2350-E9 erratum is present** (A2 silicon on the bench): every pull-**down** must be
  4.7 kΩ. Pull-ups unaffected.
- **PIO programs are limited to 32 instructions per PIO block** — budget PIO code accordingly.
- The board is the **Olimex PICO2-BB48R** (48 usable GPIOs) with its own local board header
  `boards/olimex_rp2350_pico2_bb48r.h`; `PICO_BOARD=pico2` would be wrong.
- Console is **USB CDC only** — GPIO0/1 carry companion-chip INT lines, UART stdio is off.

## Tang Nano 20K rig topology

- The Tang has only **34 usable header balls** — the Tang header, not the Pico's 48 pins, is
  the pin-budget constraint for the rig.
- Two distinct Tang modes: **rig mode** (Pico is the storage/controller; the Tang's onboard SD
  is NOT used) vs **standalone mode** (Tang boots from its own SD). Which SD card is "live"
  depends on the mode — check `nd120_tang20k_rig.v` / the defines before reasoning about SD.
