# Facts and sources — ND hardware ground truth, the bench, and where the truth lives

## Verified facts

One page of facts that were each **verified against a primary source** (RTL, manual, oracle
emulator, or a real diagnostic run). Every entry says where the proof is. If you are about to
act on an ND-bus or SMD "fact" that is NOT on this page and not in the cited sources, treat it
as a guess and verify it first.

Facts are point-in-time (dated). If code and this page disagree, re-check the cited source —
then fix whichever one is wrong.

## ND-100 bus (proven against the nd-120 RTL, 2026-07)

- The bus is **active-low and inverted**. All BD capture/drive is inverted (`~`); an idle bus
  reads `0xFFFFFF`. Source: `ND_BUS_SLAVE.v` (see `docs/BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)`).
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
  There is **no CPLD** — the old controller design's "add CPLD" text is superseded (`BUS-INTERFACE-HW.md`, "IDENT: no CPLD").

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

## BENCH — the physical test bench (facts you cannot find in code)

*(Was `docs/BENCH.md`.)*

What is actually plugged in on Ronny's desk, and the rules for touching it. Point-in-time
(last confirmed 2026-08); if a port or device does not answer, ASK — do not guess.

### Project state

- **There is NO fabricated PCB. The project is in the DESIGN phase.** No "Rev A board" exists;
  never write docs or divergence banners that assume a built board.
- Real hardware on the bench: the **Olimex PICO2-BB48R** (RP2350, A2 silicon → E9 erratum
  applies) and the **Tang Nano 20K** rig. The card design connects them with dupont wires;
  nothing is on a real ND-100 backplane yet.

### USB / serial map (VID:PID is the identity — check it before touching anything)

| Device | Identity | Where | Rules |
|---|---|---|---|
| NDModulE firmware console | RP2350, VID `2e8a` PID `0009` → **COM7** | Windows | The `ndm` console. 115200, USB CDC. |
| Debug probe (CMSIS-DAP) | VID `2e8a` PID `000C` → COM8 | Windows | openocd flashing target. |
| **Tang Nano 20K rig** | FTDI FT2232, VID:PID **`0403:6010`**, usbipd busid **3-2**, serial 2025030317 | **WSL2** (`/dev/ttyUSB0` JTAG, `/dev/ttyUSB1` UART console via Ronny's picocom) | **NEVER usbipd detach/unbind/bind this device.** It is NOT an ESP32. Detaching it kills Ronny's live console session. |
| ESP32 | Espressif `303A`, or CP210x `10C4` / CH340 `1A86` bridge | varies | Confirm VID/PID before assuming any unknown serial converter is the ESP32. usbipd capture needs an **admin** PowerShell. |

### Board access rules

- **Never reset, reflash, or kill anything on the board without asking** — ask Ronny to put it
  in BOOTSEL or to disconnect his terminal first. He will say e.g. "i disconnected, you can
  reflash".
- Only one program can hold COM7. If the console does not answer, Ronny's terminal probably has
  it — ask, don't retry-loop.
- Flash = `picotool load -fx build/ndmodule.uf2` (resets + loads) or the openocd task via COM8.

### What is on the Olimex microSD card

Test disk images live on the card's FAT filesystem (e.g. floppy and 75 MB SMD images used by
`dos`, `bench`, `soak`). Before asking for files or creating new ones, list the card from the
console (`dos` → `dir`). Contents change; the console is the source of truth.

### Driving things yourself

An agent can drive the Olimex console (COM7) and the emulators without Ronny at the keyboard —
see `docs/TESTING.md (was DRIVING-THE-RIG.md)`. Ask for hands only when hardware must be physically touched
(BOOTSEL, cables, power).

## EXTERNAL-SOURCES — where the truth lives outside this repo

*(Was `docs/EXTERNAL-SOURCES.md`.)*

The map of source-of-truth locations for ND semantics. When a question is about how the real
hardware behaved, the answer is in one of these — go read it there instead of inferring.
Rule of thumb: **the RTL and the oracle emulators are the authority; prose manuals second;
never memory or inference.**

### Bus protocol (IOX / IDENT / DMA)

All in [nd-120](https://github.com/RetroCoreLabs/nd-120) (READ-ONLY for this repo's agents — see
`CLAUDE.md (was AGENT-BOUNDARIES.md)`):

- `Verilog\ND-BUS-DEVICES\BUS-IF\circuit\ND_BUS_SLAVE.v` — device/slave IOX+IDENT handshake,
  byte-verified against the real CPU RTL.
- `Verilog\ND-BUS-DEVICES\DMA\circuit\ND_DMA_MASTER.v` — DMA bus master.
- `Verilog\simDevices\NDBus.cpp` — `proccess_bif_signal()`, the C reference the slave RTL was
  ported from.
- Testbenches: `...\BUS-IF\sim\nd_bus_slave_tb.v`, `...\DMA\sim\nd_dma_master_tb.v` — this
  repo's host tests mirror their stimuli.
- `Verilog\docs\nd100-bus-dma.md` — DMA notes.
- Local write-up of the verified facts: `docs/BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)` and
  `docs/FACTS-AND-SOURCES.md (was VERIFIED-FACTS.md)`.

### Oracle emulators (behavioral reference implementations)

- **nd100x** (C): [nd100x](https://github.com/RetroCoreLabs/nd100x).
  SMD oracle = `src/devices/smd/deviceSMD.c`. This repo's `nd_smd.c` is a faithful port of it —
  when a comment and code disagree, the oracle wins.
- **RetroCore** (C#): RetroCore repo (Azure DevOps, private), `NDBusDiscControllerSMD.cs`. Second
  oracle for SMD/ECC cross-checks.

### Manuals (OCR'd, with page-level detail)

- [NDInsight `Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md) —
  THE bus manual (ch III = IOX, IV = IDENT, V = DMA).
- [NDInsight `Reference-Manuals/Devices/ND-11.013.01A EN ECC Disk Controller.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/Devices/ND-11.013.01A%20EN%20ECC%20Disk%20Controller.md) —
  ECC (single-write) SMD controller.
- `ND-11.020.01 15MHZ SMB CONTROLLER-Gandalf-OCR.pdf` (in the local sintran.com mirror, below) —
  15 MHz (flip-flop) SMD controller; has a text layer.
- DISC-TEMA test program description: ND-830005.3 EN, chapter 5 ([NDInsight](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-830005.3%20EN%20Test%20Program%20Description%20for%20ND-100-110.md)).
- **The local `mirror-sintran-com` folder** (not a git repo, not on GitHub) — a big mirror of sintran.com documentation. When a
  manual seems missing, look here before concluding it doesn't exist.
- **[NDInsight `SINTRAN/Devices/BusSignals/`](https://github.com/RetroCoreLabs/NDInsight/tree/main/SINTRAN/Devices/BusSignals)** — reference material that stays in NDInsight and is
  only referenced from here: the ND I/O System manual PDF (ND-06.016.01), photos of an ND Compact
  backplane (ND print 324409), the Olimex RP2350-PICO2-BB48 and Raspberry Pi datasheets, and a
  third-party DIN 41612 backplane KiCad design. The LOKI design docs that used to live there
  (CONTROLLER-DESIGN, SCHEMATIC-CAPTURE) are now part of the pages in `docs/`; the C connector
  reference [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) is kept there.

### Boot microcode

- Delilah microcode listing in nd-120: `nd-120-delilah-L-from-K.uc` — MASS storage load path
  (SMD boot) at :5870-5957; ALD table `ALDVC` at :9648-9697. This is where "the word counter is
  written ONCE at boot" was proven.

### Cross-repo handoffs from the Verilog agent

The nd-120 agent leaves handoff docs under [nd-120 `Verilog/docs/`](https://github.com/RetroCoreLabs/nd-120/tree/main/Verilog/docs)
(e.g. `HANDOFF-smd-controller-01-AUG.md`). When starting SMD/bus work, CHECK that folder for a
handoff addressed to this repo before re-deriving anything.

## Original controller design: references

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### References

- [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) (in NDInsight) - Complete bus signal reference
- [NDInsight `Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md) - NORD-100 I/O System reference manual (PDF copy in this repo: [`design/ND-100-IO-ND-06.016.01_NORD-100_Input_Output_System_1980.pdf`](design/ND-100-IO-ND-06.016.01_NORD-100_Input_Output_System_1980.pdf))
- [olimex/RP2350-PICO2-BB48-user-manual.pdf](olimex/RP2350-PICO2-BB48-user-manual.pdf) - Olimex BB48R user manual
- [olimex/RP-008373-DS-2-rp2350-datasheet.pdf](olimex/RP-008373-DS-2-rp2350-datasheet.pdf) - RP2350 datasheet
- Datasheets of the rev1 parts (74LVC574A, 74LVT16245B, 74LVC14A, DMG1012T, 74AHCT125, USBLC6-2SC6, SS34, SMBJ5.0A, 74LVC1G86), each named with its revision in [HARDWARE.md](HARDWARE.md), chips §1–11

---
