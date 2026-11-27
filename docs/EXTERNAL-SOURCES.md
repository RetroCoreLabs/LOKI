# EXTERNAL-SOURCES — where the truth lives outside this repo

The map of source-of-truth locations for ND semantics. When a question is about how the real
hardware behaved, the answer is in one of these — go read it there instead of inferring.
Rule of thumb: **the RTL and the oracle emulators are the authority; prose manuals second;
never memory or inference.**

## Bus protocol (IOX / IDENT / DMA)

All in [nd-120](https://github.com/RetroCoreLabs/nd-120) (READ-ONLY for this repo's agents — see
`docs/AGENT-BOUNDARIES.md`):

- `Verilog\ND-BUS-DEVICES\BUS-IF\circuit\ND_BUS_SLAVE.v` — device/slave IOX+IDENT handshake,
  byte-verified against the real CPU RTL.
- `Verilog\ND-BUS-DEVICES\DMA\circuit\ND_DMA_MASTER.v` — DMA bus master.
- `Verilog\simDevices\NDBus.cpp` — `proccess_bif_signal()`, the C reference the slave RTL was
  ported from.
- Testbenches: `...\BUS-IF\sim\nd_bus_slave_tb.v`, `...\DMA\sim\nd_dma_master_tb.v` — this
  repo's host tests mirror their stimuli.
- `Verilog\docs\nd100-bus-dma.md` — DMA notes.
- Local write-up of the verified facts: `docs/design/ND-100-BUS-PROTOCOL.md` and
  `docs/VERIFIED-FACTS.md`.

## Oracle emulators (behavioral reference implementations)

- **nd100x** (C): [nd100x](https://github.com/RetroCoreLabs/nd100x).
  SMD oracle = `src/devices/smd/deviceSMD.c`. This repo's `nd_smd.c` is a faithful port of it —
  when a comment and code disagree, the oracle wins.
- **RetroCore** (C#): RetroCore repo (Azure DevOps, private), `NDBusDiscControllerSMD.cs`. Second
  oracle for SMD/ECC cross-checks.

## Manuals (OCR'd, with page-level detail)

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
  (CONTROLLER-DESIGN, SCHEMATIC-CAPTURE, ND-100-BUS-C-CONNECTOR) are now only in `docs/design/`.

## Boot microcode

- Delilah microcode listing in nd-120: `nd-120-delilah-L-from-K.uc` — MASS storage load path
  (SMD boot) at :5870-5957; ALD table `ALDVC` at :9648-9697. This is where "the word counter is
  written ONCE at boot" was proven.

## Cross-repo handoffs from the Verilog agent

The nd-120 agent leaves handoff docs under [nd-120 `Verilog/docs/`](https://github.com/RetroCoreLabs/nd-120/tree/main/Verilog/docs)
(e.g. `HANDOFF-smd-controller-01-AUG.md`). When starting SMD/bus work, CHECK that folder for a
handoff addressed to this repo before re-deriving anything.
