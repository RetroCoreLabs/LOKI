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

## RTL side (IMPLEMENTED in `ND_SMD.v` — this SMD/oracle session now owns that file)

**Implemented as a module PARAMETER, DEFAULT 0 (no flip-flop = the card that boots):**

```verilog
module ND_SMD #(
    ...
    parameter HAS_WC_FLIPFLOP = 0   // 0 = ECC/BIG-DISC (single-write) - DEFAULT
) (...);                            // 1 = 15/10MHz SMD (two-write HI/LO flip-flop)
```

Default is **0 (single-write ECC)** because that is the card that BOOTS the SMD image with
no define — the mass-storage microcode writes the word counter ONCE with `002000`, which
loads 1024 only on a single-write card. The 15 MHz two-write card is the **opt-in**: set
`HAS_WC_FLIPFLOP(1)`. A parameter (not an `input wire`) so the choice is explicit and
constant-foldable; an unwired input would float to Z and read as 0 anyway.

The three existing flip-flop unit testbenches (`nd_smd_tb`, `nd_smd_iox_tb`, `nd_smd_p2_tb`)
now pin `.HAS_WC_FLIPFLOP(1)` explicitly — they exercise the two-write HI/LO load/readback.
A new `nd_smd_ecc_tb` (gate `test-smd-ecc`) covers the default single-write path, including
the boot primitive (a single `+7` write of `002000` → 1024).

Contract (unchanged in meaning):
- `HAS_WC_FLIPFLOP == 1` ⇔ C `has_flipflops == true` (15/10 MHz). `== 0` ⇔ ECC/BIG.
- The strap governs the **same register set** as the C side: word counter (`+7`), core
  address (`+1`), ECC control (`+7` CWR=1) — single vs two-write; the matching `+0` reads;
  and core-address bits 16-17 from control-word bits 5-6 when the strap is 0.
- **Equivalence gate:** set `HAS_WC_FLIPFLOP` to match the C core's `nd_smd_set_controller`,
  and prove agreement for BOTH values. RTL is hardware truth; where RTL and C differ, the
  RTL wins and the C core is corrected.

### RTL split the strap into TWO knobs (contract note for the equivalence gate)

The boot hang was root-caused to exactly this axis: the mass-storage microcode writes the
word counter **once**, but a 15 MHz card needs **two** writes (HI then LO), so it loaded a
zero count → zero-length boot → hang. The single-write (ECC) card loads the full 1024 and
boots. That is why the default is now no-flip-flop in BOTH C and Verilog.

While reconciling this, the RTL (`ND_SMD.v`) grew a **second** knob, so it now has two:
- `HAS_WC_FLIPFLOP` — governs the **core address** (`+1`) load/read AND the card-id
  discriminator bit (seek-condition b12, ECC-pattern b14).
- `HAS_WCNT_FLIPFLOP` — governs the **word counter** (`+7`) load/read. Default
  `= HAS_WC_FLIPFLOP`, overridable only via `-DND120_SMD_WCNT_SINGLE` (`ND120_CORE`'s
  `SMD_WCNT_FLIPFLOP`).

The C core (`nd_smd`) has a **single** `has_flipflops` covering both registers. So:
- **Shipping / default configs stay aligned** — both RTL knobs default to the same value,
  which equals the C `has_flipflops` (0 = ECC).
- The RTL can represent a **hybrid** the C core cannot (core-address flip-flop ON, word-counter
  single-write). Per the Verilog author this hybrid is an **experiment only, never shipped** —
  the PROM microcode listing showed the boot device is simply a single-access card.
- **Equivalence-gate rule:** drive the two RTL knobs **equal** to each other and to the C
  `has_flipflops`. Do NOT gate the hybrid against C — it has no C counterpart by design. If we
  ever decide the hybrid is real, the C core must grow a second field to match.

**Booting the SMD image needs no edit now** — a plain build defaults to the single-write
card. `ND120_CORE.v` exposes a top-level `SMD_HAS_FLIPFLOP` (default 0, `-DND120_SMD_15MHZ`
→ 1) that it passes to the instance. NB: the C firmware side (`src/bus/nd_devices.c`) still
constructs the default 15 MHz model, so to boot on the RP2350 that instance must call
`nd_smd_set_controller(..., ND_SMD_CTRL_ECC_DISC)` — deferred (it changes on-hardware
behavior), see "Not yet done" below.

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
