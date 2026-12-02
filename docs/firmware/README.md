# NDModulE firmware — documentation

The firmware for the **RP2350** (Olimex PICO2-BB48R) card that plugs into a Norsk
Data **ND-100 / ND-110 / ND-120** backplane and emulates ND peripherals (papertape
TAPE-400, floppy DMA, SMD disk, terminal, line printer).

This folder is the single entry point for the **firmware** (the software under
`src/`). Hardware — the PCB, pin map, ND-bus signal reference, timing/power — lives
separately in `docs/design/` (`CONTROLLER-DESIGN.md`, `SCHEMATIC-CAPTURE.md`,
`ND-100-BUS-C-CONNECTOR.md`, `BUS-SCENARIOS.md`, …).

## Chapters

| # | Chapter | What it covers |
|---|---|---|
| 1 | [Architecture](01-architecture.md) | The central design idea (write-once cores + the seam), the FreeRTOS-SMP runtime (cores, tasks, the 8 µs deadline, the SPSC rings, the core-1 SRAM rule), build & flash, compile-time configuration, source layout. |
| 2 | [Bus harness](02-bus-harness.md) | How the ND-bus is driven: the `nd_bus_transport` seam with a virtual backend (inject cycles, no pins) and a gpio backend (real pins), the device-dispatch pipeline, the console injection verbs, the bring-up phases, and the RTL-equivalence tie-in. |
| 3 | [Storage, DMA & cache](03-storage-dma-cache.md) | The single shared bus master (`nd_dma_engine`) and block-I/O queue (`nd_storage_queue`), the core-1↔core-0 bridge, the multi-controller concurrency guarantees (GAP A/B/C), the PSRAM write-through block cache, and the `bench` / `soak` / `crc` integrity + performance tools. |
| 4 | [Media manager](04-media-manager.md) | `ndm_media`: mapping image files on the SD card to controller units, hot-swap, `/ndm.cfg`, the `floppy` sub-shell, and the block-IO backend the device cores read/write through. |
| 5 | [Observability](05-observability.md) | The bus debug logger (`debug` stream + `dash` dashboard), the `/log.txt` PSRAM-cached file sink, the `iolog` disk-op trace, the on-board LED activity machine, and on-chip timekeeping. |
| 6 | [Console reference](06-console-reference.md) | Every console command (root, `dos`, `debug`, `floppy`), the command-table mechanics, and the `advanced` mode that hides diagnostic/dev commands from normal users. |
| 7 | [Testing](07-testing.md) | Host unit tests (the shim that lets the *same* firmware `.c` run on the host, the full test list, the roadmap), hardware-in-the-loop (the integrity `soak`, the cache `bench`), how the PIO bus engine test works and what it does not prove (§7.7), and the first tests of that engine on hardware (§7.8). |

## Conventions used across these chapters

- **Absolute rule:** nothing under `lib/NDDeviceCore/` may include pico-sdk,
  FreeRTOS, Verilator or stdio — that single property is what lets the identical
  `.c` compile into the firmware, the Verilator gate, and the host tests. See
  chapter 1.
- Statuses are marked where they matter: **IMPLEMENTED**, **DESIGN/PLAN**,
  **SUPERSEDED**, **[ASSUMPTION]**. History is kept, not deleted — a superseded
  decision is labelled, not erased.
- ND-native radix: addresses, IOX data and ident codes are shown in **octal** to
  match the machine's manuals; LBAs and byte counts are decimal.
