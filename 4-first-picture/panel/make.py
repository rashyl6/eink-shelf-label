"""Compile panel.c and write src/program.h (program + picture). Needs: pip install ziglang"""
import pathlib, struct, subprocess, sys
here = pathlib.Path(__file__).resolve().parent
elf = here / "panel.elf"
subprocess.run([sys.executable, "-m", "ziglang", "cc", "-target", "thumb-freestanding-eabi", "-mcpu=cortex_m33", "-Os", "-ffreestanding",
                "-fno-sanitize=all", "-fno-stack-protector", "-nostdlib", "-Wall", "-Wextra", "-Wl,-T," + str(here / "panel.ld"), "-Wl,-e,start",
                "-o", str(elf), str(here / "panel.c")], check=True)
b = elf.read_bytes()
phoff, phn = struct.unpack_from("<I", b, 28)[0], struct.unpack_from("<H", b, 44)[0]
img = bytearray(0x1000); end = 0
for i in range(phn):
    t, off, va, _, fs, mem = struct.unpack_from("<6I", b, phoff + 32 * i)
    if t == 1 and va >= 0x20000000 and mem:
        o = va - 0x20000000; assert o + mem <= 0x1000; img[o:o + fs] = b[off:off + fs]; end = max(end, o + mem)
img = img[:(end + 3) // 4 * 4]
assert not any(img[0x40:0x100])
pic = (here / "planes.bin").read_bytes(); assert len(pic) == 21120
s = 0
for x in pic: s = ((s << 5 | s >> 27) + x) & 0xFFFFFFFF
(here / "panel.bin").write_bytes(img)
arr = lambda n, d: f"static const uint32_t {n}[] = {{" + ",".join("0x%X" % w for w in struct.unpack(f"<{len(d)//4}I", d)) + "};\n"
(here.parent / "src/program.h").write_text("// Made by panel/make.py\n#pragma once\n#include <stdint.h>\n" + arr("PROGRAM", bytes(img)) + arr("PICTURE", pic)
    + f"static const uint32_t PICTURE_SUM = 0x{s:X};\n")
print("program", len(img), "bytes, start %08X" % struct.unpack_from("<I", img, 4)[0])
