#!/usr/bin/env python3
"""Write firmware.txt, the list that LOKI's `update` command reads.

  make_release_list.py <build folder> <loki.bin> <loki-esp.bin> <firmware.txt> [tag]

The format is described in src/update/ndm_fw_list.h: a version line, then for
each program its size, its SHA-256 and the build it says it is.

LOKI compares those builds with what runs, so they are taken from the programs
themselves: LOKI's git revision from the header the build made (and it must be
in loki.bin), the S3's from its application description at offset 0xB0, the
first four bytes of its ELF's SHA-256. A build with uncommitted changes, or a
tag that is not the version of the program, is refused.
"""
import hashlib
import re
import sys
from pathlib import Path

SLOT = 4088 * 1024          # one program slot, src/update/slots.json
S3_BUILD_AT = 0xB0
TEXT_MAX = 1024             # NDM_FL_TEXT_MAX


def main(argv):
    if len(argv) not in (5, 6):
        sys.exit(__doc__)
    header = (Path(argv[1]) / "generated" / "ndm_build_info.h").read_text()
    version = re.search(r'NDM_VERSION_STR\s+"([^"]+)"', header).group(1)
    rev = re.search(r'NDM_GIT_REV\s+"([^"]+)"', header).group(1)
    loki = Path(argv[2]).read_bytes()
    s3 = Path(argv[3]).read_bytes()

    if not re.fullmatch(r"[0-9a-f]{12}", rev):
        sys.exit(f"build {rev}: not from a clean checkout")
    if rev.encode() + b"\0" not in loki:
        sys.exit(f"{argv[2]} is not build {rev}")
    if len(argv) == 6 and argv[5] != f"v{version}":
        sys.exit(f"tag {argv[5]}, but the program says version {version}")
    if len(loki) > SLOT:
        sys.exit(f"{argv[2]}: {len(loki)} bytes do not fit a slot of {SLOT}")
    if s3[:1] != b"\xe9":
        sys.exit(f"{argv[3]} is not an ESP32 program")

    text = f"version {version}\n"
    for name, data, build in (("loki.bin", loki, rev),
                              ("loki-esp.bin", s3, s3[S3_BUILD_AT:S3_BUILD_AT + 4].hex())):
        text += f"{name} {len(data)} {hashlib.sha256(data).hexdigest()} {build}\n"
    assert len(text) <= TEXT_MAX
    Path(argv[4]).write_bytes(text.encode("ascii"))
    print(text, end="")


if __name__ == "__main__":
    main(sys.argv)
