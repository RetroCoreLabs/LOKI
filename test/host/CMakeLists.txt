# NDModulE HOST unit tests
#
# A SEPARATE CMake project from the firmware - it builds with the HOST
# compiler (gcc/clang/MSVC), NOT the pico cross-toolchain. Same idea as
# lib/NDDeviceCore's own test build: firmware .c that is pure logic behind a
# thin hardware seam is lifted onto the host and run under CTest, gated on the
# nd-120 "TB_RESULT: PASS" convention (a silent test can fail silently).
#
# How the SAME firmware source compiles here with no #ifdef: the shim/ dir is
# prepended to the include path so the handful of pico-sdk headers these files
# pull in (<hardware/sync.h> for __dmb, <pico/time.h> for time_us_64) resolve
# to host stand-ins (shim/hardware/sync.h, shim/pico/time.h). The real pico-sdk
# headers are NOT on this path, so firmware builds are unaffected - this tree is
# invisible to the firmware CMakeLists.
#
# Build + run (from the repo root):
#   cmake -S test/host -B build-host
#   cmake --build build-host
#   ctest --test-dir build-host --output-on-failure
#
# See docs/TESTING.md 7.4 for how to add a file.

cmake_minimum_required(VERSION 3.13)
project(NDModulE_HostTests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

enable_testing()

set(REPO_ROOT   ${CMAKE_CURRENT_LIST_DIR}/../..)
set(NDCORE      ${REPO_ROOT}/lib/NDDeviceCore)
set(SRC_BUS     ${REPO_ROOT}/src/bus)

# The portable device cores - the genuine library, built exactly as the
# firmware and the Verilator gate build it (its own tests stay off; we add ours).
set(NDDEVICECORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
add_subdirectory(${NDCORE} NDDeviceCore)

# Include search order: shim FIRST (so <hardware/sync.h> / <pico/time.h> hit our
# stand-ins), then the core's public headers, the firmware's bus headers, and
# this dir (td_test.h).
set(NDM_HOST_INCLUDES
    ${CMAKE_CURRENT_LIST_DIR}/shim
    ${NDCORE}/include
    ${SRC_BUS}
    ${REPO_ROOT}/src/config
    ${CMAKE_CURRENT_LIST_DIR}
)

if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -g -O1)
endif()

# The lock between the two cores: everything that has a DMA hal or a device needs it.
add_library(ndm_dev_lock STATIC ${SRC_BUS}/nd_dev_lock.c)
target_include_directories(ndm_dev_lock PRIVATE ${NDM_HOST_INCLUDES})

# --- helper: one test executable + its CTest case, verdict-gated ------------
function(ndm_host_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} PRIVATE ${NDM_HOST_INCLUDES})
    target_link_libraries(${name} PRIVATE ndm_dev_lock nddevicecore)
    add_test(NAME ${name} COMMAND ${name})
    # Same gate as NDDeviceCore: trust the printed verdict, not just exit code.
    set_tests_properties(${name} PROPERTIES
        PASS_REGULAR_EXPRESSION "TB_RESULT: PASS"
        FAIL_REGULAR_EXPRESSION "TB_RESULT: FAIL"
    )
endfunction()

# --- tests ------------------------------------------------------------------

# 1. Header-only cross-core ring (pure logic; only __dmb via the shim).
ndm_host_test(host_spsc test_spsc.c)

# 2. Virtual ND memory + its DMA start/poll HAL (time_us_64 via the shim).
ndm_host_test(host_ndmem test_ndmem.c ${SRC_BUS}/nd_ndmem.c)

# 2b. The ND-100 bus-slave IOX/IDENT handshake (port of NDBus.cpp/ND_BUS_SLAVE.v),
#     driven with the same scripted sequences as nd_bus_slave_tb.v.
ndm_host_test(host_bus_slave test_bus_slave.c ${SRC_BUS}/nd_bus_slave.c)

# 2b2. Master clear (BMCL~): the queue-dropping helpers and the core-1 -> core-0
#      event (nd_master_clear.c), against the genuine NDDeviceCore queues.
ndm_host_test(host_master_clear test_master_clear.c ${SRC_BUS}/nd_master_clear.c)

# 2c. The ND-100 DMA bus master (port of ND_DMA_MASTER.v), co-simulated against
#     a BCU+memory model mirroring nd_dma_master_tb.v.
ndm_host_test(host_bus_master test_bus_master.c ${SRC_BUS}/nd_bus_master.c)

# 2c2. The DMA HAL over nd_bus_master: a device DMA word traverses the real
#      master handshake into the shared nd_ndmem window (nd_ndmem needs the shim).
ndm_host_test(host_bus_master_hal test_bus_master_hal.c
    ${SRC_BUS}/nd_bus_master_hal.c ${SRC_BUS}/nd_bus_master.c ${SRC_BUS}/nd_ndmem.c)

# 2c3. The real-pins bus BACKEND (src/bus/nd_bus_gpio.c, NDM_ENABLE_BUSGPIO=1)
#      over an in-memory 74LVC574 latch model (gpio_model.c) reached through the
#      gpio_* shim. Proves the 3-chunk LE_OUT/OE_IN sequencing + /BD_OE_BUS
#      arbitration on the host - Tier 0.5 of docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md).
#      Needs nd_bus_pins.h from the card HAL on the include path.
ndm_host_test(host_bus_gpio test_bus_gpio.c
    ${SRC_BUS}/nd_bus_gpio.c ${SRC_BUS}/nd_bus_slave.c ${SRC_BUS}/nd_bus_arbiter.c
    ${SRC_BUS}/nd_bus_ident_gate.c ${SRC_BUS}/nd_bus_grant_gate.c ${SRC_BUS}/nd_intmap.c
    ${SRC_BUS}/nd_bus_master.c gpio_model.c)
target_include_directories(host_bus_gpio PRIVATE ${REPO_ROOT}/src/hal/rp2350-card)
target_compile_definitions(host_bus_gpio PRIVATE NDM_ENABLE_BUSGPIO=1)

# 2c4. The bus-ownership ARBITER (anti-collision interlock): drives it through
#      IOX / IDENT / DMA / interrupt / grant plus two adversarial collision
#      scenarios, asserting the safety invariant after every step. Pure C, no
#      shim. Golden model for docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md).
ndm_host_test(host_bus_arbiter test_bus_arbiter.c ${SRC_BUS}/nd_bus_arbiter.c)

# 2c4b. The IDENT chain GATE: block before asserting an interrupt, freeze at
#       BAPR, answer or pass on (never both). Checks the safety property - the
#       slave is shown a search only behind an unbroken chain block - after
#       every step. Pure C, no shim.
ndm_host_test(host_bus_ident_gate test_bus_ident_gate.c ${SRC_BUS}/nd_bus_ident_gate.c)

# 2c4c. The DMA grant chain GATE: block before BREQ, freeze at BMEM, take or
#       pass on (never both). Alone, and with the REAL nd_bus_master behind it
#       against a small BCU + memory model. Safety property checked every step.
ndm_host_test(host_bus_grant_gate test_bus_grant_gate.c
    ${SRC_BUS}/nd_bus_grant_gate.c ${SRC_BUS}/nd_bus_master.c)

# 2c5. The arbiter COMPOSED with the real slave + real master: derives the
#      arbiter inputs from actual nd_bus_slave / nd_bus_master state (the glue
#      the core-1 loop will reuse) and checks the safety invariant across a real
#      IOX read with DMA pending, a real granted DMA word, and an intruding IOX.
ndm_host_test(host_bus_arbiter_integration test_bus_arbiter_integration.c
    ${SRC_BUS}/nd_bus_arbiter.c ${SRC_BUS}/nd_bus_slave.c ${SRC_BUS}/nd_bus_master.c)

# 2d. The /ndm.cfg line parser (pure string logic extracted from ndm_media.c).
ndm_host_test(host_media_parse test_media_parse.c ${REPO_ROOT}/src/fs/ndm_media_parse.c)
target_include_directories(host_media_parse PRIVATE ${REPO_ROOT}/src/fs)

# 2d2. Companion link core (RP2350 <-> ESP32-S3 SPI frames, messages, go-back-N
#      delivery): two end points against each other with corrupted frames and a
#      reboot in the middle. docs/COMPANION-LINK.md.
ndm_host_test(host_link_proto test_link_proto.c ${REPO_ROOT}/src/link/ndm_link_proto.c)
target_include_directories(host_link_proto PRIVATE ${REPO_ROOT}/src/link)

# 2d3. Companion link character ports (CHAR_* messages: list, open, data with
#      per-port credit, console takeover, ESP reboot), and end to end over the
#      real delivery layer with corrupted frames. docs/COMPANION-LINK.md 6.3.
ndm_host_test(host_link_char test_link_char.c
    ${REPO_ROOT}/src/link/ndm_link_char.c ${REPO_ROOT}/src/link/ndm_link_proto.c)
target_include_directories(host_link_char PRIVATE ${REPO_ROOT}/src/link)

# 2c2. The ESP32 side of the character link (ndm_char_client) against the
#      real RP2350 side over the real frame layer, corrupted frames.
ndm_host_test(host_char_client test_char_client.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_char.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c)
target_include_directories(host_char_client PRIVATE ${REPO_ROOT}/src/link)

# 2c3. Telnet protocol layer of the ESP32 terminal server: negotiation without
#      loops, IAC escapes, sub-negotiation, BREAK, CR handling both ways.
ndm_host_test(host_telnet test_telnet.c ${REPO_ROOT}/src/net/ndm_telnet.c)
target_include_directories(host_telnet PRIVATE ${REPO_ROOT}/src/net)

# 2c4. HDLC TCP route of the ESP32 (RFC 1662 on TCP <-> HDLC_FRAME pieces with
#      frame credit), two routes back to back; libxmsg's byte_frame coder.
ndm_host_test(host_hdlc_route test_hdlc_route.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_hdlc_route PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c4b. The RP2350 end of the same messages (ndm_link_hdlc) with the frame rings
#       to the controllers (nd_hdlc_backend), against the ESP32's real route.
ndm_host_test(host_link_hdlc test_link_hdlc.c
    ${SRC_BUS}/nd_hdlc_backend.c
    ${REPO_ROOT}/src/link/ndm_link_hdlc.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_link_hdlc PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c5. Terminal server of the ESP32 (login, menu, CONNECT, Ctrl-], flow control
#      both ways) against the real RP2350 port side over the real frame layer.
set(LIBXMSG_AUTH ${REPO_ROOT}/lib/libxmsg/src/libxmsg/auth)
ndm_host_test(host_term_server test_term_server.c
    ${REPO_ROOT}/src/net/ndm_term_server.c
    ${REPO_ROOT}/src/net/ndm_telnet.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_char.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${LIBXMSG_AUTH}/auth_login.c ${LIBXMSG_AUTH}/auth_user.c ${LIBXMSG_AUTH}/auth_hash.c)
target_include_directories(host_term_server PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c6. The ESP32's message layer (HELLO, PING, dispatch to the terminal client
#      and the HDLC routes, RP2350 restart) against a real-frame RP2350 end.
ndm_host_test(host_esp_link test_esp_link.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_char.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_esp_link PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c7. New firmware for the ESP32 over the link: both ends over the real frame
#      layer, lost and damaged frames, refusals, restarts in the middle.
ndm_host_test(host_fw_update test_fw_update.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_fw_update PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c8. The ESP32's Wi-Fi set from LOKI: both ends over the real frame layer.
ndm_host_test(host_net_ctl test_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_net_ctl PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c9. The ESP32's other settings from LOKI: both ends over the real frame layer.
ndm_host_test(host_espcfg test_espcfg.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_espcfg PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c10. New firmware for LOKI itself: the release's list, and writing the free slot.
ndm_host_test(host_fw_update_loki test_fw_update_loki.c
    ${REPO_ROOT}/src/update/ndm_fw_list.c
    ${REPO_ROOT}/src/update/ndm_slot.c
    ${REPO_ROOT}/lib/libxmsg/src/libxmsg/auth/auth_hash.c)
target_include_directories(host_fw_update_loki PRIVATE
    ${REPO_ROOT}/src/update ${REPO_ROOT}/lib/libxmsg/src)

# 2c9. When the ESP32 joins the Wi-Fi network, and what its light shows.
ndm_host_test(host_wifi_retry test_wifi_retry.c ${REPO_ROOT}/src/net/ndm_wifi_retry.c)
target_include_directories(host_wifi_retry PRIVATE ${REPO_ROOT}/src/net)

# 2d4. Terminal backend: one ring per line, output held (transmitter busy)
#      while a network session's ring is full without blocking the other
#      lines, master clear drops a held byte, console vs network sessions.
ndm_host_test(host_term_backend test_term_backend.c
    ${SRC_BUS}/nd_terminal_backend.c ${SRC_BUS}/nd_master_clear.c)

# 2d5. LOKI configuration (devices, thumbwheels, memory, images): text and
#      flash record; thumbwheel limits checked against the real device cores.
ndm_host_test(host_config test_config.c ${REPO_ROOT}/src/config/ndm_config.c)
target_include_directories(host_config PRIVATE ${REPO_ROOT}/src/config)

# 2f2. The configuration logic the firmware runs (boot order, `config` command,
#      flash read-back), with SD card support on, against a fake flash sector,
#      SD card, media layer and console defined in the test itself.
ndm_host_test(host_config_cmd test_config_cmd.c
    ${REPO_ROOT}/src/config/ndm_config_cmd.c ${REPO_ROOT}/src/config/ndm_config_help.c
    ${REPO_ROOT}/src/config/ndm_config.c)
target_include_directories(host_config_cmd PRIVATE ${REPO_ROOT}/src/config ${REPO_ROOT}/src/fs)
target_compile_definitions(host_config_cmd PRIVATE NDM_ENABLE_FAT=1 NDM_ENABLE_BUSSIM=0
    CONFIG_DOC="${REPO_ROOT}/docs/CONFIGURATION.md")

# 2d6. The core-1 <-> core-0 storage bridge: one request slot and reply
#      mailbox per disc controller (a busy one never holds up another),
#      master-clear settle. Core 0's service runs against a fake block cache.
ndm_host_test(host_core1_bridge test_core1_bridge.c ${SRC_BUS}/nd_core1_bridge.c)
target_include_directories(host_core1_bridge PRIVATE ${REPO_ROOT}/src/fs)
target_compile_definitions(host_core1_bridge PRIVATE NDM_ENABLE_FAT=1 NDM_ENABLE_DEBUG=0)

# 2e. SD CSD capacity decode (pure v1/v2 bit-math extracted from sd_spi.c).
ndm_host_test(host_sd_csd test_sd_csd.c ${REPO_ROOT}/src/fs/sd_csd.c)
target_include_directories(host_sd_csd PRIVATE ${REPO_ROOT}/src/fs)

# 2e2. SD-over-SPI protocol FSM (CMD0/CMD8/ACMD41/CMD58/CMD16 init + block
#      addressing), extracted from sd_spi.c into the portable sd_proto.c and
#      driven against a scripted fake card - card-type detection and LBA
#      byte-vs-block addressing proven on the host with no Pico (roadmap item 2).
ndm_host_test(host_sd_proto test_sd_proto.c
    ${REPO_ROOT}/src/fs/sd_proto.c ${REPO_ROOT}/src/fs/sd_csd.c)
target_include_directories(host_sd_proto PRIVATE ${REPO_ROOT}/src/fs)

# 2f. The pure bus-debug event BODY decode (extracted from the ~1850-line
#     ndm_dbg.c). Pins the wire-format render of every ndm_msg_type - octal
#     radix, direction char, and the packed-payload field splits. Needs the
#     src/dbg headers and the feature's own compile gate.
ndm_host_test(host_dbg_fmt test_dbg_fmt.c ${REPO_ROOT}/src/dbg/ndm_dbg_fmt.c)
target_include_directories(host_dbg_fmt PRIVATE ${REPO_ROOT}/src/dbg)
target_compile_definitions(host_dbg_fmt PRIVATE NDM_ENABLE_DEBUG=1)

# 2g. The interrupt-level map (interrupt_bits -> logger 4-bit sum + lowest
#      level), extracted from nd_busloop.c. Pure C, no shim.
ndm_host_test(host_intmap test_intmap.c ${SRC_BUS}/nd_intmap.c)

# 2h. The PSRAM write-through block cache (GAP C): LRU, hit/miss, write-through,
#     per-unit keying, eviction, range-spanning, invalidation - against a RAM
#     fake backing (no FatFs/PSRAM; the SRAM-fallback pool compiles on the host).
ndm_host_test(host_blockcache test_blockcache.c ${REPO_ROOT}/src/fs/ndm_blockcache.c)
target_include_directories(host_blockcache PRIVATE ${REPO_ROOT}/src/fs)

# 3. The device registry + dispatch running the REAL cores. FAT/DEBUG off keeps
#    the link surface to: the registry, the terminal backend, and two stubbed
#    RP2350-only seams (host_stubs.c).
add_executable(host_dispatch
    test_dispatch.c
    ${SRC_BUS}/nd_devices.c
    ${REPO_ROOT}/src/config/ndm_config.c
    ${SRC_BUS}/nd_master_clear.c
    ${SRC_BUS}/nd_terminal_backend.c
    host_stubs.c
)
target_include_directories(host_dispatch PRIVATE ${NDM_HOST_INCLUDES})
target_compile_definitions(host_dispatch PRIVATE
    NDM_ENABLE_FAT=0
    NDM_ENABLE_DEBUG=0
)
target_link_libraries(host_dispatch PRIVATE ndm_dev_lock nddevicecore)
add_test(NAME host_dispatch COMMAND host_dispatch)
set_tests_properties(host_dispatch PROPERTIES
    PASS_REGULAR_EXPRESSION "TB_RESULT: PASS"
    FAIL_REGULAR_EXPRESSION "TB_RESULT: FAIL"
)

# 3a. The same registry test with SD card support on, so the disc controllers
#     are built: checks the room for them (one SMD controller). The storage is
#     host_storage_stub.c (no FatFs).
add_executable(host_dispatch_fat
    test_dispatch.c
    ${REPO_ROOT}/src/dbg/ndm_scsi_host.c
    ${SRC_BUS}/nd_devices.c
    ${REPO_ROOT}/src/config/ndm_config.c
    ${SRC_BUS}/nd_master_clear.c
    ${SRC_BUS}/nd_terminal_backend.c
    ${SRC_BUS}/nd_ndmem.c
    ${SRC_BUS}/nd_hdlc_backend.c
    host_stubs.c
    host_storage_stub.c
)
target_include_directories(host_dispatch_fat PRIVATE ${NDM_HOST_INCLUDES} ${REPO_ROOT}/src/fs ${REPO_ROOT}/src/dbg)
target_compile_definitions(host_dispatch_fat PRIVATE
    NDM_ENABLE_FAT=1
    NDM_ENABLE_DEBUG=0
)
target_link_libraries(host_dispatch_fat PRIVATE ndm_dev_lock nddevicecore)
add_test(NAME host_dispatch_fat COMMAND host_dispatch_fat)
set_tests_properties(host_dispatch_fat PROPERTIES
    PASS_REGULAR_EXPRESSION "TB_RESULT: PASS"
    FAIL_REGULAR_EXPRESSION "TB_RESULT: FAIL"
)

# 3b. Both sides at the same time: core 1 (bus) and core 0 (controllers' work) as
#     two threads, over the real registry, lock and controllers.
find_package(Threads REQUIRED)
ndm_host_test(host_two_cores test_two_cores.c
    ${REPO_ROOT}/src/dbg/ndm_scsi_host.c
    ${SRC_BUS}/nd_dev_lock.c
    ${SRC_BUS}/nd_devices.c
    ${REPO_ROOT}/src/config/ndm_config.c
    ${SRC_BUS}/nd_master_clear.c
    ${SRC_BUS}/nd_terminal_backend.c
    ${SRC_BUS}/nd_ndmem.c
    ${SRC_BUS}/nd_hdlc_backend.c
    host_stubs.c
    host_storage_stub.c)
target_include_directories(host_two_cores PRIVATE ${REPO_ROOT}/src/fs ${REPO_ROOT}/src/dbg)
target_compile_definitions(host_two_cores PRIVATE
    NDM_HOST_THREADS=1 NDM_ENABLE_FAT=1 NDM_ENABLE_DEBUG=0 NDM_ENABLE_MEMCARD=1)
target_link_libraries(host_two_cores PRIVATE Threads::Threads)
# With the lock broken the test may never end (tried 2026-12-29).
set_tests_properties(host_two_cores PROPERTIES TIMEOUT 600)

# 4. Full path: the ND-100 bus handshake (nd_bus_slave) -> the real registry
#    adapter (nd_devices_bus_slave_dev) -> real cores. Same link surface as
#    host_dispatch plus nd_bus_slave.c.
add_executable(host_bus_integration
    test_bus_integration.c
    ${SRC_BUS}/nd_bus_slave.c
    ${SRC_BUS}/nd_devices.c
    ${REPO_ROOT}/src/config/ndm_config.c
    ${SRC_BUS}/nd_master_clear.c
    ${SRC_BUS}/nd_terminal_backend.c
    host_stubs.c
)
target_include_directories(host_bus_integration PRIVATE ${NDM_HOST_INCLUDES})
target_compile_definitions(host_bus_integration PRIVATE
    NDM_ENABLE_FAT=0
    NDM_ENABLE_DEBUG=0
)
target_link_libraries(host_bus_integration PRIVATE ndm_dev_lock nddevicecore)
add_test(NAME host_bus_integration COMMAND host_bus_integration)
set_tests_properties(host_bus_integration PROPERTIES
    PASS_REGULAR_EXPRESSION "TB_RESULT: PASS"
    FAIL_REGULAR_EXPRESSION "TB_RESULT: FAIL"
)

# 5. The PIO bus engine (src/bus/nd_bus_engine.pio) with its driver
#    (src/bus/nd_bus_pio.c): the eight programs as pioasm assembles them, run
#    in a cycle-accurate model of the RP2350 PIO (pio_sim.c) by the real
#    driver code, against a model of the board and the bus that keeps time in
#    picoseconds. Checks DMA cycles against the ND-100's 8 us bus timer, IOX
#    and IDENT answers, every set-up and hold time, and both daisy chains.
#    Needs pioasm (it comes with the pico-sdk tools). Looked for in
#    ~/.pico-sdk/tools/<version>/pioasm, newest first, or set -DNDM_PIOASM=...
#    Without it the configure step FAILS: a missing pioasm must not quietly
#    drop the two tests that run the real PIO programs.
file(GLOB NDM_PIOASM_HINTS
    "$ENV{USERPROFILE}/.pico-sdk/tools/*/pioasm"
    "$ENV{HOME}/.pico-sdk/tools/*/pioasm")
if(NDM_PIOASM_HINTS)
    list(SORT NDM_PIOASM_HINTS)
    list(REVERSE NDM_PIOASM_HINTS)
endif()
find_program(NDM_PIOASM pioasm HINTS ${NDM_PIOASM_HINTS})
if(NDM_PIOASM)
    set(NDM_PIO_GEN ${CMAKE_CURRENT_BINARY_DIR}/pio-gen)
    file(MAKE_DIRECTORY ${NDM_PIO_GEN})
    add_custom_command(
        OUTPUT  ${NDM_PIO_GEN}/nd_bus_engine.pio.h
        COMMAND ${NDM_PIOASM} -o c-sdk ${SRC_BUS}/nd_bus_engine.pio ${NDM_PIO_GEN}/nd_bus_engine.pio.h
        DEPENDS ${SRC_BUS}/nd_bus_engine.pio
        COMMENT "pioasm: nd_bus_engine.pio"
        VERBATIM
    )
    ndm_host_test(host_pio_bus test_pio_bus.c pio_sim.c
        ${SRC_BUS}/nd_bus_pio.c
        ${SRC_BUS}/nd_bus_slave.c
        ${SRC_BUS}/nd_bus_ident_gate.c
        ${SRC_BUS}/nd_intmap.c
        ${NDM_PIO_GEN}/nd_bus_engine.pio.h)
    target_include_directories(host_pio_bus PRIVATE
        ${REPO_ROOT}/src/hal/rp2350-card
        ${NDM_PIO_GEN}
    )

    # 6. The firmware's devices behind the PIO engine: the scripted CPU of
    #    NDDeviceCore's test_bus_script.c, run through the real PIO programs,
    #    nd_bus_pio.c, the real registry nd_devices.c (FAT build, device DMA on
    #    the bus pins as the card firmware has it) and the cores, with a RAM
    #    floppy image (host_storage_stub.c). Reuses test_pio_bus.c's bus and
    #    board model by including it (that file's main() is compiled out).
    ndm_host_test(host_pio_devices test_pio_devices.c pio_sim.c
        ${SRC_BUS}/nd_bus_pio.c
        ${SRC_BUS}/nd_bus_slave.c
        ${SRC_BUS}/nd_bus_ident_gate.c
        ${SRC_BUS}/nd_intmap.c
        ${SRC_BUS}/nd_devices.c
        ${REPO_ROOT}/src/config/ndm_config.c
        ${SRC_BUS}/nd_master_clear.c
        ${SRC_BUS}/nd_terminal_backend.c
        ${SRC_BUS}/nd_ndmem.c
        ${SRC_BUS}/nd_hdlc_backend.c
        host_stubs.c
        host_storage_stub.c
        ${NDM_PIO_GEN}/nd_bus_engine.pio.h)
    target_include_directories(host_pio_devices PRIVATE
        ${REPO_ROOT}/src/hal/rp2350-card
        ${REPO_ROOT}/src/fs
        ${NDM_PIO_GEN}
    )
    target_compile_definitions(host_pio_devices PRIVATE
        NDM_ENABLE_FAT=1
        NDM_ENABLE_DEBUG=0
        NDM_DMA_VIA_PINS=1
        NDM_BUS_PIO=1
        NDM_ENABLE_MEMCARD=1
    )
else()
    message(FATAL_ERROR "pioasm not found: host_pio_bus and host_pio_devices (the tests that run the "
                        "real PIO bus programs) cannot be built. Install the pico-sdk tools or pass "
                        "-DNDM_PIOASM=<path to pioasm>.")
endif()

# 2c10. Files on the SD card over the link, and the FTP server on top: an FTP
#       client's words in, a card in memory at the other end, damaged frames.
ndm_host_test(host_ftp test_ftp.c
    ${REPO_ROOT}/src/net/ndm_ftp.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c
    ${LIBXMSG_AUTH}/auth_user.c ${LIBXMSG_AUTH}/auth_hash.c)
target_include_directories(host_ftp PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c10a. The same card and link under the SFTP server.
ndm_host_test(host_sftp test_sftp.c
    ${REPO_ROOT}/src/net/ndm_sftp.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_esp_link.c
    ${REPO_ROOT}/src/link/ndm_net_ctl.c
    ${REPO_ROOT}/src/link/ndm_espcfg.c
    ${REPO_ROOT}/src/link/ndm_fw_update.c
    ${REPO_ROOT}/src/link/ndm_char_client.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/src/net/ndm_hdlc_route.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/byte_frame.c
    ${REPO_ROOT}/lib/libxmsg/src/libhdlc/hdlc.c)
target_include_directories(host_sftp PRIVATE
    ${REPO_ROOT}/src/net ${REPO_ROOT}/src/link ${REPO_ROOT}/lib/libxmsg/src)

# 2c10b. Who may start the SD card: only the first one to mount it.
ndm_host_test(host_fs_mount test_fs_mount.c ${REPO_ROOT}/src/fs/ndm_fs.c)
target_include_directories(host_fs_mount PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/shim_rtos ${REPO_ROOT}/src/fs ${REPO_ROOT}/external/FatFs)

# 2c10c. The media layer on the real FatFs with a card in memory: one file in one
#        drive only, under every name it has.
ndm_host_test(host_media test_media.c
    ${REPO_ROOT}/src/fs/ndm_media.c
    ${REPO_ROOT}/src/fs/ndm_media_parse.c
    ${REPO_ROOT}/src/fs/ndm_in_use.c
    ${REPO_ROOT}/external/FatFs/ff.c
    ${REPO_ROOT}/external/FatFs/ffunicode.c)
target_include_directories(host_media PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/shim_rtos ${REPO_ROOT}/src/fs ${REPO_ROOT}/src/dbg
    ${REPO_ROOT}/src/bus ${REPO_ROOT}/external/FatFs ${REPO_ROOT}/lib/NDDeviceCore/include)
target_compile_definitions(host_media PRIVATE NDM_ENABLE_FAT=1 NDM_ENABLE_BUSSIM=1 NDM_ENABLE_DEBUG=1)

# 2c11. The SD card end of those file messages, on the real FatFs with a card
#       in memory: attached images under every name they have. And `copy`.
ndm_host_test(host_file_fat test_file_fat.c
    ${REPO_ROOT}/src/fs/ndm_in_use.c
    ${REPO_ROOT}/src/fs/ndm_copy.c
    ${REPO_ROOT}/src/link/ndm_file.c
    ${REPO_ROOT}/src/link/ndm_link_proto.c
    ${REPO_ROOT}/external/FatFs/ff.c
    ${REPO_ROOT}/external/FatFs/ffunicode.c)
target_include_directories(host_file_fat PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/shim_rtos ${REPO_ROOT}/src/link ${REPO_ROOT}/src/fs
    ${REPO_ROOT}/src/dbg ${REPO_ROOT}/src/bus ${REPO_ROOT}/external/FatFs
    ${REPO_ROOT}/lib/NDDeviceCore/include)
target_compile_definitions(host_file_fat PRIVATE NDM_ENABLE_FAT=1 NDM_ENABLE_BUSSIM=1 NDM_ENABLE_DEBUG=1)
