# Observability

*(Contains the former `docs/design/BUS-DEBUG-LOGGER.md` (removed; in git history). Status: the event pipe, `debug` stream,
`dash` dashboard, `/log.txt` sink, timekeeping, `iolog` and the LED machine are all
IMPLEMENTED and live; the ESP32 clock-sync hook and `log.txt` rotation remain design.)*

Observe the ND-bus interface and disk activity from the USB serial terminal, with
zero cost on the bus path when off.

Two hard requirements:
1. **Compile-time enable/disable** (`NDM_ENABLE_DEBUG`) — when off, zero code and
   zero cost on the bus path.
2. **Activation-gated at runtime** — even when compiled in, core 1 does the extra
   work only while the core-0 (USB) side has switched logging on (`g_dbg_active`).

## 5.1 Architecture (data flow)

```
   CORE 1 (pinned bus-loop task)                 CORE 0 (FreeRTOS)
  ┌───────────────────────────────┐  SPSC ring  ┌──────────────────────────────────┐
  │ bus HAL / device tick          │──(SRAM)────▶│ dbg_consumer task                 │
  │   NDM_DBG_EMIT(type,dev,pl)    │  fixed-size │  drain → fold into ONE            │
  │   • wait-free                  │  events     │  ndm_dbg_state (latest values);   │
  │   • gated by g_dbg_active      │             │  sinks: USB stream (debug),       │
  │   • drops++ if full (no block) │             │  VT/ANSI dash, PSRAM→/log.txt     │
  └───────────────────────────────┘             └──────────────────────────────────┘
             ▲  g_dbg_active (1 word) ◀──────────────────── set by core 0 (activation gate)
```

- **One writer** (core 1), **one reader** (core 0). Core-1 emits cross to core 0
  over the lock-free SPSC ring; core-0 emits (e.g. injected scenarios, the `iolog`
  bridge) use a local pico `queue_t` (single-core, spinlock-safe for multiple
  core-0 producers). `ndm_dbg_emit` routes by `get_core_num()`.
- **Overflow policy:** if the ring is full the producer bumps a `dropped` counter
  and returns immediately (NEVER blocks). The consumer surfaces "⟨N dropped⟩".
- **Activation gate** `g_dbg_active` is a single word core 0 sets; core 1's emit is
  `if (!g_dbg_active) return;` first, so an idle build pays one predictable-branch
  load per event. It follows the FULL-trace intent (a live view or `log on`) — NOT
  the file merely being open (so `iolog` alone does not wake the bus-event firehose).

## 5.2 The message model — a device-tagged, fixed-size envelope (24 bytes)

Every message carries device identity at the top level so the receiver can filter
("show only SMD unit 0") without decoding the payload.

```c
typedef enum { NDM_MSG_ADDR_LATCH = 1, NDM_MSG_DATA_READ, NDM_MSG_DATA_WRITE,
    NDM_MSG_PIN_CHANGE, NDM_MSG_IRQ_CHANGE, NDM_MSG_IDENT, NDM_MSG_DEV_EVENT,
    NDM_MSG_MARK, NDM_MSG_IO_OP } ndm_msg_type;

typedef enum { NDM_DEV_BUS = 0, NDM_DEV_FLOPPY, NDM_DEV_SMD, NDM_DEV_SCSI,
    NDM_DEV_TERMINAL, NDM_DEV_LINEPRINTER, NDM_DEV_TAPE, NDM_DEV_HDLC,
    NDM_DEV_ETHERNET, NDM_DEV_RTC, NDM_DEV_WINCHESTER, NDM_DEV_COUNT } ndm_dev_class;

enum { NDM_F_WRITE = 1<<0, NDM_F_ERROR = 1<<1 };

typedef struct {
    uint64_t ts_us;      /* time_us_64() at emit (wall clock applied on core 0) */
    uint32_t seq;        /* monotonic per-emit counter (gap/order detection) */
    uint8_t  msg_type;   /* ndm_msg_type  ┐ TOP-LEVEL, filterable */
    uint8_t  dev_type;   /* ndm_dev_class │ */
    uint8_t  dev_unit;   /* thumbwheel    │ */
    uint8_t  flags;      /* NDM_F_*       ┘ */
    uint32_t payload;    /* packed per msg_type (below) */
} ndm_msg;               /* 24 bytes, POD, trivially copyable */
```

Payload packing (kept in lockstep with the body formatter `src/dbg/ndm_dbg_fmt.c`,
host-tested by `host_dbg_fmt`):

| msg_type | payload |
|---|---|
| ADDR_LATCH | addr (24-bit); direction in flags |
| DATA_READ / DATA_WRITE | data (16-bit) |
| PIN_CHANGE | state(low16) \| changed(high16) |
| IRQ_CHANGE | sum(low8) \| level(bits 8-15) |
| IDENT | code(low16) \| level(bits 16-23) |
| DEV_EVENT | code \| a<<8 \| b<<16 \| c<<24 |
| MARK | four packed chars |
| **IO_OP** | **lba(bits 11-31, 21 bits) \| words(bits 0-10, 11 bits)**; dev_type = controller class, dev_unit = drive, flags: WRITE / ERROR |

Timestamp is captured on core 1 as monotonic µs (`time_us_64()`); wall-clock is
applied on core 0 at render. Octal radix for ND addresses/data/ident. Colour lives
nowhere in the message — the receiver colours by theme.

**Ring:** pico `queue_t` (`pico_util`), `NDM_DBG_RING_LEN` entries (default 512, CMake
override). Core 1 uses non-blocking `queue_try_add` (full → `dropped++`, never
stalls); core 0 drains with `queue_try_remove`.

## 5.3 Console surface

### `debug` — a sub-shell (mode), like `dos`
`debug` enters `debug>` (via `console_enter_mode`); `exit` leaves. Inside:
`filter [dev] [unit] [msg] | clear`, `filters`, `state` (the folded `ndm_dbg_state`:
phase, irq sum, last addr/data/ident), `dump` (stream matching events; any key
returns), `dash` (the colour dashboard), `test [n]` (inject synthetic events),
`colour on|off`, `logpins on|off`, `theme [reload|show]`, and the injection /
device-driver verbs (`iox`, `ident`, `mem`, `set`, `int`, `dma`, `clear`,
`floppytest`, `smdtest`, `smdwrite`, `stress`) — see chapter 6. Both `debug` and
`dash` read the SAME `ndm_dbg_state`; the two commands are just two renderings.
A stream line carries the device tag: `+3.142197  SMD /0  LATCH  0154000 R`.

### `dash` — ANSI colour dashboard
Enters a console mode owning the screen: a fixed header (bus phase, pin state,
summed interrupt state across devices, last latched addr/data/ident) redrawn on
change, plus a scrolling event log. `ESC[<top>;<bot>r` scroll region, SGR colour by
role, ~10 Hz repaint on change + ~4 Hz clock tick. Exit on a key.

### Colour theme (`/debug.cfg`)
Colours are semantic roles (`pin_hi`, `pin_lo`, `error`, `addr`, `data`, `irq`, and
one per device class) → ANSI SGR. `colour on|off`, `theme reload|show`. A
`/debug.cfg` on the SD card (`role = sgr-number`) overrides the built-in defaults at
boot or via `theme`. Termcap was rejected — one known terminal, so a role→SGR file
gives the same result at a fraction of the code.

## 5.4 The `/log.txt` file sink (`src/dbg/ndm_dbglog.c`)

An ALWAYS-CAPTURE sink independent of the interactive views: when on, every rendered
event is appended (a timestamped, device-tagged, fully-dated text line) to
`/log.txt`. A **PSRAM ring** (128 KiB, `__uninitialized_psram`; small SRAM fallback
without PSRAM) sits between the debug consumer and FatFs so an SD write stall
(ms-scale block erase) never back-pressures the SRAM event ring — the consumer copies
each formatted line into the big ring, and a **separate low-priority flush task**
drains it to the card in batches. SPSC: exactly one writer (the debug consumer task)
and one reader (the flush task). A burst is absorbed by the ring; only a sustained
overrun drops, and that is counted and reported. `log on|off | status`.

## 5.5 `iolog` — the disk-op trace

**One line per resolved disk block op** (floppy/SMD read or write), separate from the
full bus stream, driven from the core-0 bridge (`nd_core1_bridge_service`) — the
single funnel every controller's SD I/O crosses — so it costs the core-1 8 µs
deadline nothing and needs no NDDeviceCore change. Emits `NDM_MSG_IO_OP` (§5.2). The
bridge sees only a byte position, so the LBA is reconstructed per controller from the
drivers' own rules (SMD 1024 B/sector; floppy 512 vs 1024 by image size, matching
`nd_floppy_dma.c read_format_bits`).

Rendered e.g. `SMD /0  IO  RD lba=1234 n=512w`. Two independent sinks share
`/log.txt`:

| Command | Sink | Notes |
|---|---|---|
| `iolog on` / `off` | **file** `/log.txt` | ONLY the op rows — none of the bus firehose (independent of the full `log`). |
| `iolog con on` / `off` | **console**, live | idle-drained, CDC-gated ring (below). |
| `iolog` | — | status: file/console state + rows dropped to a full ring. |

**Console echo = idle-drained, CDC-gated, bounded ring.** The consumer never prints
the row itself (that could block on a busy CDC); it drops the `ndm_msg` into a fixed
**64-entry SPSC ring** (~1.5 KiB, allocated once). A dedicated **lowest-priority**
drain task (`tskIDLE_PRIORITY`, pinned core 0) prints a row only when core 0 is
otherwise idle AND USB-CDC is connected with room for the whole line
(`tud_cdc_connected` + `tud_cdc_write_available`). Otherwise the row **waits** in the
ring — no blocking, no priority inversion of the interactive console. The ONLY drop
point is a full ring (counted, shown in `iolog` status) — memory stays flat no matter
how hard the disks are hammered. (Adds `pico_stdio_usb` to `ndmodule_core` so the
CDC-ready calls resolve.)

## 5.6 On-board LED — keepalive / I/O-activity machine (`src/app/ndm_led.c`)

The single user LED (GPIO25, "User_Led", `PICO_DEFAULT_LED_PIN`) runs a small state
machine on a low-priority core-0 task, controlled by the root `led` command:

| Mode | Behaviour |
|---|---|
| `auto` (default) | Steady **keepalive** blink (500 ms) until the FIRST disk block op, then **I/O-activity** — LED lit ~120 ms per read/write, each op EXTENDING the lit window so heavy I/O reads near-solid and a lone op is a clear flash. Falls back to keepalive after **30 s** with no I/O. A reset always starts in keepalive. |
| `keepalive` (alias `blink`) | force the steady heartbeat |
| `io` | force pure I/O-activity indication |
| `on` / `off` | force solid on / off |

Bare `led` prints the mode + whether it is presently showing I/O. Mode is **not
persisted** — a reset returns to `auto`. The activity signal is the storage bridge's
monotonic `nd_core1_bridge_io_count()` (every block op, independent of `iolog`), so
the LED reflects real disk activity whether or not any trace is on, and the bridge
stays ignorant of the LED (the LED module polls the counter).

## 5.7 Timekeeping (`src/app/timekeep.c`)

RP2350 has **no legacy RTC**; time is kept on the **AON timer** (POWMAN,
`pico_aon_timer`, SDK 2.3.0 calendar API). `tk_set_calendar()` is the single setter
that both `settime` and a future ESP32 clock-sync call. Commands: `date` / `time`
(display-only, or "clock not set"), `settime YYYY-MM-DD HH:MM:SS`. Until set, log
lines fall back to `+<µs-since-boot>` relative stamps (clearly marked). Render: each
event's `ts_us` → wall clock = `epoch + (ts_us − ref_us)`; µs precision from `ts_us`,
calendar from the AON timer. POWMAN retention across a full power-off needs external
backup (not fitted).

**Future:** an ESP32 over SPI gets time from NTP and pushes `MSG_CLOCK_SET
{unix_seconds, nanos, source}` to the Pico, applied exactly as `settime` does — one
code path.
