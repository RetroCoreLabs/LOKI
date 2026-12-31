# Facts and sources

## Verified facts

One page of facts that were each **verified against a primary source** (RTL, manual, oracle
emulator, or a real diagnostic run). Every entry says where the proof is. If you are about to
act on an ND-bus or SMD "fact" that is NOT on this page and not in the cited sources, treat it
as a guess and verify it first.

If code and this page disagree, re-check the cited source —
then fix whichever one is wrong.

## ND-100 bus (checked against the nd-120 Verilog)

- The bus is **active-low and inverted**. All BD capture/drive is inverted (`~`); an idle bus
  reads `0xFFFFFF`. Source: `ND_BUS_SLAVE.v` (see `docs/BUS-PROTOCOL.md`).
- A cycle has **two phases: address, then data**. IDENT is its own phase (INIDENT).
- Transfer **direction comes from the address LSB**, not from /BINPUT.
- **IDENT poll codes are octal 004 / 011 / 022 / 043** for levels 10 / 11 / 12 / 13. The value
  on BD is a *code*, not the level number, and not `& 0x3F`. Source: the
  nd-120 Verilog and ND-06.016.01.
- **DMA re-request recovery gap is a TIME (~1.4 µs), not a tick count.** Tick numbers like "32"
  are sim-clock-specific — never copy a tick count between implementations.
- **DMA read capture: latch the LAST DRIVEN bus value, do not strobe exactly at BDRY.** A
  capture one beat late reads 0 on every word.
- **/BINT 10..13 are driven via one latched line (LE_INT = GPIO3)** into a 4th 74LVC574,
  not four direct GPIOs. Authority:
  `src/hal/rp2350-card/nd_bus_pins.h`.
- The IDENT decision is bounded by the **8 µs cycle**; the "100 ns window" is a soft target.
  There is **no CPLD** (`BUS-INTERFACE-HW.md`, "IDENT: no CPLD").

## SMD / ECC disk controller (checked against the manuals, nd100x and ND's own test programs)

- **Max 4 drives per controller.** The control-word unit field is 3 bits, but units 4-7 do not
  exist → REJECT, don't wrap `&3`. Proof: ND-11.020 sec.1; and ND's program FILSYS-INV-Q04
  reports 3 as the highest unit for DISC-75MB-1.
- **Two controller generations answer the same IOX base/ident (1540/1550, 017/020):**
  - **15 MHz SMD** (ND-11.020.01 sec.2.8; card 3044 logic diagram, scan page 118): core address and word
    counter are 24 bits, loaded by **two writes** through a flip-flop. The first write of a pair already
    loads all 24 bits, with the upper 8 taken as 0.
  - **ECC Disk Controller** (ND-11.013.01A sec.8.1): core address and word counter load in a
    **single write**, 16-bit count.
- **The boot microcode writes the word counter ONCE**, with 002000 (delilah MASS path, `:5909`). Both cards
  boot: that single write loads 1024 words on either.
- **The 15 MHz card is the default**, in `nd_smd.c`, in nd100x and in `ND_SMD.v` (`HAS_WC_FLIPFLOP` = 1). The
  ECC card is chosen with `nd_smd_set_controller`. The Verilog has two switches for this
  (`HAS_WC_FLIPFLOP`, `HAS_WCNT_FLIPFLOP`), the C core one (`has_flipflops`): in a comparison of the two, set
  both of the Verilog's like the one in C.
- **There is NO SMD hardware autoload.** Boot = a plain microcode-driven M0 read of block 0 to
  memory 0 (ALD entry `21540` = mass-storage-DMA + IOX base 01540). nd100x's
  `SMD_Boot` is an emulator shortcut, not controller hardware.
- **seek_error clears on M4, M6 AND M7** (nd100x oracle `deviceSMD.c` is the authority — when a
  comment and the code disagree, the oracle wins).
- **Seeks and sectors take the time of a real drive** (CDC 976x: 3600 rpm, 6 / 30 / 55 ms), except that the
  data itself moves at once. What is left out: NDDeviceCore's
  [list of limits](https://github.com/RetroCoreLabs/NDDeviceCore/blob/main/docs/limitations.md).

## RP2350 / board

- **RP2350-E9 erratum is present** in A2 silicon, which Olimex ships: every pull-**down** must be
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

## Where the truth lives outside this repository

The map of source-of-truth locations for ND semantics. When a question is about how the real
hardware behaved, the answer is in one of these — go read it there instead of inferring.
Rule of thumb: **the RTL and the oracle emulators are the authority; prose manuals second;
never memory or inference.**

### Bus protocol (IOX / IDENT / DMA)

All in [nd-120](https://github.com/RetroCoreLabs/nd-120):

- `Verilog/ND-BUS-DEVICES/BUS-IF/circuit/ND_BUS_SLAVE.v` — device/slave IOX+IDENT handshake,
  byte-verified against the real CPU RTL.
- `Verilog/ND-BUS-DEVICES/DMA/circuit/ND_DMA_MASTER.v` — DMA bus master.
- `Verilog/simDevices/NDBus.cpp` — `proccess_bif_signal()`, the C reference the slave RTL was
  ported from.
- Testbenches: `.../BUS-IF/sim/nd_bus_slave_tb.v`, `.../DMA/sim/nd_dma_master_tb.v` — this
  repo's host tests mirror their stimuli.
- `Verilog/docs/nd100-bus-dma.md` — DMA notes.
- Write-up of the verified facts: `docs/BUS-PROTOCOL.md`.

### Oracle emulators (behavioral reference implementations)

- **nd100x** (C): [nd100x](https://github.com/RetroCoreLabs/nd100x).
  SMD oracle = `src/devices/smd/deviceSMD.c`. This repo's `nd_smd.c` is a faithful port of it —
  when a comment and code disagree, the oracle wins.
- **RetroCore** (C#): [RetroCore](https://github.com/RetroCoreLabs/RetroCore), `NDBusDiscControllerSMD.cs`. A second
  emulator to compare the SMD and ECC controllers with.

### Manuals (OCR'd, with page-level detail)

- [NDInsight `Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md) —
  THE bus manual (ch III = IOX, IV = IDENT, V = DMA).
- [NDInsight `Reference-Manuals/Devices/ND-11.013.01A EN ECC Disk Controller.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/Devices/ND-11.013.01A%20EN%20ECC%20Disk%20Controller.md) —
  ECC (single-write) SMD controller.
- `ND-11.020.01 15MHZ SMB CONTROLLER-Gandalf-OCR.pdf` (kept outside this repository) —
  15 MHz (flip-flop) SMD controller; has a text layer.
- DISC-TEMA test program description: ND-830005.3 EN, chapter 5 ([NDInsight](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-830005.3%20EN%20Test%20Program%20Description%20for%20ND-100-110.md)).
- **[NDInsight `SINTRAN/Devices/BusSignals/`](https://github.com/RetroCoreLabs/NDInsight/tree/main/SINTRAN/Devices/BusSignals)** — reference material: the ND I/O System manual PDF (ND-06.016.01), photos of an ND Compact
  backplane (ND print 324409), the Olimex RP2350-PICO2-BB48 and Raspberry Pi datasheets, and a
  third-party DIN 41612 backplane KiCad design, and the C connector
  reference [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md).

### Boot microcode

- Delilah microcode listing in nd-120: `nd-120-delilah-L-from-K.uc` — MASS storage load path
  (SMD boot) at :5870-5957; ALD table `ALDVC` at :9648-9697.

## References

- [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) (in NDInsight) - Complete bus signal reference
- [NDInsight `Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md) - NORD-100 I/O System reference manual (PDF copy in this repo: [`design/ND-100-IO-ND-06.016.01_NORD-100_Input_Output_System_1980.pdf`](design/ND-100-IO-ND-06.016.01_NORD-100_Input_Output_System_1980.pdf))
- [olimex/RP2350-PICO2-BB48-user-manual.pdf](olimex/RP2350-PICO2-BB48-user-manual.pdf) - Olimex BB48R user manual
- [olimex/RP-008373-DS-2-rp2350-datasheet.pdf](olimex/RP-008373-DS-2-rp2350-datasheet.pdf) - RP2350 datasheet
- Datasheets of the rev1 parts (74LVC574A, 74LVT16245B, 74LVC14A, DMG1012T, 74AHCT125, USBLC6-2SC6, SS34, SMBJ5.0A, 74LVC1G86), each named with its revision in [HARDWARE.md](HARDWARE.md), chips §1–11
