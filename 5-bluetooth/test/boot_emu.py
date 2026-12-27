#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the finished boot loader binary (out/full.bin, with the two real images) in a Cortex-M33 emulator with a model of the flash controller.
Needs: pip install unicorn"""
import os, struct, time, zlib
from unicorn import *
from unicorn.arm_const import *
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EFR = os.environ.get("EFR_BUILD") or os.path.expanduser("~/efr-build")
FULL = open(f"{ROOT}/out/full.bin", "rb").read()
POR, WDOG, SYSREQ = 1, 8, 64
CLEAN, FAULT = 0x434C4E21, 0x464C5421
ENTRY = {s: struct.unpack_from("<I", FULL, b + 0x204)[0] & ~1 for s, b in ((0, 0x6000), (1, 0x20000))}

class Chip:
    def __init__(self, flash=FULL):
        self.flash, self.mark = bytearray(flash), 0
    def boot(self, cause):
        """-> slot that was started (or None), and what the boot loader left behind"""
        u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
        u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M33)
        u.mem_map(0, 0x40000, UC_PROT_READ | UC_PROT_EXEC); u.mem_write(0, bytes(self.flash))
        u.mem_map(0x20000000, 0x8000); u.mem_write(0x20007FF0, struct.pack("<I", self.mark))
        r = dict(addr=0, lock=0, wren=False, unlocked=False, wdog=False, supply_off=False, errors=[], door=0, systick=0, door_locked=None, writes=0, erases=0, vtor=None)
        def rd(_, off, size, base):
            a = base + off
            if a == 0x40030000 + 0x1C: return 0x08000008
            if a == 0xE000E010: r['door'] += 1; return 0x10000 | r['systick']
            if a == 0x40004000 + RSTCAUSE: return cause
            return 0
        def wr(_, off, size, v, base):
            a = base + off
            if a == 0xE000E010:
                if v & 1: r['door_locked'] = r['lock'] or r['writes'] or r['erases'] or not r['wdog']      # the door comes before every lock, after the watchdog
                r['systick'] = v
            elif a == 0x4003003C: r["unlocked"] = v == 0x1B71
            elif a == 0x4003100C: r["wren"] = r["wren"] or bool(v & 1)
            elif a == 0x4003200C: r["wren"] = r["wren"] and not v & 1
            elif a == 0x40030014: r["addr"] = v
            elif a in (0x40030018, 0x40030010) and (a != 0x40030010 or v & 2):
                p = r["addr"]
                if not (r["wren"] and r["unlocked"]) or r["lock"] >> (p // 0x2000) & 1 or not 0x2000 <= p < 0x6000:
                    r["errors"].append(f"bad flash access {p:x}"); return
                if a == 0x40030010:
                    self.flash[p:p + 0x2000] = b"\xff" * 0x2000; u.mem_write(p, b"\xff" * 0x2000); r["erases"] += 1
                else:
                    old = struct.unpack_from("<I", self.flash, p)[0]
                    if old != 0xFFFFFFFF: r["errors"].append(f"word {p:x} written twice")
                    d = struct.pack("<I", old & v); self.flash[p:p + 4] = d; u.mem_write(p, d); r["writes"] += 1
            elif a == 0x40031120: r["lock"] |= v
            elif a == 0x4A018004 and v & 1: r["wdog"] = True
            elif a == 0x4003D070 and v & 64: r["supply_off"] = True     # port C DOUT, set alias
        scs = {}
        def sys_rd(_, off, size, __): return rd(None, off, size, 0xE000E000) if off == 0x10 else scs.get(off, 0)
        def sys_wr(_, off, size, v, __): scs[off] = v; wr(None, off, size, v, 0xE000E000) if off == 0x10 else None
        for base, size in ((0x40000000, 0x40000), (0x4A000000, 0x20000)):
            u.mmio_map(base, size, rd, base, wr, base)
        u.mem_map(0xE0000000, 0xE000); u.mmio_map(0xE000E000, 0x1000, sys_rd, None, sys_wr, None); u.mem_map(0xE000F000, 0xF1000)
        got = []
        def code(_, pc, size, __):
            for s, e in ENTRY.items():
                if pc == e: got.append(s); u.emu_stop()
        for e in ENTRY.values(): u.hook_add(UC_HOOK_CODE, code, begin=e, end=e + 2)
        def wfi(*_): u.emu_stop()
        u.hook_add(UC_HOOK_INTR, wfi)
        sp, pc = struct.unpack_from("<II", self.flash, 0)
        u.reg_write(UC_ARM_REG_SP, sp)
        try: u.emu_start(pc, 0xFFFFFFFE, timeout=20_000_000, count=40_000_000)
        except UcError as e: r["errors"].append(f"{e} at {u.reg_read(UC_ARM_REG_PC):x}")
        s = got[0] if got else None
        r["primask"] = u.reg_read(UC_ARM_REG_PRIMASK)
        r["vtor"] = scs.get(0xD08, 0)
        r["sp"] = u.reg_read(UC_ARM_REG_SP)
        self.mark = struct.unpack("<I", u.mem_read(0x20007FF0, 4))[0]
        return s, r

def rec(seq, confirmed, trial, tries, crashes, shown=0):
    d = struct.pack("<IBBBBIHHIII", seq, confirmed, trial, tries, crashes, shown, 50, 0, 0, 0, 0)
    return d + struct.pack("<I", zlib.crc32(d))
def check(c, cause, want):
    s, r = c.boot(cause)
    assert s == want, (s, want, r)
    assert not r["errors"] and r["wdog"] and r["supply_off"], r
    assert r['door'] == 2000 and not r['door_locked'] and r['systick'] == 0, r       # 2000 ms awake, nothing locked yet, timer off again
    if s is not None:
        base = (0x6000, 0x20000)[s]
        assert r["primask"] == 0 and r["vtor"] == base + 0x200 and r["sp"] == struct.unpack_from("<I", FULL, base + 0x200)[0], r
        assert r["lock"] == 1 | (0x1FFF << base // 0x2000), hex(r["lock"])
    return r

import re, sys
h = open(EFR + "/gecko_sdk/platform/Device/SiliconLabs/EFR32FG22/Include/efr32fg22_emu.h").read()
off = 0
for m in re.finditer(r"^\s+(?:__\w+ )?uint32_t\s+(\w+)(?:\[(\d+)U?\])?;", h, re.M):
    if m.group(1) == "RSTCAUSE": break
    off += 4 * int(m.group(2) or 1)
RSTCAUSE = off

t0 = time.time()
c = Chip(); r = check(c, POR, 0); assert r["writes"] == 0; print("ok   first start: slot A, nothing written")
c = Chip(); c.mark = CLEAN; assert check(c, SYSREQ, 0)["writes"] == 0; print("ok   wanted restart is not a crash")
c = Chip(); got = []
for _ in range(8):
    s, r = c.boot(WDOG); assert not r["errors"], r; got.append(s)
assert got == [0, 0, 0, 0, 1, 1, 1, 0], got; print("ok   five watchdog crashes: slot B gets three tries, then back")
f = bytearray(FULL); f[0x2000:0x2020] = rec(1, 0, 1, 0, 0); c = Chip(f)
assert [c.boot(SYSREQ)[0] for _ in range(4)] == [1, 1, 1, 0]; print("ok   unconfirmed new version: three starts, then back")
f = bytearray(FULL); f[0x7000] ^= 1; check(Chip(f), POR, 1); print("ok   damaged slot A: slot B")
f = bytearray(FULL); f[0x2000:0x4000] = b"".join(rec(i + 1, 0, 0xFF, 0, 1) for i in range(256)); c = Chip(f)
r = check(c, WDOG, 0); assert r["erases"] == 1 and r["writes"] == 8; print("ok   full log: goes on in the second page")
f = bytearray(FULL); f[0x7000] ^= 1; f[0x21000] ^= 1; s, r = Chip(f).boot(POR); assert s is None and not [e for e in r["errors"] if "flash" in e]; print("ok   nothing usable: waits")
print(f"{time.time() - t0:.0f} s")
