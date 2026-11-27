# DISC-TEMA conformance reference (SMD / ECC controller)

The ND **DISC-TEMA** disk test program is the agreed source of truth for the SMD/ECC
controller behavior. This note distils it into a bit-level conformance target for all three
implementations (nd100x oracle, the Pico `nd_smd` C core, and `ND_SMD.v`). Behaviors marked
"verify in Phase 2" still need per-line code confirmation against `nd_smd.c` before a fix.

## Sources
- **Manual:** [NDInsight `Reference-Manuals/ND-830005.3 EN Test Program
  Description for ND-100-110.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-830005.3%20EN%20Test%20Program%20Description%20for%20ND-100-110.md), **Chapter 5 "DISC-TEMA"** (lines ~2608–3862). Bit-meaning
  table at lines 3790–3809.
- **nd100x captured DISC-TEMA FUNCTION run:** [nd100x `src/devices/smd/
  deviceSMD.c`](https://github.com/RetroCoreLabs/nd100x/blob/main/src/devices/smd/deviceSMD.c) block comment **lines 1383–1594** — every "Error after ..." line is a check
  nd100x currently FAILS, i.e. a conformance gap.
- Run recipe: `nd100x --boot=floppy` → TPE Monitor → `disc` → DISC-TEMA; default disc type
  **DISC-75MB-1**; `FUNCTION` is the controller-conformance command.

## Bit-numbering convention (READ FIRST)
DISC-TEMA log strings use a **`b` suffix meaning the bit index is OCTAL**; convert octal→
decimal to index the status word. Confirmed anchors: `16b`=dec 14=on-cylinder; `13b`=dec 11
(status DMA-chan err / seek-cond seek-error); `7b`=dec 7=hardware error.

Status word (dec bits): 0 int-en, 1 err-int-en, **2 active**, **3 finished**, **4 OR-of-
errors(5..13)**, **5 illegal load**, **6 timeout**, **7 hardware error**, **8 address
mismatch**, 9 CRC, 10 compare err, 11 DMA-chan err, 12 abnormal completion, **13 disc-unit-
not-ready**, **14 on-cylinder**, 15 15MHz/ECC marker. Decodes: `040010`=on-cyl+finished
(clean); `040070`=on-cyl+illegal-load+OR+finished; `040474`=+addr-mismatch+active.

Seek-condition word: b0-7 seek-complete mask, b8-10 unit selected, **b11 seek error (cleared
only by M7 RTZ)**, b12 isSMD15MHz, b13 ECC correctable, b14 ECC parity, b15 address field.

## FUNCTION test sections (in order) — bit-level pass conditions
1. **Data-way-to-controller** — data-register write/readback round-trip.
2. **Memory Address Register** — load core addr (+1 HI/LO flip-flop), read back (+0); flip-flop resets on status read.
3. **Block Address Register** — load +3 (I: head/sector, II CWR=1: cylinder), read +6.
4. **Test-Mode** — control-word bit 3, internal DMA compare; clean status = `040010`.
5. **Status Register bits** (the core):
   - **RTZ seek (M7):** on-cylinder (b14) must drop to 0 at seek start, return to 1 on arrival. (Fail seen: "remained 1".)
   - **Illegal-load cross-check:** when illegal-load (b5)=1, abnormal-completion (b12) must be 0.
   - **Write-Format (M5) wc=0o10000:** timeout (b6) must become 1.
   - **Read from NOT-specified unit (unit 4):** hardware-error (b7) must be 1 (and not-ready b13).
   - **Read parity:** CRC (b9) must be 1. **Read/Write overrun:** DMA-chan (b11) must be 1.
   - **Units 1-3 OFF:** not-ready (b13) must stay 1.
   - **Initiate-Seek (M4):** on-cylinder (b14) must be 0 immediately after start.
   - **15MHz/ECC marker (b15):** must be 1.
6. **Operation test** — real M0/M1 read/complement/write/reread; M6 seek-complete with no prior seek must clear active (b2).
7. **Read-Seek-Condition** — b8-10 = selected unit; b0-7 = 0 when no Initiate-Seek issued; after an illegal block address, **seek-error (b11) must be 1**.

## Contested behaviors — RESOLVED by DISC-TEMA
- **ISSUE 1 (illegal load = load a register while active/b2):** the controller sets **b5
  (illegal load) + b4 (OR)** and **keeps active (b2) set** — the offending write is discarded,
  no other bit changes, b12 stays 0. `nd_smd` currently routes illegal-load through
  `smd_handle_error`, which **clears active** — **divergent, fix in Phase 2** (set b5+OR,
  discard the write, leave active). Also: b5 must be **per-operation, not latched** until
  device-clear (nd100x's sticky b5 contaminates later checks — a bug to avoid).
- **ISSUE 2 (read/operate from a not-specified unit 4-7):** must raise **hardware-error (b7)**
  and disc-unit-not-ready (b13). `nd_smd` is **correct** (rejects with `hw_error2`/b7);
  **nd100x is wrong** (wraps `unit & 0x03`, deviceSMD.c:1191, so the read succeeds and b7 stays 0).
- **ISSUE 3 (unit 4-7 wrap vs reject):** DISC-TEMA expects **REJECT** (FUNCTION premise:
  non-specified units must be OFF/nonexistent, manual line 3175). `nd_smd` correct; **fix
  nd100x (drop `& 0x03`) and `ND_SMD.v`** to match.
- **inclusive-OR bit 4:** must include b7 (since a not-present unit's b7 is an error). `nd_smd`
  includes it (correct); nd100x omits b7 from its OR (deviceSMD.c:296-301) — nd100x bug.

## Conformance gaps to fix (per implementation)

Four implementations must agree: nd100x (C oracle), **RetroCore C#
(`NDBusDiscControllerSMD.cs`)**, `nd_smd` (Pico C, ported from RetroCore), `ND_SMD.v`. The
RetroCore column is mostly **AUDIT** pending a bit-by-bit pass like the nd100x audit.
Confirmed so far: (a) RetroCore models flip-flops as **four per-register flags**
(`HAVE_{COREMEMORY,WORDCOUNTRER,MEMORYADDRESS,ECC}_FLIPFLOP`) but sets them **uniformly** per
controller — all true for SMD 10/15 MHz, all false for ECC/BIG-DISC
(`UpdateConfigForController`, lines 552-580) — so `nd_smd`'s single `has_flipflops` is
behaviorally equivalent, no split needed. (b) RetroCore's illegal-load calls `HandleError`
(line 1035) which clears active (lines 1668-1686), **identical to `nd_smd`** — both need the
ISSUE-1 keep-active fix. `nd_smd` faithfully mirrors RetroCore (its port source), so fixes
apply to **both** together.

| # | Behavior | nd100x | RetroCore C# | nd_smd (Pico) | ND_SMD.v |
|---|---|---|---|---|---|
| 1 | Unit 4-7 → reject + HW-error b7 | ✅ done | correct | correct | **FIX** |
| 2 | On-cylinder (b14) drops at seek start (M4/M7) | **FIX** | **FIX** (set on select/GO) | **FIX** | **FIX** |
| 3 | Write-Format (M5) oversized wc → timeout b6 | **FIX** | **FIX** (b6 never set) | **FIX** (b6 never set) | **FIX** |
| 4 | Read-parity → CRC b9; overrun → DMA-chan b11 | verify | **FIX** (b9/b11 enum disabled; M2 stub) | **FIX** (M2/M3 stubs) | verify |
| 5 | Illegal-load b5 per-operation (not latched); keep active | ✅ done | ✅ done | ✅ done | verify |
| 6 | Seek-error b11 set on illegal block address | ✅ done | ✅ done | ✅ done | verify |
| 7 | inclusive-OR b4 includes b7 | ✅ done | correct | correct | verify |

Also fixed in nd100x: the **multi-disk routing bug** (`disks[i].unit` uninitialized → all
transfers hit unit 0) — units 0-3 now independent. The controller models **4 drives/controller**
(ND 632; FILSYS-INV max unit 3), the 3-bit control-word field notwithstanding.
| 8 | Seek-condition unit field b8-10 = selected unit | ok | ✅ done (was line-870 precedence bug) | correct (D2) | verify |

RetroCore-only: status **bits 9/11/12 are commented out of the `StatusBits` enum** (lines
330-351) so they cannot be set — must be re-enabled before item 4. `nd_smd` is ahead of
RetroCore on items 1, 7, and 8; RetroCore is ahead of nd100x on item 1.

## Design note — item 2 seek timing (fast, not physical)

The emulated/firmware controller does NOT model the physical drive timing (CDC 976x /
Fujitsu Eagle: 3600 RPM = 16.67 ms/rev, ~30 ms avg seek, 500 ms seek-timeout). DISC-TEMA
checks the **state transition**, not the duration: on an M4 initiate-seek / M7 return-to-zero,
`on-cylinder` (b14) must be **0 while seeking** and return to **1 when positioned** (the
failures are "b14 remained 1" / "became 1 immediately"). So model a **fast seek**: drop b14
at seek start, restore it after a short delay/event — long enough that DISC-TEMA's status
poll observes the 0→1 transition, but no physical timing. Current bug (all impls): b14 is set
to 1 on unit-select / GO, so it never drops. **Open until the trace:** how DISC-TEMA detects
completion — does it issue M6 (seek-complete-search, which would set b14=1), poll a fixed
count, or wait for the seek-complete interrupt? The Verilog LLM's captured DISC-TEMA trace
will settle that; then implement (drop b14 on M4/M7, restore on the completion event).

Item 3 timeout uses the same "fast, state-not-duration" principle: an oversized M5 word count
sets timeout (b6); the threshold is ~2×sectors-per-track (one track), exact value from the
trace. Per-disk transfer max is the manual's 132000 oct (one cylinder, 75 MB) for `maxWordCount`.

**Note:** several of these are stubbed device operations (M2 read-parity, M3 compare, M5
write-format, M8 ECC) that DISC-TEMA's section 5 deliberately exercises — full conformance
needs real error injection, not just status bookkeeping. Sequence per the alignment plan:
make nd100x pass DISC-TEMA 100% (ground truth), then align `nd_smd`, then `ND_SMD.v` via the
equivalence gate.
