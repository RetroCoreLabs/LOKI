#!/usr/bin/env python3
"""check_ram_image.py - prove a LOKI firmware image runs from SRAM.

For an image built with -DNDM_RUN_FROM_RAM=ON (pico-sdk copy_to_ram), check:

  1. No code runs from flash. The only executable section allowed at a flash
     address (0x10000000-0x10FFFFFF) is .flashtext: the boot's own entry, the
     copy loop that moves the image into SRAM, and the default "unhandled
     interrupt" stubs. It must stay small (FLASHTEXT_MAX), and none of the
     firmware's own functions may sit in flash.
  2. Every device driver asked for is linked in, and in SRAM: memory card,
     floppy, SMD, terminal (one symbol each, list REQUIRED below).
  3. SRAM fits: main SRAM is 0x20000000-0x2007FFFF (512 KB); the end of the
     last allocated section there is reported with the margin left, and the
     check fails below MIN_MARGIN.
  4. PSRAM use (0x11000000, 8 MB on the BB48R) is reported and must fit.

Usage:
  python tools/check_ram_image.py <ndmodule.elf> [--tools <dir with arm-none-eabi-*>]

Without --tools the script looks for arm-none-eabi-readelf / -nm on PATH and
then under ~/.pico-sdk/toolchain. Prints TB_RESULT: PASS or TB_RESULT: FAIL.
"""

import argparse
import glob
import os
import shutil
import subprocess
import sys

FLASH_LO, FLASH_HI = 0x10000000, 0x11000000
PSRAM_LO, PSRAM_HI = 0x11000000, 0x11800000      # 8 MB on the BB48R
SRAM_LO, SRAM_HI = 0x20000000, 0x20080000         # main SRAM, 512 KB
SCRATCH_HI = 0x20082000                            # + scratch X / Y, 4 KB each

FLASHTEXT_MAX = 1024        # bytes of boot code allowed in flash
MIN_MARGIN = 16 * 1024      # SRAM that must stay free (stacks grow, buffers move)

# One symbol per driver that must be in the image, and in SRAM.
REQUIRED = {
    "memory card": "nd_memcard_mem_read",
    "memory card PSRAM store": "nd_memcard_psram_store",
    "floppy": "nd_floppy_dma_init",
    "SMD": "nd_smd_init",
    "terminal": "nd_terminal_init",
    "bus loop": "nd_busloop_core1_heartbeat",
}


def find_tool(name, tools_dir):
    exe = name + (".exe" if os.name == "nt" else "")
    if tools_dir:
        p = os.path.join(tools_dir, exe)
        if os.path.isfile(p):
            return p
    p = shutil.which(exe)
    if p:
        return p
    hits = glob.glob(os.path.join(os.path.expanduser("~"), ".pico-sdk", "toolchain", "*", "bin", exe))
    if hits:
        return sorted(hits)[-1]
    sys.exit("TB_RESULT: FAIL (cannot find %s; pass --tools)" % name)


def sections(readelf, elf):
    """[(name, addr, size, flags)] for allocated sections, from readelf -S -W."""
    out = subprocess.run([readelf, "-S", "-W", elf], capture_output=True, text=True, check=True).stdout
    res = []
    for line in out.splitlines():
        line = line.strip()
        if not line.startswith("[") or line.startswith("[Nr]"):
            continue
        rest = line.split("]", 1)[1].split()
        # Name Type Addr Off Size ES Flg Lk Inf Al   (Flg may be absent)
        if len(rest) < 6 or rest[0] == "NULL":
            continue
        name, addr, size = rest[0], int(rest[2], 16), int(rest[4], 16)
        flags = rest[6] if len(rest) >= 10 else ""
        if "A" in flags:
            res.append((name, addr, size, flags))
    return res


def symbols(nm, elf):
    """{name: (addr, type)} for every symbol nm lists."""
    out = subprocess.run([nm, elf], capture_output=True, text=True, check=True).stdout
    res = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            res[parts[2]] = (int(parts[0], 16), parts[1])
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("elf")
    ap.add_argument("--tools", help="folder holding arm-none-eabi-readelf and -nm")
    a = ap.parse_args()

    readelf = find_tool("arm-none-eabi-readelf", a.tools)
    nm = find_tool("arm-none-eabi-nm", a.tools)
    secs = sections(readelf, a.elf)
    syms = symbols(nm, a.elf)
    fails = []

    # 1. executable code in flash
    print("Sections (allocated):")
    for name, addr, size, flags in secs:
        if size:
            print("  %-20s %08x %8d  %s" % (name, addr, size, flags))
    flash_code = [(n, ad, sz) for n, ad, sz, fl in secs
                  if "X" in fl and sz and FLASH_LO <= ad < FLASH_HI]
    for n, ad, sz in flash_code:
        if n != ".flashtext":
            fails.append("executable section %s (%d bytes) runs from flash" % (n, sz))
        elif sz > FLASHTEXT_MAX:
            fails.append(".flashtext is %d bytes, over %d" % (sz, FLASHTEXT_MAX))
    flashtext = sum(sz for n, ad, sz in flash_code if n == ".flashtext")
    print("Code left in flash: %d bytes (.flashtext: boot entry, copy loop, default stubs)" % flashtext)

    # the firmware's own functions: none in flash (only crt0/boot names are)
    own_in_flash = sorted(n for n, (ad, t) in syms.items()
                          if t in "Tt" and FLASH_LO <= ad < FLASH_HI
                          and (n.startswith("nd_") or n.startswith("ndm_") or n.startswith("handle_")
                               or n == "main"))
    if own_in_flash:
        fails.append("firmware functions in flash: " + ", ".join(own_in_flash[:10]))

    # 2. drivers present and in SRAM
    for what, sym in REQUIRED.items():
        if sym not in syms:
            fails.append("%s missing (%s not linked)" % (what, sym))
            print("  %-24s MISSING (%s)" % (what, sym))
            continue
        ad = syms[sym][0]
        where = "SRAM" if SRAM_LO <= ad < SCRATCH_HI else ("FLASH" if FLASH_LO <= ad < FLASH_HI else "?")
        print("  %-24s %-28s %08x %s" % (what, sym, ad, where))
        if where != "SRAM":
            fails.append("%s (%s) is not in SRAM" % (what, sym))

    # 3. SRAM fit
    main_end = max((ad + sz for n, ad, sz, fl in secs if SRAM_LO <= ad < SRAM_HI), default=SRAM_LO)
    used = main_end - SRAM_LO
    margin = SRAM_HI - main_end
    print("Main SRAM: %d of %d bytes used, %d free (%d KB)" % (used, SRAM_HI - SRAM_LO, margin, margin // 1024))
    if main_end > SRAM_HI:
        fails.append("main SRAM overflows by %d bytes" % (main_end - SRAM_HI))
    elif margin < MIN_MARGIN:
        fails.append("only %d bytes of SRAM free, need %d" % (margin, MIN_MARGIN))

    # 4. PSRAM
    ps_end = max((ad + sz for n, ad, sz, fl in secs if PSRAM_LO <= ad < PSRAM_HI), default=PSRAM_LO)
    print("PSRAM: %d of %d bytes used" % (ps_end - PSRAM_LO, PSRAM_HI - PSRAM_LO))
    if ps_end > PSRAM_HI:
        fails.append("PSRAM overflows")

    if fails:
        for f in fails:
            print("  FAIL: " + f)
        print("TB_RESULT: FAIL (%d)" % len(fails))
        return 1
    print("TB_RESULT: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
