#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the label firmware inside sandbox.sh (no network):

  python3 tools/build.py stock          unmodified SESoid, as a check of the tools
  python3 tools/build.py fw [version]   our firmware: boot.bin, slot A, slot B, and the update files (.eslfw)

The SDK file list, include paths and defines come from the makefile that slc generated for the stock project."""
import hashlib, os, re, struct, subprocess, sys
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(os.environ.get("EFR_BUILD") or os.path.expanduser("~/efr-build"), "work")
STOCK = f"{WORK}/stock"
CPU = "-mcpu=cortex-m33 -mthumb -mfpu=fpv5-sp-d16 -mfloat-abi=hard".split()
CC, OBJCOPY, SIZE = "arm-none-eabi-gcc", "arm-none-eabi-objcopy", "arm-none-eabi-size"
# has to match common/esl.h
SLOT_BASE = {"A": 0x6000, "B": 0x20000}
SLOT_SIZE, HDR = 0x1A000, 0x200
IMG_MAGIC = 0x314C5345

def inside(proj, script):
    r = subprocess.run(["bash", f"{HERE}/sandbox.sh", proj, "bash", "-c", script], capture_output=True, text=True)
    return r

def makefile():
    t = open(f"{STOCK}/out/v300_ble_probe.project.mak").read()
    sub = lambda s: s.replace("$(COPIED_SDK_PATH)", "gecko_sdk_4.4.1")
    inc = [sub(x) for x in re.findall(r"^ -I(\S+)", t, re.M)]
    defs = re.findall(r"^ '(-D[^']+)'", t, re.M)
    srcs = sorted(set(sub(x) for x in re.findall(r"^\$\(OUTPUT_DIR\)/\S+\.o: (\S+\.[cS])\s*$", t, re.M)))
    return inc, defs, srcs

def compile_all(proj, root, srcs, flags, outdir):
    """root: folder (inside the sandbox) the relative paths start from."""
    objs, jobs = [], []
    for s in srcs:
        o = f"{outdir}/" + re.sub(r"[^A-Za-z0-9]", "_", s) + ".o"
        objs.append(o)
        jobs.append((s, o))
    n = 3
    groups = [jobs[i::n] for i in range(n)]
    def run(g):
        lines = [f"cd {root}", "set -e", f"mkdir -p {outdir}"]
        lines += [f"{CC} {' '.join(flags)} -c '{s}' -o '{o}'" for s, o in g]
        return inside(proj, "\n".join(lines))
    with ThreadPoolExecutor(n) as ex:
        for r in ex.map(run, groups):
            if r.stderr.strip():
                print(r.stderr[-6000:])
            if r.returncode:
                sys.exit("compile failed")
    return objs

def base_flags(inc, defs, opt):
    return CPU + ["-std=gnu99", "-Wall", "-Wextra", opt, "-g", "-fdata-sections", "-ffunction-sections", "-fomit-frame-pointer",
                  "-imacros", "sl_gcc_preinclude.h", "-mcmse", "--specs=nano.specs"] + ["-I" + i for i in inc] + [f"'{d}'" for d in defs]

def link(proj, root, objs, ld, out, extra=""):
    lib = "/raillib/librail_efr32xg22_gcc_release.a"
    s = f"""cd {root}; set -e
{CC} {' '.join(CPU)} -T{ld} --specs=nano.specs -Wl,-Map={out}.map -Wl,--gc-sections -Wl,--no-warn-rwx-segments {extra} {' '.join(objs)} -Wl,--start-group -lgcc -lc -lm -lnosys {lib if 'boot' not in out else ''} -Wl,--end-group -o {out}.elf
{OBJCOPY} -O binary {out}.elf {out}.bin; {SIZE} {out}.elf"""
    r = inside(proj, s)
    print((r.stdout + r.stderr)[-3000:].strip())
    if r.returncode:
        sys.exit("link failed")

def stock():
    inc, defs, srcs = makefile()
    objs = compile_all(STOCK, "/build/out", srcs, base_flags(inc, defs, "-Og"), "/build/obj")
    link(STOCK, "/build/out", objs, "autogen/linkerfile.ld", "/build/stock")
    d = open(f"{STOCK}/stock.bin", "rb").read()
    print("stock.bin", len(d), "bytes, start of the vector table:", d[:8].hex())

def fw(version):
    proj = f"{WORK}/fw"
    os.makedirs(proj, exist_ok=True)
    # the sources are copied in (the sandbox sees only this folder): SDK and generated files from the stock project
    subprocess.run(["rsync", "-a", "--checksum", f"{HERE}/fw/", f"{proj}/src/"], check=True)
    for d in ("autogen", "config", "gecko_sdk_4.4.1"):
        subprocess.run(["rsync", "-a", f"{STOCK}/out/{d}", f"{proj}/"], check=True)
    # Silabs' clock set-up moves the running watchdog from the 1 kHz to the 32 kHz oscillator: 0.5 s instead of 16 s, a reset loop. Keep 1 kHz.
    clk = f"{proj}/autogen/sl_device_init_clocks.c"
    t = open(clk).read()
    assert t.count("CMU_CLOCK_SELECT_SET(WDOG0, LFRCO)") == 1
    open(clk, "w").write(t.replace("CMU_CLOCK_SELECT_SET(WDOG0, LFRCO)", "CMU_CLOCK_SELECT_SET(WDOG0, ULFRCO)"))
    if not os.path.exists(f"{HERE}/secret/key.hex"): sys.exit("no key yet: run tools/make_key.py first")
    key = open(f"{HERE}/secret/key.hex").read().strip()
    os.makedirs(f"{HERE}/out", exist_ok=True)
    assert len(key) == 64
    os.makedirs(f"{proj}/gen", exist_ok=True)
    with open(f"{proj}/gen/esl_key.h", "w") as f:
        f.write("#define ESL_KEY {" + ",".join("0x" + key[i:i + 2] for i in range(0, 64, 2)) + "}\n")
    os.chmod(f"{proj}/gen/esl_key.h", 0o600)
    inc, defs, srcs = makefile()
    inc = ["/build/src/config"] + inc + ["/build/src/common", "/build/src/app", "/build/gen"]
    sdk = [s for s in srcs if s.startswith(("gecko_sdk_4.4.1/", "autogen/"))]
    app = [f"/build/src/{d}/{f}" for d in ("app", "common") for f in sorted(os.listdir(f"{HERE}/fw/{d}")) if f.endswith(".c")]
    flags = base_flags(inc, defs, "-Os")
    print(len(sdk), "SDK files,", len(app), "own files")
    sobj = compile_all(proj, "/build", sdk, flags, "/build/obj-sdk")
    aobj = compile_all(proj, "/build", app, flags + ["-Wshadow", f"-DFW_VERSION={version}"], "/build/obj-app")
    ld0 = open(f"{STOCK}/out/autogen/linkerfile.ld").read()
    outs = {}
    for s, base in SLOT_BASE.items():
        ld = ld0.replace("ORIGIN = 0x0, LENGTH = 0x40000", f"ORIGIN = {base + HDR:#x}, LENGTH = {SLOT_SIZE - HDR:#x}")
        ld = ld.replace("LENGTH = 0x8000", "LENGTH = 0x7FE0").replace("__ram_end__ = 0x20000000 + 0x8000", "__ram_end__ = 0x20007FE0")
        ld = ld.replace("__main_flash_end__ = 0x0 + 0x40000", f"__main_flash_end__ = {base + SLOT_SIZE:#x}")
        assert ld.count(f"{base + HDR:#x}") == 1 and "0x7FE0" in ld
        open(f"{proj}/slot{s}.ld", "w").write(ld)
        print("slot", s)
        link(proj, "/build", sobj + aobj, f"slot{s}.ld", f"/build/slot{s}")
        body = open(f"{proj}/slot{s}.bin", "rb").read()
        body += b"\xff" * (-len(body) % 256)
        assert HDR + len(body) <= SLOT_SIZE, "too large"
        sp, rst = struct.unpack("<II", body[:8])
        assert base + HDR <= rst < base + SLOT_SIZE and 0x20000000 < sp <= 0x20007FE0
        h = struct.pack("<IIII", IMG_MAGIC, HDR + len(body), version, base) + hashlib.sha256(body).digest()
        img = h + b"\xff" * (HDR - len(h)) + body
        outs[s] = img
        open(f"{HERE}/out/slot{s}.eslfw", "wb").write(img)
        print(f"slot {s}: {len(img)} of {SLOT_SIZE} bytes ({100 * len(img) // SLOT_SIZE} %)")
    # boot loader
    bflags = CPU + ["-std=gnu99", "-Wall", "-Wextra", "-Wshadow", "-Os", "-g", "-fdata-sections", "-ffunction-sections", "-mcmse", "--specs=nano.specs",
                    "-DSL_TRUSTZONE_SECURE"] + ["-I" + i for i in inc] + [f"'{d}'" for d in defs]
    bobj = compile_all(proj, "/build", ["/build/src/boot/boot.c", "/build/src/common/iflash.c", "/build/src/common/state.c", "/build/src/common/sha256.c"], bflags, "/build/obj-boot")
    link(proj, "/build", bobj, "/build/src/boot/boot.ld", "/build/boot", "-nostartfiles")
    boot = open(f"{proj}/boot.bin", "rb").read()
    assert len(boot) <= 0x2000, "boot loader too large"
    full = bytearray(b"\xff" * 0x40000)
    full[:len(boot)] = boot
    for s, base in SLOT_BASE.items():
        full[base:base + len(outs[s])] = outs[s]
    open(f"{HERE}/out/full.bin", "wb").write(full)
    for f in ("full.bin", "slotA.eslfw", "slotB.eslfw"):
        os.chmod(f"{HERE}/out/{f}", 0o600)          # they contain the key
    print("boot loader", len(boot), "of 8192 bytes; full.bin sha256", hashlib.sha256(full).hexdigest())

if __name__ == "__main__":
    os.umask(0o077)
    a = sys.argv[1:] or ["fw"]
    stock() if a[0] == "stock" else fw(int(a[1]) if len(a) > 1 else 1)
