# NDModulE - ND Controller card Emulator (RP2350 on the ND-100 bus)
#
# Structure follows RC422Dev (the working RS-422/HDLC bridge) but fixes the
# issues that would bite here. Each deviation is explained where it happens -
# they are deliberate, not drift.

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.0)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.0)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
#
# Versions above are CURRENT as of 2026-07-17 (verified against the GitHub
# releases API, not from memory):
#   pico-sdk  2.3.0  (2026-07-03)   picotool 2.3.0   toolchain 15_2_Rel1
# The toolchain pin comes from pico-vscode's own versionBundles.json for 2.3.0.
# RC422Dev pins sdk 2.0.0 / toolchain 13_2_Rel1 - three releases behind. 2.1.0
# DROPPED RP2350 A0/A1 support and 2.3.0 added hardware_psram, which this board
# needs (8 MB PSRAM). Do not silently downgrade these to match a stale install.

# --- Board ------------------------------------------------------------------
# The BB48R is an RP2350B: 48 GPIO, 16 MB flash, 8 MB PSRAM. The pico-sdk ships
# NO Olimex board header, and PICO_BOARD=pico2 would be wrong twice - it sets
# PICO_RP2350A=1 (the 30-GPIO A variant) and 4 MB flash. Our pin map reaches
# GPIO47, so that would silently truncate it. Hence a local board header.
set(PICO_BOARD olimex_rp2350_pico2_bb48r CACHE STRING "Board type")
list(APPEND PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/boards)

# RP2350 Arm Secure. RC422Dev sets rp2040; this is the single most important
# line to get right when porting from it.
set(PICO_PLATFORM rp2350-arm-s)

# --- Build type -------------------------------------------------------------
# RC422Dev does `set(CMAKE_BUILD_TYPE Debug CACHE STRING ... FORCE)`, which makes
# Release UNBUILDABLE. This card has a 100 ns IDENT decision window and a ~7 ns
# PIO trigger read - the difference between -O0 and -O2 is the difference between
# meeting those deadlines and not. Default to Debug for convenience, but never
# FORCE it: `cmake -DCMAKE_BUILD_TYPE=Release` must work.
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Debug or Release" )
endif()

include(pico_sdk_import.cmake)

project(NDModulE
    VERSION 0.1.0
    LANGUAGES C CXX ASM
    DESCRIPTION "ND Controller card Emulator - RP2350 on the ND-100 bus"
)

pico_sdk_init()

# --- HAL selection ----------------------------------------------------------
# CMake picks the HAL SOURCE; there is no #ifdef choosing between them.
#
# Two .c files implementing ONE interface (ndm_bus_hal_init; the shared header,
# planned as nd_bus_if.h, does not exist yet) is not duplication - it is
# the opposite. The interface is shared; the implementations differ because the
# HARDWARE differs. #ifdef'ing both into one file means the unbuilt path is
# never compiled, so it rots silently and nobody notices until they need it.
set(NDM_HAL "card" CACHE STRING "Bus HAL: card (PCB, PIO+latches+5V) or rig (Tang Nano 20K, direct pins 3.3V)")
set_property(CACHE NDM_HAL PROPERTY STRINGS card rig)

if(NDM_HAL STREQUAL "card")
    set(NDM_HAL_DIR   ${CMAKE_CURRENT_LIST_DIR}/src/hal/rp2350-card)
    set(NDM_HAL_NAME  "rp2350-card")
elseif(NDM_HAL STREQUAL "rig")
    set(NDM_HAL_DIR   ${CMAKE_CURRENT_LIST_DIR}/src/hal/rig-tang)
    set(NDM_HAL_NAME  "rig-tang")
else()
    message(FATAL_ERROR "NDM_HAL must be 'card' or 'rig', got '${NDM_HAL}'")
endif()
message(STATUS "NDModulE: HAL = ${NDM_HAL_NAME}")

# --- FreeRTOS ---------------------------------------------------------------
# MUST be the Raspberry Pi fork: upstream FreeRTOS/FreeRTOS-Kernel (V11.3.0)
# has NO RP2350 port at all - only RP2040. The fork carries
# portable/ThirdParty/GCC/RP2350_ARM_NTZ, which is what pico-examples uses.
#
# The fork has NO TAGS and has not been pushed since 2024-11-13, so the
# submodule is pinned by COMMIT SHA, never by branch.
#
# Note the path case: external/FreeRTOS-Kernel with a capital K, matching
# .gitmodules exactly. RC422Dev's .gitmodules says "FreeRTOS-kernel" while its
# CMakeLists says "FreeRTOS-Kernel" - that works on NTFS and breaks on Linux/CI.
set(FREERTOS_KERNEL_PATH "${CMAKE_CURRENT_LIST_DIR}/external/FreeRTOS-Kernel")

# RC422Dev sets `FREERTOS_PORT GCC_ARM_CM0` AND does an add_subdirectory() of the
# kernel ROOT. Neither is needed here, and they only make sense together:
#
#   FreeRTOS_Kernel_import.cmake already ends with
#       add_subdirectory(${FREERTOS_KERNEL_PATH}/${..._RELATIVE_PATH} FREERTOS_KERNEL)
#   i.e. it adds the PORT directory (portable/ThirdParty/GCC/RP2350_ARM_NTZ),
#   whose CMakeLists pulls in library.cmake, which is what actually defines the
#   FreeRTOS-Kernel / FreeRTOS-Kernel-Heap4 targets we link below.
#
# Adding the kernel ROOT on top of that runs generic upstream FreeRTOS CMake,
# which requires FREERTOS_PORT and otherwise dies with
#   "No SOURCES given to target: freertos_kernel_port".
# That is the ONLY reason RC422Dev needs FREERTOS_PORT - to satisfy a subdirectory
# it did not need to add. Drop both, not one: dropping FREERTOS_PORT while keeping
# the root add_subdirectory is what broke this build the first time.
add_library(freertos_config INTERFACE)
target_include_directories(freertos_config SYSTEM INTERFACE
    ${CMAKE_CURRENT_LIST_DIR}/include
)

if("${PICO_PLATFORM}" STREQUAL "rp2040")
    include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2040/FreeRTOS_Kernel_import.cmake)
elseif("${PICO_PLATFORM}" STREQUAL "rp2350-arm-s")
    include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)
elseif("${PICO_PLATFORM}" STREQUAL "rp2350-riscv")
    include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_RISC-V/FreeRTOS_Kernel_import.cmake)
else()
    message(FATAL_ERROR "Unsupported PICO_PLATFORM '${PICO_PLATFORM}'")
endif()

# NO add_subdirectory(${FREERTOS_KERNEL_PATH}) here - see the note above. The
# import cmake has already added the port dir, which defines the targets.

# --- NDDeviceCore -----------------------------------------------------------
# The portable device cores - the SAME .c files the ND-120 Verilator gate
# compiles and proves against the real CPU RTL. Dependency-free by contract:
# if anything here ever pulls in pico-sdk or FreeRTOS, the gate dies and the
# firmware loses its only proof of correctness. tools/check-layering.sh in that
# repo enforces it.
set(NDDEVICECORE_PATH "${CMAKE_CURRENT_LIST_DIR}/lib/NDDeviceCore")
if(EXISTS ${NDDEVICECORE_PATH}/CMakeLists.txt)
    # Host unit tests belong to that repo's own build, not to firmware builds.
    set(NDDEVICECORE_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(${NDDEVICECORE_PATH} NDDeviceCore)
else()
    message(FATAL_ERROR
        "lib/NDDeviceCore is empty. Run: git submodule update --init --recursive")
endif()

# --- Optional modules -------------------------------------------------------
# Same principle as the HAL: CMake selects the SOURCES. The build option only
# gates whether a subsystem is compiled at all - it never selects between two
# implementations inside a file.
option(NDM_ENABLE_FAT "FAT filesystem on the on-board microSD (FatFs + SPI1)" ON)
option(NDM_ENABLE_DOS "'dos' console mode: dir/cd/copy/rename/delete/type"    ON)
option(NDM_ENABLE_DEBUG "Bus debug logger: 'debug' command + core1→core0 event queue" ON)
set(NDM_DBG_RING_LEN 512 CACHE STRING "debug event queue depth (messages)")
# Virtual bus harness: a core-0 bus loop over an injected (virtual) transport
# that drives the REAL NDDeviceCore cores with NO physical pins, so the whole
# decode->device->response path can be validated from the console. Pin-free, so
# ON by default (see docs/TESTING.md (was VIRTUAL-BUS-HARNESS.md)).
option(NDM_ENABLE_BUSSIM "Virtual bus harness: 'iox'/'ident' inject + device dispatch" ON)
# Phase E: the REAL-pins gpio bus backend (bit-banged first cut). Default OFF -
# UNVALIDATED, drives physical ND-bus pins; only enable for hardware bring-up on
# the Tang-20K rig / PCB. Needs the same seam as BUSSIM (nd_bus_transport).
option(NDM_ENABLE_BUSGPIO "Phase E gpio bus backend (real pins, UNVALIDATED)" OFF)
# Route device DMA through the real nd_bus_master request/grant/data handshake
# (against a virtual BCU over the nd_ndmem window) instead of the same-tick
# nd_ndmem_dma_hal. Default OFF: nd_ndmem_dma_hal is the proven floppy-boot path;
# this exercises the verified master and is the seam the gpio DMA master plugs
# into. Requires FAT (the DMA device path) + BUSSIM (nd_ndmem/master live there).
option(NDM_DMA_VIA_MASTER "Device DMA via nd_bus_master (virtual BCU)" OFF)
if(NDM_DMA_VIA_MASTER AND NOT (NDM_ENABLE_FAT AND NDM_ENABLE_BUSSIM))
    message(FATAL_ERROR "NDM_DMA_VIA_MASTER=ON requires NDM_ENABLE_FAT=ON and NDM_ENABLE_BUSSIM=ON")
endif()
# Route device DMA to the REAL ND-100 bus: the DMA master in the gpio backend
# (nd_bus_gpio_dma_hal) asserts BREQ, takes the grant and reads/writes the
# machine's own memory over the pins. Default OFF: with BUSGPIO alone the
# devices answer IOX/IDENT on the pins but still move their DMA words in the
# virtual nd_ndmem window, so the card never becomes bus master. Turn this on
# for step 5 of the bring-up ladder (DMA). UNVALIDATED on hardware.
option(NDM_DMA_VIA_PINS "Device DMA over the real bus pins (needs BUSGPIO or BUS_PIO, UNVALIDATED)" OFF)
# The real pins through the PIO bus engine (src/bus/nd_bus_engine.pio, driver
# src/bus/nd_bus_pio.c): DMA cycles, IOX and IDENT answers and the chain gates
# timed by PIO, C only deciding. The backend meant for a real ND-100; the polled
# gpio backend (BUSGPIO) stays for the slow Tang rig. One or the other.
# Default OFF: simulated only (test/host/test_pio_bus.c), NOT run on hardware.
option(NDM_BUS_PIO "Real pins through the PIO bus engine (simulated only, UNVALIDATED on hardware)" OFF)
if(NDM_BUS_PIO AND NDM_ENABLE_BUSGPIO)
    message(FATAL_ERROR "NDM_BUS_PIO and NDM_ENABLE_BUSGPIO are alternatives: choose one real-pins backend")
endif()
if(NDM_BUS_PIO AND NOT NDM_ENABLE_BUSSIM)
    message(FATAL_ERROR "NDM_BUS_PIO=ON requires NDM_ENABLE_BUSSIM=ON (shared device layer)")
endif()
if(NDM_DMA_VIA_PINS AND NOT (NDM_ENABLE_FAT AND (NDM_ENABLE_BUSGPIO OR NDM_BUS_PIO)))
    message(FATAL_ERROR "NDM_DMA_VIA_PINS=ON requires NDM_ENABLE_FAT=ON and a real-pins backend (NDM_ENABLE_BUSGPIO=ON or NDM_BUS_PIO=ON)")
endif()
if(NDM_DMA_VIA_PINS AND NDM_DMA_VIA_MASTER)
    message(FATAL_ERROR "NDM_DMA_VIA_PINS and NDM_DMA_VIA_MASTER are alternatives: choose one")
endif()
# Embed the norskdata-ndfs library (submodule) as an optional module: `ndfs <file>`
# opens a FAT image as an ND filesystem over the block-IO seam. Requires FAT.
# Companion link to the ESP32-S3 (SPI0 master + REQ/RDY handshake, GPIO0-7).
# Default OFF: a STUB - the protocol core is host-tested (test/host/
# test_link_proto.c), the SPI0 side has never run on hardware and there is no
# ESP32 firmware yet. docs/COMPANION-LINK.md.
option(NDM_ENABLE_LINK "Companion link to the ESP32-S3 over SPI0 (STUB, UNVALIDATED)" OFF)
if(NDM_ENABLE_LINK AND NOT NDM_HAL STREQUAL "card")
    message(FATAL_ERROR "NDM_ENABLE_LINK=ON needs NDM_HAL=card (the link is wired on the LOKI board)")
endif()

# The ESP32-S3 firmware to pack into this one, for the console's `link update`:
# the .bin that esp32/loki-esp/build.ps1 makes. Empty = none packed (the SD card
# way still works). It adds the file's size to the flash image, no RAM.
set(NDM_ESP_IMAGE "" CACHE FILEPATH "ESP32-S3 program (.bin) to pack in, needs NDM_ENABLE_LINK")
if(NDM_ESP_IMAGE)
    if(NOT NDM_ENABLE_LINK)
        message(FATAL_ERROR "NDM_ESP_IMAGE needs NDM_ENABLE_LINK=ON")
    endif()
    if(NDM_RUN_FROM_RAM)
        message(FATAL_ERROR "NDM_ESP_IMAGE cannot go with NDM_RUN_FROM_RAM: it would be copied to RAM, which is too small")
    endif()
    get_filename_component(NDM_ESP_IMAGE_ABS "${NDM_ESP_IMAGE}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_LIST_DIR}")
    if(NOT EXISTS "${NDM_ESP_IMAGE_ABS}")
        message(FATAL_ERROR "NDM_ESP_IMAGE: ${NDM_ESP_IMAGE_ABS} does not exist; run esp32/loki-esp/build.ps1")
    endif()
endif()

# Bench test of a new LOKI board: console `hwtest` (advanced). Drives the
# latches, BD drivers and control lines only when a test runs, so it may only
# be built when no real-pins bus back end owns those pins.
option(NDM_ENABLE_HWTEST "Console 'hwtest': bench test of a new LOKI board" ON)
if(NDM_ENABLE_HWTEST AND (NDM_ENABLE_BUSGPIO OR NDM_BUS_PIO OR NOT NDM_HAL STREQUAL "card"))
    message(STATUS "NDModulE: hwtest left out (a real-pins bus back end owns the pins, or not the card HAL)")
    set(NDM_ENABLE_HWTEST OFF)
endif()

option(NDM_ENABLE_NDFS "Embed norskdata-ndfs: 'ndfs <file>' to inspect/manage ND images" ON)
if(NDM_ENABLE_NDFS AND NOT NDM_ENABLE_FAT)
    message(FATAL_ERROR "NDM_ENABLE_NDFS=ON requires NDM_ENABLE_FAT=ON (ndfs rides FatFs)")
endif()

# Memory card: the NDDeviceCore nd_memcard core (ND ECC, ECCR at IOX 100115)
# with its words in PSRAM (1M words = 2 MB of ND memory; 16 data + 6 check
# bits per word, kept as 3 bytes = 3 MB of PSRAM). Built in by default; the
# card is there only if the configuration says so (`config memory <start>
# <size>`, off by default). Memory cycles on the real bus are answered by the
# PIO backend (NDM_BUS_PIO), simulated only; the polled gpio backend ignores
# them. Console `memcard` runs the self-test on the board.
option(NDM_ENABLE_MEMCARD "ND memory card with up to 2 MB of ND memory in PSRAM (requires BUSSIM)" ON)
if(NDM_ENABLE_MEMCARD AND NOT NDM_ENABLE_BUSSIM)
    message(FATAL_ERROR "NDM_ENABLE_MEMCARD=ON requires NDM_ENABLE_BUSSIM=ON (the device registry lives there)")
endif()

# Run the whole firmware from SRAM: the boot copies every function and constant
# from flash into SRAM before main(), so nothing is ever fetched from flash while
# running. Why: flash and PSRAM share the one QSPI memory bus (QMI), so a flash
# fetch on either core can hold up a PSRAM access that a memory-card cycle is
# waiting for. Costs SRAM: code + constants (about 240 KB) join the data.
# `tools/check_ram_image.py` proves an image built this way has no code left in
# flash and reports the SRAM margin.
option(NDM_RUN_FROM_RAM "Copy the whole firmware into SRAM at boot (no flash fetches while running)" OFF)

if(NDM_ENABLE_DOS AND NOT NDM_ENABLE_FAT)
    message(FATAL_ERROR "NDM_ENABLE_DOS=ON requires NDM_ENABLE_FAT=ON (dos IS the FAT shell)")
endif()
message(STATUS "NDModulE: FAT = ${NDM_ENABLE_FAT}, DOS = ${NDM_ENABLE_DOS}")

# --- Shared library ---------------------------------------------------------
# Built ONCE and linked by every target. Explicit source lists, never
# file(GLOB): GLOB needs a reconfig to notice new files (RC422Dev's own comment
# admits this) and, worse here, it would compile every app into every target.
add_library(ndmodule_core STATIC
    src/app/chipinfo.c
    src/app/console.c
    src/app/commands.c
    src/app/ndm_led.c            # on-board LED: keepalive + disk-I/O activity
    src/app/timekeep.c
    src/app/buildinfo.c
    src/app/ndm_settings.c
    src/config/ndm_config.c        # configuration: text form, checks (host-tested)
    src/config/ndm_config_cmd.c    # configuration: boot order, `config` command (host-tested)
    src/config/ndm_config_help.c   # configuration: `config help` (host-tested)
    src/config/ndm_config_fw.c     # configuration: the flash, SD card, console, restart it uses
    src/bus/ndm_buscmd.c
    ${NDM_HAL_DIR}/bus_hal.c
)

# --- Build-info header (git rev + timestamp), regenerated every build -------
# A custom target runs cmake/gen_build_info.cmake at BUILD time (not configure
# time) so `build` always reports the true revision and compile time without a
# reconfigure. buildinfo.c includes the generated header from here.
set(NDM_BUILD_INFO_DIR ${CMAKE_BINARY_DIR}/generated)
set(NDM_BUILD_INFO_HDR ${NDM_BUILD_INFO_DIR}/ndm_build_info.h)
add_custom_target(ndm_build_info_gen
    BYPRODUCTS ${NDM_BUILD_INFO_HDR}
    COMMAND ${CMAKE_COMMAND}
            -DSRC_DIR=${CMAKE_CURRENT_SOURCE_DIR}
            -DOUT_FILE=${NDM_BUILD_INFO_HDR}
            -DNDM_VERSION=${PROJECT_VERSION}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/gen_build_info.cmake
    COMMENT "Generating build info (git rev + timestamp)"
    VERBATIM
)
add_dependencies(ndmodule_core ndm_build_info_gen)
target_include_directories(ndmodule_core PUBLIC ${NDM_BUILD_INFO_DIR})
target_include_directories(ndmodule_core PUBLIC ${CMAKE_CURRENT_LIST_DIR}/src/config)

if(NDM_ENABLE_FAT)
    # FatFs R0.15b, vendored from elm-chan.org (it has no git repo to submodule
    # - it ships as a release zip, so this is a source drop, not a live dep).
    # Licence: BSD-1-Clause style, retain the copyright notice. See external/FatFs/ff.c.
    target_sources(ndmodule_core PRIVATE
        external/FatFs/ff.c
        external/FatFs/ffunicode.c   # required by FF_USE_LFN != 0
        external/FatFs/ffsystem.c    # ff_memalloc/ff_memfree - FF_USE_LFN=3 heap-allocs the LFN buffer
        src/fs/ff_diskio.c
        src/fs/sd_spi.c
        src/fs/sd_proto.c            # portable SD-over-SPI protocol FSM (host-tested)
        src/fs/sd_csd.c              # pure CSD capacity decode (host-tested)
        src/fs/ndm_fs.c              # shared ref-counted mount (dos + debug log)
        src/fs/ndm_media.c           # controller-unit <-> image-file backend
        src/fs/ndm_in_use.c          # is a file an attached image? (host-tested)
        src/fs/ndm_copy.c            # the loop behind `copy` in dos (host-tested)
        src/fs/ndm_media_parse.c     # pure /ndm.cfg line parser (host-tested)
        src/fs/ndm_blockcache.c      # PSRAM write-through block cache (host-tested)
        src/app/floppy_cmd.c         # `floppy` image-swap sub-shell
    )
    target_include_directories(ndmodule_core PUBLIC
        ${CMAKE_CURRENT_LIST_DIR}/external/FatFs
        ${CMAKE_CURRENT_LIST_DIR}/src/fs
        ${CMAKE_CURRENT_LIST_DIR}          # ffconf.h includes boards/...h by path
    )
    target_link_libraries(ndmodule_core PUBLIC hardware_spi)
endif()

if(NDM_ENABLE_DOS)
    target_sources(ndmodule_core PRIVATE src/app/dos.c)
endif()

if(NDM_ENABLE_DEBUG)
    # ndm_dbglog.c compiles to nothing unless NDM_ENABLE_FAT too (it needs the
    # SD card); it is always listed so the source set is stable either way.
    target_sources(ndmodule_core PRIVATE
        src/dbg/ndm_dbg.c
        src/dbg/ndm_dbg_fmt.c       # pure payload->text body decode (host-tested)
        src/dbg/ndm_dbglog.c        # /log.txt file sink (PSRAM-cached ring)
    )
    target_include_directories(ndmodule_core PUBLIC ${CMAKE_CURRENT_LIST_DIR}/src/dbg)
    if(NDM_ENABLE_FAT AND NDM_ENABLE_BUSSIM)
        # whole disc through a controller
        target_sources(ndmodule_core PRIVATE src/dbg/ndm_disccheck.c src/dbg/ndm_scsi_host.c)
    endif()
endif()

if(NDM_ENABLE_BUSSIM)
    # The virtual transport, device registry (constructs NDDeviceCore cores),
    # and the bus loop. Dispatch uses the real nd_device vtable; observability
    # rides the debug logger, so this pairs with NDM_ENABLE_DEBUG.
    target_sources(ndmodule_core PRIVATE
        src/bus/nd_bus_virtual.c
        src/bus/nd_ndmem.c
        src/bus/nd_core1_bridge.c        # Phase D: core-1<->core-0 storage+char bridge
        src/bus/nd_terminal_backend.c    # console-multiplexed terminal rx/tx bridge
        src/bus/nd_devices.c
        src/bus/nd_dev_lock.c            # between core 1 (bus) and core 0 (controllers' work)
        src/bus/nd_hdlc_backend.c        # HDLC frames between core 1 and the link (host-tested)
        src/bus/nd_master_clear.c        # BMCL~: drop queued work, reset devices, tell core 0
        src/bus/nd_busloop.c
        src/bus/nd_intmap.c              # interrupt_bits -> logger sum/level (host-tested)
        src/bus/nd_watchpoint.c          # task #4: self-hosted DWT write-watchpoint
        src/bus/nd_bus_slave.c           # portable ND-100 IOX/IDENT handshake (host-tested)
        src/bus/nd_bus_master.c          # portable ND-100 DMA request/grant master (host-tested)
        src/bus/nd_bus_master_hal.c      # DMA HAL routing device DMA through nd_bus_master
    )
endif()

if(NDM_ENABLE_BUSGPIO)
    # Phase E real-pins backend (bit-banged first cut, UNVALIDATED). Behind the
    # same seam as the virtual harness; needs hardware_gpio. Requires BUSSIM for
    # the shared transport/device layer it plugs into.
    if(NOT NDM_ENABLE_BUSSIM)
        message(FATAL_ERROR "NDM_ENABLE_BUSGPIO=ON requires NDM_ENABLE_BUSSIM=ON (shared nd_bus_transport seam)")
    endif()
    target_sources(ndmodule_core PRIVATE
        src/bus/nd_bus_gpio.c
        src/bus/nd_bus_arbiter.c         # ownership interlock: gates BD drive to one owner
        src/bus/nd_bus_ident_gate.c      # IDENT chain: block before asserting, answer or pass
        src/bus/nd_bus_grant_gate.c      # DMA grant chain: block before BREQ, take or pass
    )
endif()

if(NDM_BUS_PIO)
    # The PIO bus engine: eight programs in three PIO blocks, the portable
    # driver that decides, and its RP2350 half (loads the programs, sets up
    # the state machines and pins). The pin map is the LOKI card's.
    target_sources(ndmodule_core PRIVATE
        src/bus/nd_bus_pio.c             # the driver (host-tested against the PIO simulator)
        src/bus/nd_bus_ident_gate.c      # IDENT chain: block before asserting, answer or pass
        src/hal/rp2350-card/nd_bus_pio_hw.c
    )
    target_include_directories(ndmodule_core PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/hal/rp2350-card)
    pico_generate_pio_header(ndmodule_core ${CMAKE_CURRENT_LIST_DIR}/src/bus/nd_bus_engine.pio)
endif()

if(NDM_ENABLE_NDFS)
    set(NDFS_DIR ${CMAKE_CURRENT_LIST_DIR}/lib/norskdata-ndfs/ndfs-c)
    if(NOT EXISTS ${NDFS_DIR}/src/filesystem.c)
        message(FATAL_ERROR
            "lib/norskdata-ndfs is empty. Run: git submodule update --init --recursive")
    endif()
    # Compile the ndfs-c sources straight into ndmodule_core (like FatFs), NOT via
    # its own CMake (which pulls in host test targets). Do NOT define
    # NDFS_WITH_STDIO_BACKEND - backend_stdio.c then compiles to an empty TU and
    # snprintf stays the core's only stdio symbol (freestanding-clean).
    # NDFS_REDIRECTED = the library + glue whose malloc/free/realloc/calloc are
    # routed to the dedicated PSRAM heap (decision 6). ndm_psram_heap.c is NOT in
    # this list - it IS the heap and must keep the real system malloc.
    set(NDFS_REDIRECTED
        ${NDFS_DIR}/src/endian_util.c
        ${NDFS_DIR}/src/nd_time.c
        ${NDFS_DIR}/src/ndfs_name.c
        ${NDFS_DIR}/src/block_pointer.c
        ${NDFS_DIR}/src/master_block.c
        ${NDFS_DIR}/src/bit_file.c
        ${NDFS_DIR}/src/user_friend.c
        ${NDFS_DIR}/src/user_entry.c
        ${NDFS_DIR}/src/object_entry.c
        ${NDFS_DIR}/src/filesystem.c
        ${NDFS_DIR}/src/backend_stdio.c   # empty without NDFS_WITH_STDIO_BACKEND
        ${NDFS_DIR}/src/image_creator.c
        ${NDFS_DIR}/src/boot_blobs.c      # boot code image_creator.c writes into new images (const, stays in flash)
        ${NDFS_DIR}/src/boot_loader.c
        ${NDFS_DIR}/src/sintran.c
        ${NDFS_DIR}/src/xat.c
        ${NDFS_DIR}/src/parity.c
        ${NDFS_DIR}/src/wildmatch.c
        ${CMAKE_CURRENT_LIST_DIR}/src/ndfs/ndm_ndfs.c   # our glue + `ndfs` sub-shell
    )
    target_sources(ndmodule_core PRIVATE
        ${NDFS_REDIRECTED}
        src/ndfs/ndm_psram_heap.c         # the heap itself - NOT redirected
    )
    # Redirect only the ndfs TUs' allocators to the PSRAM heap (ndfs has no
    # hidden libc allocators - verified strdup/asprintf-free - so this is safe).
    set_source_files_properties(${NDFS_REDIRECTED} PROPERTIES COMPILE_DEFINITIONS
        "malloc=ndm_psheap_malloc;free=ndm_psheap_free;realloc=ndm_psheap_realloc;calloc=ndm_psheap_calloc")
    target_include_directories(ndmodule_core PUBLIC
        ${NDFS_DIR}/include
        ${CMAKE_CURRENT_LIST_DIR}/src/ndfs
    )
endif()

if(NDM_ENABLE_HWTEST)
    target_sources(ndmodule_core PRIVATE src/app/hwtest.c)   # bench board test (`hwtest`)
endif()

if(NDM_ENABLE_MEMCARD)
    target_sources(ndmodule_core PRIVATE
        src/bus/nd_memcard_psram.c       # the card's words in PSRAM + `memcard` self-test
    )
endif()

if(NDM_ENABLE_LINK)
    target_sources(ndmodule_core PRIVATE
        src/link/ndm_link_proto.c        # portable frames/messages/go-back-N (host-tested)
        src/link/ndm_link_char.c         # CHAR_* ports: terminals, printer, tape (host-tested)
        src/link/ndm_link_hdlc.c         # HDLC_* messages: frames under credit (host-tested)
        src/link/ndm_char_ports.c        # the port table: terminal lines + LOKI console
        src/link/ndm_link_spi.c          # RP2350 SPI0 master + REQ/RDY (stub)
        src/link/ndm_fw_update.c         # new firmware for the ESP32 (host-tested)
        src/link/ndm_net_ctl.c           # the ESP32's Wi-Fi settings (host-tested)
        src/link/ndm_espcfg.c           # ... and its other settings (host-tested)
        src/link/ndm_file.c              # files on the SD card for the ESP32 (host-tested)
        src/link/ndm_file_fat.c          # ... its SD card end and task
        src/app/s3update.c               # console `link`, `link update`
        src/app/wifi_cmd.c               # console `wifi`
        src/app/network_cmd.c            # console `network`
    )
    if(NDM_ENABLE_FAT)
        target_sources(ndmodule_core PRIVATE
            src/update/ndm_fw_list.c     # what a release holds (host-tested)
            src/update/ndm_slot.c        # writing a program slot (host-tested)
            src/update/ndm_slot_fw.c     # ... its flash and boot ROM side, the trial
            src/app/update_cmd.c         # console `update`
            lib/libxmsg/src/libxmsg/auth/auth_hash.c   # SHA-256
        )
        target_include_directories(ndmodule_core PUBLIC
            ${CMAKE_CURRENT_LIST_DIR}/src/update ${CMAKE_CURRENT_LIST_DIR}/lib/libxmsg/src)
        target_link_libraries(ndmodule_core PUBLIC pico_bootrom boot_picobin_headers boot_picoboot_headers)
    endif()
    if(NDM_ESP_IMAGE)
        configure_file(src/app/s3_image.S.in ${CMAKE_CURRENT_BINARY_DIR}/s3_image.S @ONLY)
        target_sources(ndmodule_core PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/s3_image.S)
        # a new .bin must be packed again without a clean build
        set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/s3_image.S PROPERTIES
            OBJECT_DEPENDS "${NDM_ESP_IMAGE_ABS}")
    endif()
    target_include_directories(ndmodule_core PUBLIC ${CMAKE_CURRENT_LIST_DIR}/src/link)
    target_link_libraries(ndmodule_core PUBLIC hardware_spi pico_rand)
endif()

target_include_directories(ndmodule_core PUBLIC
    ${CMAKE_CURRENT_LIST_DIR}/include
    ${CMAKE_CURRENT_LIST_DIR}/src/app
    ${CMAKE_CURRENT_LIST_DIR}/src/bus
    ${CMAKE_CURRENT_LIST_DIR}/src/hal/common
    ${NDM_HAL_DIR}
)

# The ONE place #ifdef-able config is injected. Reserved for small tweaks
# (which HAL name to print, whether a command-table ROW exists) - never for
# selecting whole subsystems. Those are chosen by source selection above.
target_compile_definitions(ndmodule_core PUBLIC
    NDM_HAL_NAME="${NDM_HAL_NAME}"
    NDM_HAL_${NDM_HAL}=1
    NDM_ENABLE_FAT=$<BOOL:${NDM_ENABLE_FAT}>
    NDM_ENABLE_DOS=$<BOOL:${NDM_ENABLE_DOS}>
    NDM_ENABLE_DEBUG=$<BOOL:${NDM_ENABLE_DEBUG}>
    NDM_DBG_RING_LEN=${NDM_DBG_RING_LEN}
    NDM_ENABLE_BUSSIM=$<BOOL:${NDM_ENABLE_BUSSIM}>
    NDM_ENABLE_BUSGPIO=$<BOOL:${NDM_ENABLE_BUSGPIO}>
    NDM_DMA_VIA_MASTER=$<BOOL:${NDM_DMA_VIA_MASTER}>
    NDM_DMA_VIA_PINS=$<BOOL:${NDM_DMA_VIA_PINS}>
    NDM_BUS_PIO=$<BOOL:${NDM_BUS_PIO}>
    NDM_ENABLE_NDFS=$<BOOL:${NDM_ENABLE_NDFS}>
    NDM_ENABLE_LINK=$<BOOL:${NDM_ENABLE_LINK}>
    NDM_ESP_IMAGE_PACKED=$<BOOL:${NDM_ESP_IMAGE}>
    NDM_ENABLE_HWTEST=$<BOOL:${NDM_ENABLE_HWTEST}>
    NDM_ENABLE_MEMCARD=$<BOOL:${NDM_ENABLE_MEMCARD}>
    NDM_RUN_FROM_RAM=$<BOOL:${NDM_RUN_FROM_RAM}>
)

target_link_libraries(ndmodule_core PUBLIC
    pico_stdlib
    pico_stdio_usb        # iolog console echo: tud_cdc_* CDC-ready gate + stdio_usb_connected
    pico_multicore        # multicore support (core 1 runs the pinned bus-loop task)
    pico_unique_id        # board id in `chip`
    pico_aon_timer        # wall clock (POWMAN AON timer) for log timestamps
    hardware_clocks
    hardware_pio
    hardware_dma
    hardware_flash
    pico_flash            # flash_safe_execute: `config save` with core 1 locked out
    hardware_psram       # info: report PSRAM size/availability
    nddevicecore
    freertos_config
    FreeRTOS-Kernel
    FreeRTOS-Kernel-Heap4
)

# --- Firmware target --------------------------------------------------------
# ONE firmware, built from the same base (src/main.c) with compile-time features
# on/off - NOT a ladder of separate executables. The former bring-up rungs
# (blink / gpio-walk / sniff / full-bus) are compile-time STAGES; the bus stage
# defaults OFF so a default build drives NO bus pin. Bus contention is rated
# *Critical* in the old controller design (docs/ARCHITECTURE.md, "Critical Issues Summary") - this keeps the "prove capture before
# driving" safety as a flag instead of as four separate programs.
add_executable(ndmodule src/main.c)
target_link_libraries(ndmodule PRIVATE ndmodule_core)

# The version in the program's own header, for the RP2350's choice between two
# program slots (src/update/ndm_slot_fw.h): the higher one starts.
math(EXPR NDM_VERSION_LOW "${PROJECT_VERSION_MINOR} * 256 + ${PROJECT_VERSION_PATCH}")
target_compile_definitions(ndmodule PRIVATE
    PICO_CRT0_VERSION_MAJOR=${PROJECT_VERSION_MAJOR} PICO_CRT0_VERSION_MINOR=${NDM_VERSION_LOW})

# Console is USB CDC. UART stdio stays off: GPIO0/1 carry the companion (ESP32)
# INT lines on the card, so stdio must not claim them.
pico_enable_stdio_usb(ndmodule 1)
pico_enable_stdio_uart(ndmodule 0)

# Bound USB-CDC stdout blocking. Default is 500 ms: if the host terminal stops
# reading (a burst reader, or a human scrolling), each printf stalls up to that
# long before discarding - and while the console task is stalled in printf it
# stops servicing USB input, which deadlocks the CDC (a big `dump`/`mem` output
# could hang the console). 100 ms is ample for any real terminal to drain, but
# short enough that an absent reader can never hang the console.
target_compile_definitions(ndmodule PRIVATE PICO_STDIO_USB_STDOUT_TIMEOUT_US=100000)

# Size the linker's PSRAM region to the board's 8 MB. The size is a board-header
# #define (PICO_PSRAM_SIZE_BYTES) which the C code and psram_get_size() see, but
# the linker region length comes from a CMake variable that the header does NOT
# feed - without this override it stays 0 and any __in_psram/__uninitialised_psram
# data (e.g. the debug-log ring) fails to link ("region PSRAM overflowed").
pico_override_psram_size(ndmodule 8388608)   # 8 * 1024 * 1024

if(NDM_RUN_FROM_RAM)
    # pico-sdk's copy_to_ram binary type: the image stays in flash, the boot
    # copies it into SRAM and runs it there (memmap_copy_to_ram.ld).
    pico_set_binary_type(ndmodule copy_to_ram)
    message(STATUS "NDModulE: whole firmware runs from SRAM (copy_to_ram)")
    # Every link is checked: no firmware code left in flash, the drivers linked
    # in SRAM, and the SRAM margin. A failing check fails the build.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    get_filename_component(NDM_TOOLCHAIN_BIN ${CMAKE_C_COMPILER} DIRECTORY)
    add_custom_command(TARGET ndmodule POST_BUILD
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/check_ram_image.py
                $<TARGET_FILE:ndmodule> --tools ${NDM_TOOLCHAIN_BIN}
        COMMENT "Checking that the image runs from SRAM (tools/check_ram_image.py)"
        VERBATIM
    )
else()
    # The bus task's code and constants in SRAM, the rest in flash: work on
    # core 0 must not slow the ND-100 bus down through the shared flash cache.
    pico_add_linker_script_override_path(ndmodule ${CMAKE_CURRENT_LIST_DIR}/src/linker GLOB_FILES)
endif()

# The bus task's code is optimised in every build, Debug too: a pass of the bus
# loop has to stay within about 2 us (nd_busloop.c), and -Og alone nearly
# doubles it. -g stays, so it can still be stepped, only less line by line.
file(GLOB NDM_BUS_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_LIST_DIR}/src/bus/nd_*.c)
set_property(SOURCE ${NDM_BUS_SOURCES} APPEND PROPERTY COMPILE_OPTIONS -O2)
# The checksum of every SD card sector is worked out here, byte by byte.
set_property(SOURCE src/fs/sd_proto.c APPEND PROPERTY COMPILE_OPTIONS -O2)
target_compile_options(nddevicecore PRIVATE -O2)

pico_add_extra_outputs(ndmodule)
