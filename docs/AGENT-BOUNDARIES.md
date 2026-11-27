# AGENT-BOUNDARIES — who owns what (multiple agents work these repos at once)

Several AI agents work Ronny's repos concurrently. These are the lanes. Crossing one clashes
with work in flight and has caused real damage before. Point-in-time (2026-08) — Ronny can
re-assign lanes; only an explicit handoff doc or his say-so changes them.

## The lanes

| Repo / area | Owner | This repo's agents may |
|---|---|---|
| LOKI (this repo) + `lib/NDDeviceCore` | **This repo's agent** | Edit freely (house rules below). |
| [nd-120](https://github.com/RetroCoreLabs/nd-120) — CPU core, microcode, DELILAH, PAL, MMU, Tang boot | **The Verilog agent** | READ ONLY. Never edit, **never compile any Verilog** (one-Verilator-run-at-a-time discipline; ask Ronny or the Verilog agent to run gates). |
| nd-120 carve-out: `Verilog\ND-BUS-DEVICES\SMD\circuit\ND_SMD.v`, `Verilog\SD-FAT\circuit\nd_storage_smd_adapter.v` (+ their SMD sim tbs and the `ND120_CORE.v` SMD instance lines) | **This repo's agent** (handed over 2026-08-02 via `HANDOFF-smd-controller-01-AUG.md`) | Edit, but STILL never compile. |
| [nd100x](https://github.com/RetroCoreLabs/nd100x) (C oracle emulator) | This repo's agent | Edit and build. |
| RetroCore (C#, private repo on Azure DevOps) | **Ronny** (WIP-heavy tree) | Edit + build-verify only. **Never commit there** — Ronny commits RetroCore himself. |

Compiling the RP2350 firmware and the host tests is always fine — that is C, not Verilog.

## Commit rules (all repos)

- **Never mention Claude/AI in commit messages.** No Co-Authored-By lines.
- **Stage only your own hunks.** `src/app/commands.c` and `src/bus/nd_devices.c` regularly
  carry Ronny's own uncommitted work — never `git add -A`; for a mixed file, filter the diff
  and `git apply --cached` only your hunks.
- **Never silently drop or change a bus signal, pin assignment, or default** to make something
  fit (a pin budget, a build, a test). Surface the trade-off and get a decision FIRST. This
  rule exists because 4 interrupt signals were once trimmed silently to fit a pin budget.
- **Handoffs / session notes never go in git** — they belong in the agent's own memory folder
  or scratch space, not under `docs/`.

## Equivalence-gate rule (SMD C ↔ RTL)

The RTL has TWO flip-flop knobs (`HAS_WC_FLIPFLOP`, `HAS_WCNT_FLIPFLOP`); the C core has ONE
(`has_flipflops`). Equivalence gates must drive both RTL knobs EQUAL to each other and to the C
flag. The hybrid RTL combination has no C counterpart — experiment only, never gated. Full
contract: `docs/design/SMD-CONTROLLER-TYPE-SEAM.md`.
