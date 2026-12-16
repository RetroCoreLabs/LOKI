# LIBIOX — one identical controller library for every parent

**Analysis 2026-08-08, revised after Ronny's requirement; DECISIONS TAKEN
2026-08-08 (see the Decisions section at the end). No code changed yet.**

The library is named **libiox** — after the IOX instruction, the exact
interface every controller in it implements. ("libcontrollers" below in older
phrasing = libiox.)

Requirement (Ronny): the library must be IDENTICAL for all parents. No
"emulator loop" vs "Pico loop". If the Pico needs one-buffer-at-a-time
transfers, then nd100x does one-buffer-at-a-time too. Same file, same loop,
everywhere.

## What this decides

There is only one transfer style that every parent can run: **chunked and
resumable** — the controller moves ONE buffer (a sector/page) per step,
through services the parent provides, and never assumes an operation finishes
inside one call. The Pico physically requires it (8 µs bus budget, no malloc,
no stdio); an emulator merely tolerates it (its backends can complete a chunk
immediately). The reverse is impossible. So under the identity requirement,
**chunked style IS the library style**, and nd100x's current
whole-transfer-in-one-call device code cannot be moved as-is — every shared
controller is REWRITTEN into the common style as it moves in.

That kills the earlier "phase 1: mechanically extract everything, phase 2:
harden later" sequencing: extracting sync code that is scheduled for rewrite
is double work. The honest plan is **per-device: move-and-rewrite, one
controller at a time**, each gated by the harness before its native twin is
retired.

## Identical — precisely what is and is not

Be exact here, or the requirement silently fails later:

- **Identical (the library):** every controller's register/status/seek logic,
  its phase machine, its chunk loop, its state transitions (on-cylinder
  windows, timeout behaviour, seek-complete lifecycle - everything DISC-TEMA
  round-2 just pinned). One `.c` file per controller, compiled unchanged into
  every parent. CI in the library repo builds it with the strict flags
  (C99, -Wall -Wextra -Werror, no stdio, no malloc in the transfer path) so a
  parent-specific dependency cannot creep in.
- **Parent-specific (the services struct, by design):** HOW a chunk of ND
  memory is read/written (emulator: direct array access; Pico: the real bus),
  HOW media blocks are fetched (file on disk vs SD/FatFs), HOW delays pace
  the phases, where log lines go. This is not divergence - it is the seam.
  The parents differ in PHYSICS; the controller must not know which parent it
  is in, and with this seam it cannot.

```c
typedef struct {
    void     *ctx;
    /* memory: one CHUNK per call, never the whole transfer               */
    bool     (*mem_read)(void *ctx, uint32_t addr, uint16_t *buf, uint32_t n);
    bool     (*mem_write)(void *ctx, uint32_t addr, const uint16_t *buf, uint32_t n);
    /* media: one block per call, async completion                        */
    /* interrupt: set/clear level                                          */
    /* delay: fire a completion callback N ticks ahead                     */
    /* log: printf-style sink, may be NULL                                 */
} ndc_services;
```

The library owns a fixed per-controller chunk buffer (one ND page / sector);
chunk size is a library constant, identical everywhere.

## What chunked-in-nd100x costs (the critical look)

1. **Behaviour shift in the emulator.** Today an SMD transfer completes
   almost instantly after GO. Chunked, it spans several ticks. For the
   guests this is MORE realistic, not less - SINTRAN and DISC-TEMA poll
   status and wait for interrupts because real hardware took milliseconds.
   The DISC-TEMA round-2 findings even REQUIRE spans (the on-cylinder window
   had to be widened to 2000 ticks to be observable). Risk is not "too slow";
   the risk is subtle guest-visible timing changes - every migrated device
   must re-run its harness (DISC-TEMA, SINTRAN boot, XMSG for HDLC) before
   the native twin retires.
2. **Emulator throughput.** A 45 KW transfer at one 1 KB chunk per tick is
   ~90 ticks - nothing. If a parent wants instant, its backends may complete
   several chunks per tick; the library does not care. No real cost.
3. **Conformance depends partly on parent pacing.** The library defines the
   state TRANSITIONS; the parent's delay backend paces them. A parent with
   silly pacing can fail DISC-TEMA with a correct library. Mitigation: the
   library ships recommended pacing constants (seek window, timeout window -
   the round-2 numbers), and the harness is run PER PARENT, not once.
4. **The rewrite risk itself.** Rewriting a proven oracle device into chunked
   form is where bugs enter. Mitigation is sequencing (below) + the automated
   harness + keeping the native implementation switchable until the lib
   version has a green record. Note the register/status logic - the hard-won
   conformance part - moves over nearly verbatim; it is only the GO/transfer
   skeleton that is restructured.
5. **Process cost, permanent:** submodule pointer discipline in every parent,
   and the hard rule that behaviour fixes land in libcontrollers only - a
   local patch in a parent is a silent fork.

## Looking forward (why this shape wins later)

- A future nd110x implements one services struct and gets every controller.
- The Verilator equivalence gates and the planned simPico/DPI co-sim drive
  the SAME library file the Pico ships - the gap between "what was proven"
  and "what runs on the card" goes to zero.
- Host unit tests fake the services struct - every controller becomes
  testable without booting anything.
- HDLC (X.21/COSMOS) fits the chunked style naturally (frame at a time) if
  the card ever emulates it.
- RetroCore (C#) and the Verilog stay independent implementations, kept
  honest by the same harness scripts - unchanged by any of this.

## Migration order (per-device, move-and-rewrite)

Each device: write the chunked version in libcontrollers (seeding from
whichever existing implementation is most conformant), wire it into nd100x
behind a per-device native|lib switch, run the harness in both modes, diff,
let it soak, retire the native copy.

1. **SMD first.** The automated DISC-TEMA FUNCTION harness exists and is
   proven this week; round-2 semantics are fresh in nd100x; a chunked
   phase-machine skeleton for SMD already exists on the Pico side to seed
   the structure from. Best possible pilot for the seam.
2. **Winchester second - or first.** It is being written in BOTH nd100x and
   the Pico tree RIGHT NOW; starting it directly in libcontrollers avoids
   writing it twice and then migrating both. Argues for doing the seam
   header + Winchester greenfield in parallel with (or even before) the SMD
   pilot.
3. **Floppy third** (boot-critical, well-tested in both trees).
4. Then by card relevance. Emulator-only devices (RTC, panel, drum, CDC,
   SCSI?) migrate last or never - they can move mechanically anytime since
   ONLY parents that need the Pico style force the rewrite, and no other
   parent runs them.

## DECISIONS (Ronny, 2026-08-08)

1. **Name/repo: `libiox`**, a brand-new repo. Named after the IOX
   instruction - the interface every controller in the library answers to.
2. **Pilot: the ND-10-era CDC disk controller** proves the seam (smaller
   card, lower conformance surface), **and Winchester is BORN in libiox** -
   greenfield, chunked style, one home - ending this week's parallel
   Winchester work in the two trees. SMD and floppy migrate after the seam
   is proven.
3. **Pacing: configurable by defines/config.** Default = instant and speedy
   (backends complete chunks immediately); a delay variant is selectable for
   code that expects hardware-like delays, and the DISC-TEMA conformance
   windows (seek, timeout) always use the shipped pacing constants.
4. **Retirement: delete each native nd100x device after its libiox version
   has a green soak.** One implementation remains; the harness scripts,
   RetroCore (C#) and the RTL gates stay as the independent checks.
