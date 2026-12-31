# LOKI companion link — RP2350 ↔ ESP32-S3 over SPI

**Status:** runs on the rev1 board: the link itself (9.375 MHz, no damaged frames), the ESP32's Wi-Fi set from
LOKI's console, its other settings, FTP and SFTP to the SD card, updates of both programs, and the telnet login.
HDLC traffic is host-tested only. The code is `src/link/`, build option `NDM_ENABLE_LINK` (off by default, on in the released
program).

## 1. What the link is for

The companion is a WEMOS/LOLIN S3 mini (ESP32-S3, 4 MB flash, 2 MB PSRAM) on sockets J4/J5. It is
LOKI's network side. The RP2350 keeps everything that touches the ND bus (emulated devices, SD card,
USB console); the ESP never sees the bus and the RP2350 never sees TCP.

| ESP32 job | Network side | Over the link to the RP2350 |
|---|---|---|
| **Terminal server** | telnet (port 23): login, a menu of LOKI's terminal lines, pick a free one | `CHAR_*`: plain bytes to and from an emulated character port (terminal line, printer, tape) |
| **HDLC line, TCP route** | RFC 1662 byte-stuffed HDLC over TCP, listening (port 1362) or dialling out: HDLCGW, nd100x, the RetroCore ND-100 emulator, another LOKI | `HDLC_*`: whole HDLC frames to and from the emulated HDLC controller |
| **FTP and SFTP** | ports 21 and 22: LOKI's SD card (disk images, config) | `FILE_*` |
| **Clock, status** | NTP; push events to connected clients | `CLOCK_SET`, `BUS_MASTER_CLEAR` |

**The ESP is a raw transport only.** It runs no XMSG node, no LAPB and no COSMOS: HDLC frames pass
through it untouched between TCP and the emulated controller, and terminal bytes between a telnet or
SSH client and an emulated terminal line. Each HDLC controller has its own route: listen on a port,
or dial out to a host and port. The RP2350 does not know or care which: it only moves `HDLC_FRAME`s.

## 2. Wires (LOKI rev1)

| RP2350 (Olimex) | Net | ESP32-S3 (S3 mini) | Direction | On LOKI |
|---|---|---|---|---|
| GPIO7 SPI0_TX | `SPI_MOSI` | IO11 (FSPID) | RP → ESP | direct |
| GPIO4 SPI0_RX | `SPI_MISO` | IO13 (FSPIQ) | ESP → RP | R31 470 Ω in series |
| GPIO6 SPI0_SCK | `SPI_SCK` | IO12 (FSPICLK) | RP → ESP | direct |
| GPIO5 (plain GPIO) | `SPI_CSn` | IO10 (FSPICS0) | RP → ESP | direct |
| GPIO0 | `INT_BB48R` = **REQ** | IO7 | RP → ESP | R21 4.7 k to GND |
| GPIO1 | `INT_FROM_ESP` = **RDY** | IO8 | ESP → RP | R32 470 Ω in series, R22 4.7 k to GND |
| GPIO2 | `ESP_RESET_n` | EN | RP → ESP | R30 1 k in series; Olimex 2.2 k pull-up on GPIO2 |

- IO10–IO13 are the ESP32-S3's FSPI IO-MUX pins (no GPIO matrix needed). None of IO7, IO8,
  IO10–IO13 is a strapping pin.
- REQ and RDY have pull-downs on LOKI: while either chip is in reset or booting they read 0 =
  "nothing to do", so no transfer starts by accident.
- The RP2350 is the **SPI master**; the ESP32-S3 is the slave (ESP-IDF `spi_slave`, DMA).
- Firmware names: `NDB_PIN_LINK_*`, `NDB_PIN_ESP_RESET_N` in `src/hal/rp2350-card/nd_bus_pins.h`.

## 3. SPI settings

| Setting | v1 value | Why / to check |
|---|---|---|
| Mode | SPI mode 0 (CPOL 0, CPHA 0), MSB first, 8-bit | ESP-IDF lists no DMA restriction for modes 0/2 on the S3 |
| Clock | **start at 10 MHz**, raise after measuring (target 20–40 MHz) | ESP-IDF: S3 slave up to 60 MHz. RP2350 PL022 at 150 MHz clk_peri: 75 / 37.5 / 25 / … MHz |
| CS | RP2350 drives it as a plain GPIO, low for the whole frame | the PL022 pulses its own CS between bytes in mode 0 |
| CS setup / hold | ≥ 2 µs before the first clock, ≥ 2 µs after the last | margin for the slave's DMA start; measure and shorten |
| Transfer | always exactly one frame of **512 bytes**, full duplex | ESP DMA needs word-aligned buffers and a length that is a multiple of 4 |
| DMA | both ends: RP2350 two channels paced by SPI0's DREQs, completion interrupt; ESP `spi_slave` with `SPI_DMA_CH_AUTO` and `MALLOC_CAP_DMA` buffers | the CPU only prepares and checks frames |

At 10 MHz one frame takes \(512 \times 8 / 10\,\text{MHz} \approx 410\,\mu\text{s}\) of clocking,
so at most about 1.2 MB/s each way before handshake overhead. The highest HDLC load in sight is
MEGALINK at 983 kbit/s ≈ 123 kB/s per direction (HDLCGW measured 626-byte frames at that rate over
TCP). Bandwidth is not the limit; CPU time per exchange is, hence DMA.

## 4. Handshake: who may clock, and when

The ESP-IDF slave can only answer if its transaction is queued **before** the master starts
clocking. RDY says "queued"; REQ says "the RP2350 wants a transfer".

- **REQ** (RP → ESP, level): high while the RP2350 has a frame the ESP has not acknowledged, or owes
  the ESP an acknowledgement.
- **RDY** (ESP → RP, level): the ESP queues a slave transaction and raises RDY when **it** has data,
  owes an acknowledgement, **or** sees REQ high. Raised in `post_setup_cb` (transaction loaded),
  dropped in `post_trans_cb` (transaction ended).
- **The RP2350 clocks a frame only while RDY is high.** After CS goes high it waits for RDY to go
  low (2 ms timeout → counted, then it waits for RDY high again). A stale RDY can never start a
  transfer against an unarmed slave.
- Idle link: REQ = 0, RDY = 0, no clock. Keep-alive: after 1 s with nothing sent, the RP2350
  queues a `PING`.

```
RP2350: REQ  ____/‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾‾\______________      (wants to send)
ESP32:  RDY  _________/‾‾‾‾‾‾‾\_______/‾‾‾‾‾‾‾\_______      (armed; drops after each frame)
RP2350: CSn  ‾‾‾‾‾‾‾‾‾‾‾\_____/‾‾‾‾‾‾‾‾‾\_____/‾‾‾‾‾‾      one 512-byte frame per CS-low
```

## 5. Frame (512 bytes, identical in both directions)

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 1 | `SYNC0` | 0x4C ('L') |
| 1 | 1 | `SYNC1` | 0x4B ('K') |
| 2 | 1 | `VERSION` | 0x10 = protocol 1.0 (high nibble major, low nibble minor) |
| 3 | 1 | `FLAGS` | reserved, send 0, ignore on receive |
| 4 | 1 | `SESSION` | the sender's session id, 1–255, random at every boot |
| 5 | 1 | `ACK_SESSION` | the peer session that `ACK` refers to (0 = none yet) |
| 6 | 1 | `SEQ` | 0 = no data in this frame; 1–255 = data frame number (255 wraps to 1) |
| 7 | 1 | `ACK` | last data `SEQ` received in order from `ACK_SESSION` (0 = none) |
| 8 | 2 | `LEN` | payload bytes in use, little-endian, 0–496 |
| 10 | 2 | reserved | send 0 |
| 12 | 496 | payload | zero or more messages (§6); bytes after `LEN` are 0 |
| 508 | 4 | `CRC` | CRC-32 (IEEE 802.3: reflected, poly 0xEDB88320, init and final XOR 0xFFFFFFFF) over bytes 0–507, little-endian |

The frame size is one constant on both ends (`NDM_LINK_FRAME_SIZE`). A received frame is
**dropped** (no state change, counted) if the sync bytes, the major version, `LEN` or the CRC is
wrong. Sync bytes 00 00 or FF FF mean the slave was not armed (a master-side bug), counted apart.

### Delivery: go-back-N with a window of 2

Full duplex means the acknowledgement for frame *n* can only travel in the exchange **after** *n*;
a window of two keeps the link busy.

- **Sending.** Up to 2 data frames may be unacknowledged. Each exchange sends the next unsent data
  frame; if there is none, a frame with `SEQ = 0` (it still carries `ACK`).
- **Acknowledgement is cumulative**: `ACK` = the last `SEQ` accepted in order. It counts only if
  `ACK_SESSION` equals the sender's own current `SESSION`.
- **Receiving.** A data frame is accepted only if (a) its `ACK_SESSION` is the receiver's own
  current `SESSION`, i.e. the sender has already seen this boot of the receiver, and (b) its `SEQ`
  is the next expected (1 for the first frame of a pairing). Anything else is dropped and the last
  `ACK` is sent again.
- **Retransmission.** After 3 exchanges with unacknowledged frames and no progress, the sender goes
  back to the oldest unacknowledged frame.
- **New session = the peer (re)booted.** Expect `SEQ` 1 next, drop every queued and unacknowledged
  frame, number our own frames from 1 again, tell the application (it starts again with `HELLO`).
  After both chips boot, the first exchange only swaps sessions; the `HELLO`s go in the second.
- **The same session number twice.** A chip that restarts can draw the number it had before; the peer
  would then not see the restart, and both ends would repeat for ever (seen on the rev1 board). So: if the first valid frame a chip receives after its start already carries its own
  number in `ACK_SESSION`, it takes the next number.

Host test (`test/host/test_link_proto.c`): clean link, a link with about 1 frame in 7 corrupted in
each direction, and a reboot in the middle of a stream; every message arrives exactly once, in order.

## 6. Messages

The payload holds messages back to back:

| Offset | Size | Field |
|---|---|---|
| 0 | 1 | `TYPE` |
| 1 | 1 | `TAG`: 0 = unsolicited; 1–255 = request number, echoed in the reply |
| 2 | 2 | `LEN`: data bytes, little-endian, 0–492 |
| 4 | `LEN` | data |

A message never spans two frames; larger items are split by the message group that needs it
(`HDLC_FRAME` pieces, `FILE_READ`/`FILE_WRITE` offsets). Unknown `TYPE`s are skipped by `LEN`. All
integers are little-endian; strings are not NUL-terminated (their length is what is left of `LEN`).
When the ESP fills a frame it puts **terminal bytes first**, then HDLC pieces, then file data, so a
bulk transfer never delays typing echo.

Error codes (`ERROR` message and the `status` byte of every `*_RESULT`): 0 ok, 1 unknown type,
2 bad data, 3 busy, 4 failed, 5 in use, 6 not found, 7 read-only.

### 6.1 Link

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x01 | `HELLO` | both | u8 major, u8 minor, u8 role (1 RP2350, 2 ESP32), u8 0, u16 max payload, build string. First data message after every boot and every new peer session; another major version → no other traffic |
| 0x02 | `PING` | both | u32 cookie |
| 0x03 | `PONG` | both | u32 cookie (copied) |
| 0x04 | `ERROR` | both | u8 code. Reply (same `TAG`) to a request that cannot be answered |
| 0x10 | `BUS_MASTER_CLEAR` | RP → ESP | u32 count since boot (`nd_mcl_listen()`) |
| 0x20 | `CLOCK_SET` | ESP → RP | i64 Unix seconds UTC, u8 source (1 NTP, 2 user). Sets `tk_set_calendar`; reply `ERROR` only on failure |

### 6.2 Media (unit attach/eject, same calls as the console's `floppy` shell)

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x30 | `MEDIA_LIST` | ESP → RP | u8 ctrl → `MEDIA_ENTRY`s, then `MEDIA_RESULT` |
| 0x31 | `MEDIA_ENTRY` | RP → ESP | u8 ctrl, u8 index, name |
| 0x32 | `MEDIA_STATUS` | ESP → RP | u8 ctrl, u8 unit → `MEDIA_UNIT` |
| 0x33 | `MEDIA_UNIT` | RP → ESP | u8 ctrl, u8 unit, u8 flags (bit 0 present, 1 read-only, 2 active), u32 size, name |
| 0x34 | `MEDIA_ATTACH` | ESP → RP | u8 ctrl, u8 unit, name → `MEDIA_RESULT` |
| 0x35 | `MEDIA_EJECT` | ESP → RP | u8 ctrl, u8 unit → `MEDIA_RESULT` |
| 0x3F | `MEDIA_RESULT` | RP → ESP | u8 status, u8 count |

`ctrl` = `ndm_ctrl` in `src/fs/ndm_media.h`: 0 floppy, 1 smd, 2 scsi, 3 wd.

### 6.3 Character ports (§7) - implemented, host-tested

Every emulated character controller (terminal lines, line printer, paper tape reader and punch,
later any other serial controller) offers one or more **ports**, and so does **LOKI's own console**
(the command shell). The RP2350's table today: ports 1–4 = terminal lines 1–4 (IOX 300, 310, 320,
330), port 5 = LOKI CONSOLE (`src/link/ndm_char_ports.c`). The RP2350 numbers them 1..N at
start-up from its port table; the ESP never sees controller internals. It lists the ports, opens
one by number and then moves bytes. Code: `src/link/ndm_link_char.c/.h`, test
`test/host/test_link_char.c`.

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x44 | `CHAR_LIST` | ESP → RP | – → one `CHAR_PORT` per port (same `TAG`), then `CHAR_RESULT` (status, count) |
| 0x45 | `CHAR_PORT` | RP → ESP | u8 port, u8 class, u8 unit, u8 line, u8 state, u8 caps, u16 IOX base, name (e.g. "TERM 1") |
| 0x40 | `CHAR_OPEN` | ESP → RP | u8 port, u8 flags (bit 0: take it from the USB console) → `CHAR_RESULT` (status, port): 0 ok, 5 in use, 6 not found, 2 bad data |
| 0x41 | `CHAR_CLOSE` | both | u8 port, u8 reason (0 client gone, 1 taken by the USB console, 2 port removed) |
| 0x42 | `CHAR_DATA` | both | u8 port, bytes (ESP → RP: typed by the user / tape input; RP → ESP: output of the ND) |
| 0x43 | `CHAR_CREDIT` | both | u8 port, u16 bytes: how many more `CHAR_DATA` bytes the sender of the credit will take |
| 0x46 | `CHAR_BREAK` | ESP → RP | u8 port (telnet BREAK); passed on only to a port with the BREAK capability |
| 0x4F | `CHAR_RESULT` | RP → ESP | u8 status, u8 port (OPEN) or count (LIST) |

- **class**: 1 terminal line, 2 line printer, 3 paper tape, 4 other serial, 5 LOKI console. **caps** bits: 0 input
  (ESP → ND), 1 output (ND → ESP), 2 BREAK. **state**: 0 free, 1 an ESP session, 2 the USB
  console, 3 not available.
- **Routing.** The port number is the whole address. The port table entry holds the controller's
  callbacks (`ndm_char_ops`: take a received byte, give bytes the ND sent, owner changed, BREAK)
  and the line within that controller, so one controller with several lines has several ports.
- **Owner.** One owner per port. A free port opens; a port the USB console has opens only with
  the takeover flag; a port another ESP session has answers "in use". When the USB console takes
  a port from an ESP session, the RP2350 sends `CHAR_CLOSE` reason 1. Bytes that cross a
  `CHAR_CLOSE` on the wire are dropped and counted.
- **Credit**, per port and per direction. A successful open implies the ESP's grant of 256 bytes
  to the RP2350. The RP2350's grant to the ESP starts at 0: right after the open's `CHAR_RESULT`
  it sends a `CHAR_CREDIT` with the room in the port's receive ring (32 bytes for a terminal line,
  64 for the LOKI console). The ESP sends no `CHAR_DATA` before that.
- **No second copy.** The link keeps no byte buffers of its own: received bytes go straight into
  the controller's receive ring, and the credit is exactly the room in it, given back as the ND
  reads (once a quarter of the ring is free, or at once when it is empty). A correct ESP can never
  overflow it; bytes past the credit are dropped and counted. The ND's output is taken from the
  line's 32-byte transmit ring only as far as the ESP's credit reaches; when that ring is full the
  terminal's byte stays in flight, the ND sees its transmitter busy and waits. Nothing is lost
  and nothing is allocated at run time. The ESP (2 MB PSRAM, TCP) holds the backlog for a slow
  client.
- **Each terminal line has its own request queue**, so a line held back for a slow client never
  blocks the other lines. A master clear drops a byte still held.
- Known limit: a terminal core does one request at a time, so while a line's output is held its
  keyboard input waits too (NDDeviceCore `nd_terminal.c`).
- **LOKI console port.** A second stdio channel beside the USB serial port: the shell's output
  goes to both, keys from both reach it, so LOKI can be run with no USB cable in the Olimex board.
  USB never loses it; one ESP session at a time may have it. Its output ring is 512 bytes; when a
  network client falls that far behind, console output for it is dropped and counted (USB is
  never held up).
- **Order in a frame** (RP2350): replies first, then a `CHAR_LIST` answer (continued over several
  frames when it does not fit), then closes and credits, then data, round robin over the ports so
  one busy port cannot starve the others.
- **ESP reboot** (new peer session): every port an ESP session had becomes free, the controllers
  are told, pending replies are dropped. Handle the new session before the data in the same frame.
- Wiring: the SPI link task (`ndm_link_spi.c`) passes every 0x4x message to `ndm_char_handle`,
  adds `ndm_char_fill` output to each frame before anything else, frees the ports when the ESP
  reboots, and the USB `connect n` takes a line from a network session (that session gets
  `CHAR_CLOSE` reason 1). Output is picked up when the link task runs (at least every 20 ms).
- Tests: `test/host/test_link_char.c` (messages, credit, 3 ports end to end over corrupted
  frames) and `test/host/test_term_backend.c` (held output, other lines not blocked, master
  clear, console takeover). The printer and paper tape are not in the port table.

### 6.4 HDLC (§8)

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x50 | `HDLC_FRAME` | both | u8 channel, u8 flags (bit 0 first piece, 1 last piece, 2 abort, 3 FCS was bad on the TCP line), up to 490 bytes of the frame |
| 0x51 | `HDLC_LINK` | ESP → RP | u8 channel, u8 state (0 down, 1 up), u8 route (0 off, 1 TCP server, 2 TCP client) |
| 0x52 | `HDLC_CREDIT` | both | u8 channel, u8 frames: how many more complete frames the sender of the credit will take |
| 0x53 | `HDLC_CONFIG` | – | not used: the routes are set with `CFG_RUN` (§6.10) |
| 0x5F | `HDLC_RESULT` | – | not used |

### 6.5 Files on LOKI's SD card (§9) - implemented, host-tested, run on the rev1 board

One operation at a time. A file, or a folder's list, is a stream of `FILE_DATA`; the receiving end says
with `FILE_ROOM` how far the sender may go. Every message carries the TAG of its operation; one with
another TAG is old and dropped.

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x70 | `FILE_OPEN` | ESP → RP | u8 mode (1 read, 2 write, 3 list a folder), u32 start position (reading only), path → `FILE_OPENED`, or `FILE_RESULT` with an error |
| 0x71 | `FILE_OPENED` | RP → ESP | u8 flags (bit 0 folder, 1 read-only, 2 attached as a unit), u32 size (0xFFFFFFFF = 4 GB or more), u32 time as on the card (FAT date << 16, time) |
| 0x72 | `FILE_DATA` | both | u32 position in the stream, bytes. In a list, per entry: flags, size and time as above, u8 length of the name, name |
| 0x73 | `FILE_ROOM` | both | u32 position up to which the sender may go |
| 0x74 | `FILE_CLOSE` | ESP → RP | u8: 1 = all of it was sent, keep the file; 0 = stop, throw a half written file away → `FILE_RESULT` |
| 0x75 | `FILE_STAT` | ESP → RP | path → `FILE_OPENED`, or `FILE_RESULT` with an error |
| 0x76 | `FILE_DELETE` | ESP → RP | path (a file or an empty folder) → `FILE_RESULT` |
| 0x77 | `FILE_RENAME` | ESP → RP | u8 length of the old path, old path, new path → `FILE_RESULT` |
| 0x78 | `FILE_MKDIR` | ESP → RP | path → `FILE_RESULT` |
| 0x7F | `FILE_RESULT` | RP → ESP | u8 status: 0, or an error code of `ERROR` (8 card full, 9 there already, 10 no card) |

Code: `src/link/ndm_file.c` (both ends; host test `host_ftp`), `src/link/ndm_file_fat.c` (the card; host
test `host_file_fat`, on the real FatFs with a card in memory).

### 6.6 Block devices (design, not implemented)

For a disc or tape controller whose medium lives on the network side (an image on a server
reached by the ESP) instead of LOKI's SD card. Same shape as the character group: the RP2350
numbers its **block units** (controller + unit), the ESP lists them and attaches a medium; after
that, the **controller asks** and the ESP answers. Reads and writes are in 512-byte sectors, with
an offset in sectors, and a request is split into pieces of at most 480 bytes of data.

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x80 | `BLK_LIST` | ESP → RP | – → `BLK_UNIT` per unit, then `BLK_RESULT` |
| 0x81 | `BLK_UNIT` | RP → ESP | u8 unit, u8 class (1 floppy, 2 SMD, 3 SCSI, 4 Winchester, 5 tape), u8 ctrl unit, u8 drive, u8 state, u32 sectors, name |
| 0x82 | `BLK_ATTACH` | ESP → RP | u8 unit, u8 flags (bit 0 read-only), u32 sectors, name → `BLK_RESULT` |
| 0x83 | `BLK_DETACH` | both | u8 unit |
| 0x84 | `BLK_READ` | RP → ESP | u8 unit, u32 sector, u16 count → `BLK_DATA` pieces, then `BLK_RESULT` (same `TAG`) |
| 0x85 | `BLK_DATA` | both | u8 unit, u32 byte offset within the request, bytes |
| 0x86 | `BLK_WRITE` | RP → ESP | u8 unit, u32 sector, u16 count; followed by `BLK_DATA` pieces with the same `TAG` → `BLK_RESULT` once written |
| 0x8F | `BLK_RESULT` | both | u8 status, u8 unit |

- The `TAG` ties every piece and the result to one request; several requests may be outstanding.
- The controller emulation sees the same "start a transfer, poll until done" seam it has today for
  the SD card, so a disc on the network is a different storage backend, not a different
  controller. While a request is outstanding the controller stays busy, as it does for a slow SD
  card.
- To check before building: the longest time each ND driver lets a transfer take before it
  reports an error, against a round trip over Wi-Fi (NOT MEASURED).

### 6.7 New firmware for the ESP32 - implemented, host-tested, run on the rev1 board

| Type | Name | Dir | Data |
|---|---|---|---|
| 0x90 | `FW_BEGIN` | RP → ESP | u32 size, u32 CRC-32 of the whole program. `TAG` numbers the update, 1–255 |
| 0x91 | `FW_READ` | ESP → RP | u32 offset, u32 length (≤ 4096): send me this piece |
| 0x92 | `FW_DATA` | RP → ESP | u32 offset, bytes; in order, exactly what was asked for |
| 0x93 | `FW_ABORT` | RP → ESP | – (the ESP keeps its old program) |
| 0x9F | `FW_RESULT` | ESP → RP | u8: 0 ok, 1 size, 2 flash, 3 CRC, 4 the ESP's own check refused it, 5 out of step |

- The program goes into the app slot that is not running. After `FW_RESULT` 0 has been acknowledged the
  ESP restarts into it **on trial**: it is kept once the RP2350's `HELLO` has arrived; no link within
  60 s, or a crash before that, and the old program starts again.
- The build string in the ESP's `HELLO` ends in the first 8 hex digits of the program's ELF SHA-256, the
  same bytes that stand at offset 0xB0 of the `.bin`: so LOKI can tell whether the S3 runs what is packed.
- Console: `link update` (packed in with CMake `NDM_ESP_IMAGE`), `link update sd [file]` (default
  `/loki-esp.bin`). Only an ESP that already runs a LOKI program can be updated this way.
- To pack it: run `esp32/loki-esp/build.ps1`, copy `loki-esp.ino.bin` to `build/loki-esp.bin`, configure
  with `-DNDM_ENABLE_LINK=ON -DNDM_ESP_IMAGE=build/loki-esp.bin`.
- Run on the first rev1 board: 923,664 bytes in 7.5 s and 11.5 s; a program with one
  changed bit was refused; the RP2350 taken away at 50 % left the old program running; taken away right
  after the update, the ESP went back to its old program by itself. `link update sd`: 1,439,776 bytes from the card
  in 17.4 s; refused, with the old program still running: a file that is not there, one that is not an ESP32-S3
  program, and the first 200,000 bytes of a real one.

### 6.8 The ESP32's Wi-Fi, set from LOKI's console - implemented, host-tested, run on the rev1 board

| Type | Name | Dir | Data |
|---|---|---|---|
| 0xA0 | `NET_GET` | RP → ESP | – → `NET_STATE` |
| 0xA1 | `NET_STATE` | ESP → RP | u8 state (0 no network stored, 1 joining, 2 up), u8 reason of the last failed join (ESP-IDF code, 0 none), i8 signal dBm, 4 bytes IPv4 address, network name |
| 0xA2 | `NET_SCAN` | RP → ESP | – → `NET_FOUND` per network, then `NET_RESULT` |
| 0xA3 | `NET_FOUND` | ESP → RP | i8 signal dBm, u8 flags (bit 0 asks for a password), name; strongest first, at most 24, each name once |
| 0xA4 | `NET_JOIN` | RP → ESP | u8 length of the name, name, password → `NET_RESULT` |
| 0xA5 | `NET_FORGET` | RP → ESP | – → `NET_RESULT` |
| 0xA6 | `NET_PING` | RP → ESP | name or IPv4 address, 1–63 characters → 4 × `NET_PONG`, then `NET_RESULT` |
| 0xA7 | `NET_PONG` | ESP → RP | u8 answered (1) or not (0), u16 milliseconds, 4 bytes address pinged; sent as each ping ends |
| 0xA8 | `NET_FETCH` | RP → ESP | u8 length of the address, address (`https://` only, at most 200), file on the SD card (at most 100) → `NET_PROGRESS` now and then, then `NET_RESULT` |
| 0xA9 | `NET_PROGRESS` | ESP → RP | u32 bytes on the card, u32 bytes in all (0 not known) |
| 0xAA | `NET_STOP` | RP → ESP | – ends a `NET_FETCH`, which still gets its `NET_RESULT` |
| 0xAF | `NET_RESULT` | ESP → RP | u8: 0 ok, 1 bad data, 2 busy, 3 radio or settings store failed, 4 not joined, 7 no address for that name; for a fetch also 8 no connection or a wrong certificate, 9 the server has no such file, 10 another HTTP answer, 11 ended too early, 12 SD card; u8 reason (ESP-IDF code; for 10 the HTTP code − 300; for 12 the error code of §6) |

- A new network is **tried first (15 s) and stored only once it has joined**; otherwise the stored one is
  kept and joined again. A network that is lost is joined again at once; a join gets 15 s, and after a
  failed one the ESP tries again a minute later.
- The light on the ESP board: on = on the network, or no network stored and LOKI and the ESP talk;
  slow blink = joining; fast blink = could not join; off = no network stored and LOKI not heard.
  Rules in `src/net/ndm_wifi_retry.c`, host test `host_wifi_retry`.
- The password goes one way. No message returns it, and LOKI's console neither shows nor keeps it. The
  ESP keeps it in its NVS, not encrypted.
- Console: `wifi`, `wifi scan`, `wifi join <number or name>`, `wifi forget`;
  `ping <address or name>` (4 pings, one a second, each waits 1 s for its answer).
- Run on the first rev1 board: scan, a refused join (code 15, nothing stored), a join, and after
  a restart of the ESP the network was up again by itself in 3.6 s; telnet answered on port 23 both times.
  `ping`: an address, a name, an unknown name, an address nobody has, ESC, ten in a row, and with the
  network still down after a restart: each gave the right answer.

- **Fetching a file** (`esp32/loki-esp/fetch.cpp`): the ESP gets it over HTTPS, checks the server's
  certificate and writes it to LOKI's SD card with `FILE_*`, by the same rules as FTP (§9): the ND-100
  comes first, an attached image is refused, and the file takes its name only when all of it is there.
  A fetch and an FTP user exclude each other. Console: `update` (§6.9).
- Fetched on the rev1 board: 85 bytes and 855,083 bytes from GitHub releases, the large one in 8.3 s
  with the right checksum on the card; plain `http://` and an expired certificate were refused.

### 6.9 New firmware for LOKI itself

A release on GitHub has these files:

| File | What it is |
|---|---|
| `firmware.txt` | the list: version, then size, SHA-256 and build of the two programs below |
| `loki.bin` | the program for LOKI (the RP2350) |
| `loki-esp.bin` | the program for the ESP32-S3 |
| `loki-slots.uf2`, `loki.uf2` | for the first set-up over USB |
| `LICENSES.txt` | licences of the code in the two programs |

**Once, over USB.** The flash must be divided in two places for a program, A and B
(`src/update/slots.json`). LOKI's settings, at the end of the flash, and the SD card are not touched:

```sh
picotool load -f loki-slots.uf2
picotool reboot -f -u
picotool load -f -x loki.uf2
```

Use picotool, not a copy to the USB drive: on the RP2350 A2 a file for a divided flash can be refused
that way (erratum RP2350-E10). A board without this step works as before; `update` then renews the ESP32-S3 only.

**After that, from the console.** `update check` asks GitHub, `update install` fetches and installs,
`update sd` installs files already in `/update` on the SD card. LOKI never asks GitHub by itself.

- What is already running is not installed again: the list's builds are compared with those that run.
- Both files are fetched and checked (size, SHA-256) before anything changes. Then the ESP32-S3 (§6.7),
  then LOKI. The list is not signed: it is trusted because it comes over HTTPS from this project.
- **The ND-100 comes first.** Writing the flash stops both cores for tens of milliseconds at a time, so
  LOKI refuses while the ND-100 uses it, and stops if it begins to. Stop SINTRAN first.
- The new program goes into the place that is not running. Its first sector is erased first and written
  last, so a half-written program is never started.
- LOKI restarts into it **on trial**. After 6 s with both cores running it confirms the program and
  restarts once more. If it hangs, the RP2350's own watchdog (16.7 s) starts the old program again; the
  same after a crash or a power cut.

- Run on the rev1 board: three installs, into A and into B, each confirmed after its trial, with the settings
  unchanged; a file that did not match the list was refused; a program that hangs at its start was replaced
  by the old one 23 s after the install; a restart in the middle of a trial brought the old one back. ESC stops a
  fetch. The bus loop's
  longest pass was 3.64 µs during a fetch and 3.60 µs without (no real bus pins in that build).
  A whole update from a release on GitHub, LOKI and ESP32-S3 both, went through as well.
  NOT RUN: any of this beside a real ND-100.

Code: `src/update/` (host test `host_fw_update_loki`: the list, damaged files, power lost at every step of the
writing), `src/app/update_cmd.c`. The files are made by `.github/workflows/release.yml`.

### 6.10 The ESP32's settings from LOKI's console - implemented, host-tested, run on the rev1 board

Everything about the ESP that is not the Wi-Fi itself (§6.8) is set with `network` on LOKI's console: its host name,
the telnet and FTP users, the HDLC routes, a restart, and the whole state. Nothing needs the ESP's own USB port.
One command at a time.

| Type | Name | Dir | Data |
|---|---|---|---|
| 0xB0 | `CFG_RUN` | RP → ESP | the command's words, each ended with a zero byte: at most 6 words, 240 bytes |
| 0xB1 | `CFG_TEXT` | ESP → RP | the answer as text, in pieces of up to 200 bytes, 1800 in all |
| 0xBF | `CFG_RESULT` | ESP → RP | u8 status: done, refused (the text says why), damaged request, busy |

- The words are those of the ESP's USB console (§11), and one piece of code carries them out for both:
  `esp32/loki-esp/cfg_run.cpp`. Every value is checked there; a wrong one is refused with the reason.
- A password travels in `CFG_RUN` and is wiped at both ends as soon as it was used. It is never sent back.
- The host name and the HDLC routes are stored at once and used after `network restart`; users count at once.
  The restart waits until its own answer has arrived.
- Code: `src/link/ndm_espcfg.c` (both ends, host test `host_espcfg`: longest command and answer, damaged frames,
  restarts of either chip), `src/app/network_cmd.c`.
- Run on the rev1 board: the state, a new name, one HDLC line set to listen and one to dial, both in use after
  `network restart` and off again; users added, deleted and given a new password that FTP and SFTP took at once;
  wrong line numbers, names and ports refused. No HDLC frames were sent.

Reserved: 0x60–0x6F LOKI console over the network, 0x80–0x8F block devices (§6.6), 0xE0–0xFF experiments (never in a release).

## 7. Terminal server

- The ESP listens for telnet on port 23. After login (users and PBKDF2 passwords,
  libxmsg's login code) it shows a small menu:
  - `TERMINALS`: the list from `CHAR_LIST`, e.g. `  1) TERM 1  terminal  IOX 000300  free`;
  - `CONNECT <n>`, or just `<n>`: `CHAR_OPEN`; on success raw bytes flow until **Ctrl-]** (back
    to the menu) or a disconnect, then `CHAR_CLOSE`;
  - `CONSOLE`: `CHAR_OPEN` on the LOKI CONSOLE port: LOKI's own command shell over the network, the
    same shell as on the USB serial port and at the same time (for a board with no USB cable).
    **Admin users only**, because that shell changes the configuration;
  - `PASSWORD` (change one's own), `BYE`, `HELP`.
  Optionally one TCP port per line (2300 + n) straight onto a line, without the menu.
  Code: `src/net/ndm_term_server.c`, host test `host_term_server` (login, menu, both directions
  with a stalled client, the USB console taking a line over, an RP2350 restart).
- **The RP2350 owns the lines.** The USB console's `connect` uses the same lines, so the RP2350
  answers `CHAR_OPEN` with "in use" when a line is taken, and sends `CHAR_CLOSE` (reason 1) if the
  USB console is allowed to take a line over.
- Telnet is handled on the ESP only: option negotiation (WILL ECHO, WILL SGA, BINARY), CR/NUL,
  IAC escapes removed. The RP2350 sees plain bytes. Flow control: the ESP stops reading a client's
  socket when it has no `CHAR_CREDIT` left, so TCP holds a fast typist back, not a dropped byte.
- Master clear: sessions stay connected; the ESP prints `*** ND master clear ***` to each.

## 8. HDLC

- **TCP route.** The ESP is the RFC 1662 end: `7E` flags, `7D` escape with XOR `20`, 16-bit FCS,
  as HDLCGW on USB and TCP. It listens (default port 1362, as HDLCGW's `TCP SERVER`) or dials out
  (`TCP CLIENT <host> <port>`). Peers: HDLCGW, nd100x, the RetroCore ND-100 emulator (byte-stuffed
  HDLC per its specification; exact framing to confirm), another LOKI.
- **Frames on the link** are address + control + information, **without FCS** (the TCP route checks
  and adds it). A frame longer than one message is sent in pieces:
  first piece with flag 0, last with flag 1 (a short frame is one piece with both). Abort drops a
  frame half received. A frame whose FCS failed on the TCP line is dropped and counted by default;
  with flag 3 it can be passed on so the emulated controller reports a CRC error as the real card.
- **`HDLC_LINK`** up/down (TCP connected) is what the emulated HDLC
  controller shows the ND driver as carrier / line ready.
- **`HDLC_CREDIT`**: the RP2350 grants frames as the ND has receive buffers set up in the emulated
  controller; the ESP grants as its TCP queue has room. No frame is sent without credit.
- **Configuration**: route, port and host per channel are ESP settings, set from LOKI's console with
  `network hdlc` (§6.10; also on the ESP's own). One channel per emulated HDLC controller.
- **The RP2350 end** (host-tested against the real route: `host_link_hdlc`; not run on a board):
  `src/link/ndm_link_hdlc.c` turns the messages into whole frames, `src/bus/nd_hdlc_backend.c`
  holds two frames each way per controller between core 0 and core 1. Credit is the free places
  there. The controller empties them only while the ND has its receiver running, so a stopped ND
  holds the TCP sender back and nothing is lost. While the line is down, what the controller sent
  before it saw that is dropped. A frame over 1022 bytes is more than the controller takes: dropped
  and counted. `link` shows each controller's state and counters.
- **Channel** n is the n-th `device hdlc` of LOKI's configuration, counted from 0. The firmware has
  room for two; the ESP has routes 0 to 3.
- The controller waits 500 rounds of the device loop before it looks at the next received frame, as
  nd100x does. What that means in frames per second on the board is not measured.
- Master clear resets the emulated controller; LAPB (in SINTRAN and at the far end) re-establishes
  the link by itself. The TCP connection stays.

## 9. FTP to the SD card - implemented, host-tested, run on the rev1 board

For copying disc images over Wi-Fi without opening the case. One FTP user at a time, port 21, data port
2121, **admin users only** (the same users as telnet, and like its `CONSOLE`): the card holds the
configuration too. The first user, admin, must get a new password before FTP works: with `network user password
admin` on LOKI's console, or at the first telnet login. **The
password and the files travel unencrypted**; use it on a network you trust.

- In the FTP program: passive mode, and one connection at a time (FileZilla: Site Manager, Transfer
  Settings, "Limit number of simultaneous connections" = 1). `curl` works as it is.
- Can do: list, get (also continue a broken one), put, delete, rename, make and remove folders.
  Cannot: continue a broken put, active mode.
- **The ND-100 comes first.** Core 1, which answers the bus, takes no part. On core 0 the card is used
  by a task of the lowest priority, 4 KB at a time, and before each piece it waits until the emulated
  discs have been quiet for 20 ms (with discs that are never quiet: one piece every 0.5 s).
- **An image attached to an emulated drive** cannot be written, replaced, renamed or deleted, nor can
  the folder it is in, and it cannot be read either when the ND may write to it: eject it first. This
  goes by where the card keeps the file, not by its name: a file also has a short name
  (`LONGNA~1.IMG`). The same goes for `/log.txt` while the log runs.
- An upload goes to `<name>.part` and takes the name when all of it is there; until then the old file
  stays. LOKI losing its power halfway leaves the `.part` file.
- Dates: LOKI's card code has no clock, so files LOKI writes are dated 1 June 2025.
- Code: `src/net/ndm_ftp.c` (host test `host_ftp`: login, commands, transfers with damaged frames,
  restarts, stalled and vanished programs), `esp32/loki-esp/ftp.cpp` (the sockets).
- Run on the first rev1 board, with `curl`: files of 0 bytes, 1 byte and 3 MB came back the
  same; about 200 KB/s up and 190 KB/s down; ten ways to harm an attached image were refused; 200 floppy
  reads through the emulated controller during copies were all right. The bus loop's longest pass
  was the same with and without copying (2.8 µs; no real bus pins in that build).

### SFTP: the same, encrypted - implemented, host-tested, run on the rev1 board

Port 22, for WinSCP, FileZilla, `sftp`, `scp` and the like. Admin users only, by password, one at a time, and not
at the same time as FTP or an update: the link has one file open at a time.

- **LOKI's key.** An SSH program shows a fingerprint the first time and asks if it is right. Compare it with the one
  `network` shows on LOKI's console. The key is made on the ESP's first start and kept, also through updates.
- Can do and cannot do: as FTP. A file is replaced as a whole; a broken upload cannot be continued. A program may ask
  for any place in a file when reading.
- Rights and times that a program wants to set are accepted and not kept: the card has no rights, and the date is the
  one described above. A refusal would make WinSCP report every upload as failed.
- WinSCP uploads large files under another name and renames them when all is there; `sftp` and `scp` do not. LOKI keeps the
  old file if the connection breaks, but a program that is stopped by its user may close the file properly, and
  then the part that came is the file.
- The rules above for the ND-100's turn and for attached images are the same code.
- FTPS (FTP with TLS) is not built.
- Code: `src/net/ndm_sftp.c`, version 3 of the protocol (host test `host_sftp`: transfers with requests far ahead,
  damaged frames, a full card, a card that fails, broken connections), `esp32/loki-esp/sftp.cpp` (libssh in a task of its
  own that exists only while somebody is connected).
- Run on the rev1 board with `sftp` and `scp` of OpenSSH 10: files of 0 bytes, 1 byte and 3 MB came back the same;
  3 MB took 21 s up and 19 s down, login included. An image in a drive could not be deleted, replaced, renamed or
  read. FTP during a copy got "421 The SD card is in use by SFTP or an update"; SFTP during an FTP copy was refused.
  A broken upload left the old file. The bus loop's longest pass was 3.8 µs during copies (no real bus pins in
  that build). WinSCP and FileZilla are NOT RUN.

## 10. Start-up and reset

1. Both chips boot independently; REQ and RDY rest low (pull-downs).
2. Each side picks a random `SESSION` and queues `HELLO`. The first exchange swaps sessions (the
   `HELLO`s in it are dropped as stale and queued again); the second carries both `HELLO`s.
3. The link is **up** when a `HELLO` with the same major version has arrived.
4. `ESP_RESET_n`: the RP2350 drives GPIO2 low ≥ 20 ms (the S3 mini has its own RC on EN), then
   **releases** it (input; the Olimex 2.2 k pull-up takes it high). Never driven high. v1 resets the
   ESP only on request (console), never by itself: the ESP may be being flashed over its own USB.
5. An ND master clear does not touch the link (the RP2350 does not restart): `BUS_MASTER_CLEAR`.

## 11. ESP32 firmware

- Home: **inside the LOKI repository**; libxmsg is a submodule at `lib/libxmsg`; the ESP
  uses only libhdlc's RFC 1662 coder and libxmsg's user store and login dialogue from it, no XMSG.
- Portable parts, tested on the PC (plain C11, no ESP-IDF):

  | File | What it does | Host test |
  |---|---|---|
  | `src/link/ndm_link_proto.c` | frame, CRC-32, go-back-N delivery | `host_link_proto` |
  | `src/link/ndm_char_client.c` | the ESP end of `CHAR_*`: list, open, close, data under credit, break, peer restart | `host_char_client` |
  | `src/net/ndm_telnet.c` | telnet options for the terminal server (ECHO, SGA, BINARY; others refused, no loops), IAC escapes, sub-negotiation skipped, BREAK, CR LF / CR NUL | `host_telnet` |
  | `src/net/ndm_hdlc_route.c` | RFC 1662 on TCP ↔ `HDLC_FRAME` pieces under frame credit, FCS checked and added, `HDLC_LINK` | `host_hdlc_route` |

  | `src/link/ndm_esp_link.c` | the ESP's message layer: HELLO, PING, CHAR to the terminal server and HDLC to its channel's route, terminal bytes first, RP2350 restart (the first pairing is not one) | `host_esp_link` |
  | `src/net/ndm_term_server.c` | the terminal server: login, menu, sessions onto ports, flow control (§7) | `host_term_server` |

- **The sketch: `esp32/loki-esp/`**, built with `esp32/loki-esp/build.ps1` (arduino-cli, LOLIN S3
  Mini, `CDCOnBoot=cdc`, `PartitionScheme=min_spiffs`; `-Port COMx` also uploads). One wrapper file
  per portable C source (`part_*.c`) compiles it from its one home; nothing is copied.
  - `link_spi.cpp`: SPI2 slave, RDY from the driver's setup/end callbacks, a transaction queued
    when this end has something to send or REQ is high.
  - `net.cpp`: telnet port 23 into the terminal server; per HDLC channel a listener (one peer at
    a time) or a dial-out (300 ms connect timeout, retried every 10 s).
  - `users.cpp`: users in NVS, admin/admin on a new board (must be changed at first login),
    PBKDF2 2000 rounds through mbedTLS.
  - `sftp.cpp`: SSH for SFTP (§9), with the submodule `lib/LibSSH-ESP32` (LGPL-2.1).
  - `cfg_run.cpp`: the settings commands, for LOKI's console (§6.10) and the ESP's own.
  - `console.cpp`: the ESP's own console on its USB port, not needed for setting up LOKI; it also works when the link
    does not. `STATUS`, `WIFI` (names with spaces in double quotes), `HOSTNAME`, `HDLC <ch> OFF | LISTEN <port>
    | DIAL <host> <port> | ESCAPE ALL|NONE`, `USERS`, `USER ADD|DEL|PASSWORD`, `RESTART`.
  - The four HDLC routes take 74 272 bytes of static RAM whether a channel is on or
    not (frame queues of 4 × 2048 bytes each way); the terminal server 16 744 bytes.
  - Not built: a terminal over SSH (telnet only), the one-TCP-port-per-line option.
- `spi_slave_initialize(SPI2_HOST, …)`: MOSI IO11, MISO IO13, SCLK IO12, CS IO10, mode 0,
  `queue_size = 2`, `SPI_DMA_CH_AUTO`, two 512-byte `MALLOC_CAP_DMA`, word-aligned buffers.
  `post_setup_cb` sets IO8 (RDY) high, `post_trans_cb` sets it low, both in IRAM. IO7 (REQ): rising
  edge interrupt wakes the link task. The frame/delivery core `src/link/ndm_link_proto.c` is plain
  C11 and builds unchanged in the ESP project.

## 12. Limits, and what is not measured

- The highest SPI clock that works on the board.
- HDLC over TCP against a real peer.
- An ESP that has stopped answering is not reset by the RP2350: `link reset` on the console does it.
- During `link update` the RP2350 counted 9 handshake timeouts; no frame was lost or damaged. The cause is
  not known.
