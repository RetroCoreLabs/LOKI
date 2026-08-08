# DRIVING-THE-RIG — how an agent runs things WITHOUT asking Ronny

Ronny's standing complaint: "you dont need me, you can talk to the board." Ask for hands only
for physical actions (BOOTSEL, cables, power, holding a terminal open). Everything below an
agent can and should do itself. Recipes here were used successfully in real sessions (dated);
if one stops working, debug it — don't fall back to asking Ronny to type for you.

## Build + flash from the CLI (no VS Code needed)

```powershell
# ARM firmware (throwaway build dir; the user's own build/ is theirs)
& "$env:USERPROFILE/.pico-sdk/cmake/v3.28.6/bin/cmake.exe" -S . -B build-arm -G Ninja `
    -DCMAKE_MAKE_PROGRAM="$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe"
& "$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe" -C build-arm     # -> build-arm/ndmodule.uf2

# Flash (ONLY after Ronny has released the board/console)
picotool load -fx build-arm/ndmodule.uf2
```

Host tests: see CLAUDE.md (NDDeviceCore ctest + `test/host` ctest, `TB_RESULT: PASS` gated).

## The Olimex console (COM7)

The `ndm` console on COM7 is fully scriptable over serial — HIL stress runs (thousands of
`floppytest` / `mem write` commands), `bench`, `soak`, `crc`, `iolog` were all driven this way
in the 2026-07/08 sessions. Practical notes:

- Only one holder of COM7 at a time — if it doesn't answer, Ronny's terminal has it; ask him to
  disconnect (he'll say "i disconnected"), never force it.
- Diagnostic commands are behind `advanced on` (off by default; reset turns it off again).
- Big transfers: raw media reads run ~0.7 MB/s — a whole-file CRC of the 75 MB SMD image takes
  ~100 s per pass; size timeouts accordingly.
- Sustained rapid scripted output can stall USB CDC — pace commands rather than firehosing.

## Driving nd100x headless (the DISC-TEMA harness, verified 2026-08-02)

nd100x has a `--pipe` mode (stdin keyboard, unbuffered stdout) that reaches Terminal 1 — the
TPE console, which the telnet server does NOT expose. Verified recipe (bash):

```bash
cd /e/Dev/Emulators/ND/nd100x   # or E:\Dev\Emulators\ND\nd100x from PowerShell
( sleep 11; printf 'disc\r'; sleep 3; printf 'FUNCTION\r'; sleep 2; printf 'DISC-75MB-1\r'; \
  sleep 2; printf '0\r'; sleep 2; printf 'YES\r'; sleep 50 ) | timeout 78 \
  ./build/bin/nd100x.exe --pipe --boot=floppy --smd0=test0.img 2>&1 | tr -d '\000'
```

- Boots the floppy image (TPE Monitor + DISC-TEMA J02); `disc` loads DISC-TEMA; `FUNCTION`
  prompts Disc name → Unit (octal) → spare-track warning (YES).
- For a clean unit-0 run attach ONLY `--smd0` (other units attached give spurious "Unit n
  ready" errors).
- Dead ends already tried — don't repeat them: plain stdin without `--pipe`, the telnet server
  (secondary terminals only), and the retrocore MCP `cli_run` for this purpose (hung).

## SINTRAN / RetroCore machines

Use the **retroterm MCP** (`terminal_open` → `terminal_send`/`terminal_waitfor`/
`terminal_readscreen`) — never hand-roll TCP/telnet. `terminal_connlist` already has the
machines (D100, D102, 5000 CPU, OPCOM...). Session IDs persist across calls; open once. On a
fresh SINTRAN connection send ESC first; log in with ONE send: `SYSTEM\r\r`.

## Verilog gates

You do NOT run these — ask Ronny or the Verilog agent (see `docs/AGENT-BOUNDARIES.md`).
Name the exact targets when asking, e.g. `make test-smd test-smd-iox test-smd-p2 test-smd-ecc`.
