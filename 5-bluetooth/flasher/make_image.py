#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""out/full.bin -> gen/image.h (holds the key: private, not in git), after checking the image itself."""
import hashlib, os, pathlib, struct, subprocess, zlib
os.umask(0o077)
here = pathlib.Path(__file__).resolve().parent; root = here.parent
d = (root / "out/full.bin").read_bytes(); assert len(d) == 0x40000
sp, pc = struct.unpack_from("<II", d, 0); assert sp == 0x20007FE0 and 0x40 <= pc < 0x2000 and pc & 1
ver = set()
for base in (0x6000, 0x20000):
    magic, size, v, at = struct.unpack_from("<IIII", d, base); assert magic == 0x314C5345 and at == base and size <= 0x1A000
    assert hashlib.sha256(d[base + 512:base + size]).digest() == d[base + 16:base + 48]; ver.add(v)
assert len(ver) == 1 and d[0x2000:0x6000] == b"\xff" * 0x4000 and d[0x3A000:] == b"\xff" * 0x6000      # same version twice, empty state log and picture
fw = os.path.join(os.environ.get("EFR_BUILD") or os.path.expanduser("~/efr-build"), "work/fw")
sym = {s: [l.split() for l in subprocess.run(["nm", "-S", f"{fw}/slot{s}.elf"], capture_output=True, text=True, check=True).stdout.splitlines() if l.endswith(" g_diag")] for s in "AB"}
a, n = (int(x, 16) for x in sym["A"][0][:2]); assert sym["A"] == sym["B"] and 0x20000000 <= a and a + n <= 0x20007FE0
(here / "gen").mkdir(exist_ok=True)
i = hashlib.sha256(d).hexdigest()[:16]
(here / "gen/image.h").write_text("// Made by make_image.py. PRIVATE: contains the label's key.\n#pragma once\n#include <stdint.h>\n"
    f"#define IMAGE_ID \"{i}\"\n#define IMAGE_VERSION {ver.pop()}\nstatic const uint32_t DIAG_ADDR = 0x{a:X};\nstatic const int DIAG_WORDS = {min(n // 4, 160)};\n"
    "static const uint32_t IMAGE[] = {" + ",".join("0x%X" % w for w in struct.unpack("<65536I", d)) + "};\n")
(here / "gen/id").write_text(i)
print("image", i, "checked; radio counters at %X, %d bytes" % (a, n))
