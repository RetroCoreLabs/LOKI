# BENCH — the physical test bench (facts you cannot find in code)

What is actually plugged in on Ronny's desk, and the rules for touching it. Point-in-time
(last confirmed 2026-08); if a port or device does not answer, ASK — do not guess.

## Project state

- **There is NO fabricated PCB. The project is in the DESIGN phase.** No "Rev A board" exists;
  never write docs or divergence banners that assume a built board.
- Real hardware on the bench: the **Olimex PICO2-BB48R** (RP2350, A2 silicon → E9 erratum
  applies) and the **Tang Nano 20K** rig. The card design connects them with dupont wires;
  nothing is on a real ND-100 backplane yet.

## USB / serial map (VID:PID is the identity — check it before touching anything)

| Device | Identity | Where | Rules |
|---|---|---|---|
| NDModulE firmware console | RP2350, VID `2e8a` PID `0009` → **COM7** | Windows | The `ndm` console. 115200, USB CDC. |
| Debug probe (CMSIS-DAP) | VID `2e8a` PID `000C` → COM8 | Windows | openocd flashing target. |
| **Tang Nano 20K rig** | FTDI FT2232, VID:PID **`0403:6010`**, usbipd busid **3-2**, serial 2025030317 | **WSL2** (`/dev/ttyUSB0` JTAG, `/dev/ttyUSB1` UART console via Ronny's picocom) | **NEVER usbipd detach/unbind/bind this device.** It is NOT an ESP32. Detaching it kills Ronny's live console session. |
| ESP32 | Espressif `303A`, or CP210x `10C4` / CH340 `1A86` bridge | varies | Confirm VID/PID before assuming any unknown serial converter is the ESP32. usbipd capture needs an **admin** PowerShell. |

## Board access rules

- **Never reset, reflash, or kill anything on the board without asking** — ask Ronny to put it
  in BOOTSEL or to disconnect his terminal first. He will say e.g. "i disconnected, you can
  reflash".
- Only one program can hold COM7. If the console does not answer, Ronny's terminal probably has
  it — ask, don't retry-loop.
- Flash = `picotool load -fx build/ndmodule.uf2` (resets + loads) or the openocd task via COM8.

## What is on the Olimex microSD card

Test disk images live on the card's FAT filesystem (e.g. floppy and 75 MB SMD images used by
`dos`, `bench`, `soak`). Before asking for files or creating new ones, list the card from the
console (`dos` → `dir`). Contents change; the console is the source of truth.

## Driving things yourself

An agent can drive the Olimex console (COM7) and the emulators without Ronny at the keyboard —
see `docs/DRIVING-THE-RIG.md`. Ask for hands only when hardware must be physically touched
(BOOTSEL, cables, power).
