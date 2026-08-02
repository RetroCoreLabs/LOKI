# SMD controller-type seam: ECC (single-write) vs 15 MHz SMD (two-write flip-flop)

**Status:** C core (`nd_smd`) implemented + host-tested. RTL (`ND_SMD.v`) change is the
nd-120 side (owned there) — this note is the C↔RTL contract to keep them in lockstep.

## The finding (primary sources)

The ND-120 mass-storage **boot** microcode (`MASS:` in `nd-120-delilah-L-from-K.uc`,
lines 5870–5957) programs the disk controller and writes the **word counter (IOX N+7)
exactly ONCE** with `002000`₈ (1024), then GO/M0-read, then START at 0. This only loads a
nonzero count on a controller whose word counter is a **single 16-bit write**:

- **ECC Disk Controller** (ND-11.013.01A EN §8.1) — its own IOX examples show `LDA WC /
  IOX WC` and `IOX LCA` as **single writes**; word count range "1–2000B" (16-bit). Cards
  3018/3019 (and 3043/3044 for the 15 MHz-ECC). **Single-write, no register flip-flops.**
- **15 MHz SMD Controller** (ND-11.020.01 §2.8) — word counter "increased from 16 to 24
  bits … loaded by two successive instructions" (HI 8 first, then LO 16), a **two-write
  flip-flop**. A single boot write lands in the HI byte (`002000 & 0xFF == 0`) → count 0.

Both generations answer the **same IOX base / ident** (e.g. 1550 / ident 20; also 1540 /
017) — 1540/1550 is one slot served by either card. So the card that boots is the
**single-write (non-flip-flop)** type. The nd100x oracle agrees: `deviceSMD.c:620`
gates `LoadWordCounter` on `hasFlipFlops` (true only for `CONTR_SMD_10MHZ/15MHZ`).

## C side (implemented — `lib/NDDeviceCore`, default = no behavior change)

- New enum `nd_smd_controller` { `SMD_15MHZ` (default), `SMD_10MHZ`, `ECC_DISC`,
  `BIG_DISC` } and derived `bool has_flipflops` (true only for 10/15 MHz).
- `void nd_smd_set_controller(nd_smd*, nd_smd_controller)` — runtime setter (NOT an
  `nd_smd_init` argument: that signature is shared by firmware, host tests, AND the
  Verilator sim, so it must stay stable). `has_flipflops` is a hardware property → set at
  init / setter, **NOT** cleared by MASTER CLEAR (`smd_reset`).
- When `has_flipflops == false`, these load in a **single** write (mirroring the oracle):
  word counter (`+7`), core address (`+1`), ECC control (`+7` CWR=1); the corresponding
  **reads** return the full value each time; and **core-address bits 16-17 come from
  control-word bits 5-6** (`smd_write_control_word`). Default (15 MHz) is byte-for-byte the
  pre-existing two-write behavior, so the equivalence gate is unaffected until ECC is set.
- Tests: `test_mass_autoload_ecc` (real single `+7` boot write → 1024 words at mem 0) and
  `test_15mhz_single_write_is_zero` (default model still needs two writes).

## RTL side (contract for `ND_SMD.v` — nd-120 LLM to implement)

Chosen mechanism (Ronny): a **strap input**, not a `define or a per-instance parameter:

```verilog
module ND_SMD (
    input wire has_wc_flipflop,   // 1 = 15/10MHz SMD (two-write HI/LO flip-flop)
    ...                           // 0 = ECC/BIG-DISC (single-write registers)
);
```

Contract:
- `has_wc_flipflop == 1` ⇔ C `has_flipflops == true` (15/10 MHz). `== 0` ⇔ ECC/BIG.
- The strap governs the **same register set** as the C side: word counter, core address,
  ECC control (single vs two-write), the matching reads, and core-address bits 16-17 from
  control-word bits 5-6 when the strap is 0.
- **Equivalence gate:** drive the strap to match the C core's `nd_smd_set_controller`, and
  prove agreement for BOTH strap values. RTL is hardware truth; where RTL and C differ, the
  RTL wins and the C core is corrected.

## Open point (reconcile via the gate)

Core-address **bits 16-17 from control-word bits 5-6** on the non-flip-flop card is the
**oracle's** mechanism (`deviceSMD.c:465-468`); the ECC manual's control-word map documents
bits 7-10 (unit/marginal) but I did not find bits 5-6 explicitly assigned as address bits.
It only affects core addresses above 64 K words (never the boot, which targets address 0).
Confirm against `ND_SMD.v` / the ECC schematics and align both sides.

## Not yet done (needs a decision)

The firmware's SMD instance (`src/bus/nd_devices.c`) still constructs the default 15 MHz
model. If the board is to **boot** a guest from the SMD image, that instance must be set to
`ND_SMD_CTRL_ECC_DISC` (or made configurable). Deferred — it changes on-hardware behavior.
