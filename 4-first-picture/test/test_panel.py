"""Runs the real compiled panel program in an emulator (Unicorn) against a model of the panel. Time is the program's own millisecond timer."""
import pathlib, struct, sys
from multiprocessing import Pool
from unicorn import *
from unicorn.arm_const import *
from PIL import Image
root = pathlib.Path(__file__).resolve().parent.parent
prog = (root / "panel/panel.bin").read_bytes(); pic = (root / "panel/planes.bin").read_bytes()
sys.path.insert(0, str(root.parent / "tools")); import make_test_memory
REAL = make_test_memory.make(root / "panel/panel.c")   # a made-up panel memory with the checksum the program wants
SUM = 0
for x in pic: SUM = ((SUM << 5 | SUM >> 27) + x) & 0xFFFFFFFF
B = 0x20000040

class Panel:
    def __init__(s, **k):
        s.o = dict(id=(0, 9, 0xFF), psr=(0xCF, 0x0D), flaky=0, other=None, a5b=True, pon=70, refresh=22200, poff=30, never=False, a5=True, noise=False); s.o.update(k)
        s.t = 0; s.pw = False; s.rst = s.cs = s.sck = 0; s.busyUntil = 0; s.hv = False; s.log = []; s.bad = []; s.bit = 0; s.sh = 0; s.cmd = None; s.data = []; s.readpos = 0; s.outbit = None; s.maxhv = 0; s.refreshes = 0; s.reads = 0; s.shown = None; s.planes = {}
        s.a2 = 0; s.otp = bytearray([1]) + bytearray(REAL) + bytearray([0xFF] * 400)
        assert s.otp[9] >> 4 & 3 == 0   # data polarity 00: white 0/0, black 1/0, red x/1
        if s.o["other"]: s.otp[1 + s.o["other"]] ^= 1
        if not s.o["a5b"]: s.otp[2] = 0xFF
        if not s.o["a5"]: s.otp[1] = 0xFF
        s.otp[1 + 0xFB4:1 + 0xFB6] = bytes(s.o["psr"])
    def busy(s): return s.pw and s.rst and s.t >= s.busyUntil
    def endcmd(s):
        if s.cmd is None: return
        c, d = s.cmd, bytes(s.data)
        if c in (0x10, 0x13): s.planes[c] = d
        s.log.append((c, len(d) if len(d) > 4 else d.hex())); s.cmd_done = c; s.cmd = None; s.data = []
        if c == 0x04: s.hv = True; s.busyUntil = s.t + s.o["pon"]
        elif c == 0x12:
            s.refreshes += 1
            if not s.hv: s.bad.append("refresh without power")
            if not s.o["never"]: s.busyUntil = s.t + 1 + s.o["refresh"]; s.shown = dict(s.planes)
        elif c == 0x02:
            if s.busy() or s.o["refresh"] < 1e8: s.hv = False; s.busyUntil = s.t + s.o["poff"]
        elif c not in (0x00, 0xE5, 0xE0, 0x10, 0x13, 0x70, 0x71, 0xA2): s.bad.append("unknown command %02X" % c)
    def pins(s, v, sdaout):
        pw = not v & 64; rst, cs, dc, sck, sda = v >> 4 & 1, v >> 2 & 1, v >> 3 & 1, v >> 1 & 1, v & 1
        if s.pw and not pw and s.hv: s.bad.append("supply cut with high voltage on")
        if not pw or not rst:
            s.hv = False; s.cmd = None; s.data = []; s.outbit = None; s.bit = 0
            if pw: s.busyUntil = s.t + 5
        elif cs and not s.cs:
            s.bit = 0; s.outbit = None
            if s.cmd is not None: s.endcmd()
        elif not cs:
            if s.cs and not sdaout and s.last in (0x70, 0x71, 0xA2): s.outbit = s.src()[s.readpos % 4300 if s.last == 0xA2 else s.readpos % 3] >> 7 & 1
            if sck and not s.sck:
                if sdaout:
                    s.sh = (s.sh << 1 | sda) & 0xFF; s.bit += 1
                    if s.bit == 8:
                        s.bit = 0
                        if not dc: s.a2 += s.sh == 0xA2; s.cmd = s.last = s.sh; s.readpos = 0; s.data = []
                        elif s.cmd is not None: s.data.append(s.sh)
                else:
                    s.bit += 1
            elif s.sck and not sck and not sdaout and s.outbit is not None:
                if s.bit == 8: s.bit = 0; s.readpos += 1; s.reads += 1; s.outbit = 0
                else: s.outbit = s.src()[s.readpos] >> (7 - s.bit) & 1
        if s.outbit is not None and sdaout and pw and rst and not cs: s.bad.append("both drive SDA")
        s.pw, s.rst, s.cs, s.sck = pw, rst, cs, sck
    last = None
    def src(s):
        if s.last == 0x70: return bytes(s.o["id"]) + bytes(2)
        if s.last == 0x71: return bytes([0x10 | 8 * (len(s.planes) == 2) | (4 if s.hv else 2) | s.busy(), 0, 0])
        if s.a2 == s.o["flaky"]: b = bytearray(s.otp); b[1 + 0x700] ^= 0x10; return b
        return s.otp

def run(name, want, temp=21, crash=None, corrupt=False, ack=True, **k):
    p = Panel(**k); u = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS); u.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M33)
    u.mem_map(0x20000000, 0x8000)
    im = bytearray(pic)
    if corrupt: im[500] ^= 1
    u.mem_write(0x20000000, prog); u.mem_write(0x20001000, bytes(im))
    u.mem_write(B, struct.pack("<16I", 0x484A3036, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x51EE if ack else 0, 0, temp, SUM, 0, 0))
    r = dict(pam=0x110, pcm=0, pcd=0, clk=0, scr=0)
    st = lambda: struct.unpack("<16I", u.mem_read(B, 64))
    def gpio(): p.pins(r["pcd"] if (r["pcm"] >> 24 & 15) == 4 else r["pcd"] | 64, (r["pcm"] & 15) == 4)
    def rd(uc, off, size, base):
        a = base + off
        if a == 0xE000E010: p.t += 1; p.maxhv += p.hv; return 0x10005
        if a == 0x4003C014: return (0x80 if p.busy() else 0)
        if a == 0x4003C074: return (r["pcd"] & 0x5E) | (p.outbit or 0)
        return {0x4003C004: r["pam"], 0x4003C064: r["pcm"], 0x4003C070: r["pcd"], 0xE000ED10: r["scr"]}.get(a, 0)
    def wr(uc, off, size, v, base):
        a = base + off
        if a == 0x40009064: r["clk"] |= v
        elif a in (0x4003C004, 0x4003C064, 0x4003C070):
            if not r["clk"] >> 26 & 1: p.bad.append("pins without clock")
            if a == 0x4003C004:
                if (v ^ r["pam"]) & 0x0FFFFFFF: p.bad.append("debug pins changed")
                r["pam"] = v
            elif a == 0x4003C064: r["pcm"] = v; gpio()
            else: r["pcd"] = v; gpio()
        elif a == 0xE000ED10: r["scr"] = v
        elif a not in (0xE000E010, 0xE000E014, 0xE000E018): p.bad.append("write to %08X" % a)
    for base in (0x40009000, 0x4003C000, 0xE000E000): u.mmio_map(base, 0x1000, rd, base, wr, base)
    pc, sp = struct.unpack_from("<I", prog, 4)[0], 0x20008000
    u.reg_write(UC_ARM_REG_SP, sp)
    crashed = False
    for _ in range(20000):
        try: u.emu_start(pc | 1, 0, count=20000 if crash and not crashed else 400000)
        except UcError as e:
            if r["scr"] & 4: break
            return name, False, f"emulator: {e} at {u.reg_read(UC_ARM_REG_PC):08X}"
        pc = u.reg_read(UC_ARM_REG_PC)
        if st()[1] == 100: break
        if crash and not crashed and st()[1] == crash: crashed = True; pc = struct.unpack_from("<I", prog, 12)[0]
    s = st(); off = (r["pcm"] >> 24 & 15) == 4 and r["pcd"] == 64
    good = (s[2] & 0xFF, s[3]) == want and s[9] == 0xD00E and s[1] == 100 and off and not p.hv and not p.bad and p.refreshes <= 1
    if want == (0, 2):
        fl = struct.unpack("<6I", u.mem_read(B + 80, 24)); good = good and fl == (0x113, 0x11B, 0x11D, 0x11D, 0, 0x11B)
        good = good and len(set(struct.unpack("<4I", u.mem_read(B + 64, 16)))) == 1
        seq = [(0x70, ""), (0x71, ""), (0xA2, ""), (0xA2, ""), (0xA2, ""), (0xA2, ""), (0x00, "0e"), (0xE5, "15"), (0xE0, "02"), (0x00, bytes(p.o["psr"]).hex()), (0x10, 10560), (0x13, 10560), (0x71, ""), (0x04, ""), (0x71, ""), (0x12, ""), (0x71, ""), (0x02, ""), (0x71, "")]
        good = good and p.log == seq and p.shown == {0x10: pic[:10560], 0x13: pic[10560:]}
        im = Image.new("RGB", (480, 176))
        for x in range(480):
            for y in range(176):
                a, b = (p.shown[c][x * 22 + y // 8] >> 7 - y % 8 & 1 for c in (0x10, 0x13)); im.putpixel((479 - x, y), (200, 0, 0) if b else (0, 0, 0) if a else (255, 255, 255))
        good = good and im.tobytes() == Image.open(root / "panel/picture.png").tobytes()
    if want[1] == 0: good = good and not any(c in (4, 0x12) for c, _ in p.log)
    return name, good, f"error {s[2]:X} hv {s[3]} setting {s[4]:04X} refresh {s[7]} ms, high voltage {p.maxhv} ms, total {p.t} ms {p.bad[:3]}"

CASES = [
 ("the real panel's values", (0, 2), {}),
 ("setting CF 8D: not this panel's", (6, 0), dict(psr=(0xCF, 0x8D))), ("setting 0F 89", (6, 0), dict(psr=(0x0F, 0x89))), ("setting CF 0F", (6, 0), dict(psr=(0xCF, 0x0F))), ("setting CF 1D", (6, 0), dict(psr=(0xCF, 0x1D))), ("converter off in the setting", (6, 0), dict(psr=(0xCD, 0x0D))),
 ("one bit read wrong at normal speed", (5, 0), dict(flaky=2)), ("one bit read wrong slowly", (5, 0), dict(flaky=4)), ("first reading wrong", (5, 0), dict(flaky=1)),
 ("memory differs from the known one", (5, 0), dict(other=0x5A3)), ("no second A5", (5, 0), dict(a5b=False)),
 ("nobody connected afterwards: sleeps by itself", (0, 2), dict(ack=False)),
 ("wrong panel ID: no high voltage", (4, 0), dict(id=(0x0D, 4, 1))), ("no panel", (4, 0), dict(id=(0xFF, 0xFF, 0xFF))),
 ("no A5 mark in the memory", (5, 0), dict(a5=False)), ("setting empty (FF FF)", (6, 0), dict(psr=(0xFF, 0xFF))), ("setting is black/white mode", (6, 0), dict(psr=(0xDF, 0x8D))),
 ("picture damaged", (2, 0), dict(corrupt=True)),
 ("power on never ready", (8, 2), dict(pon=4000)), ("refresh never starts", (9, 2), dict(never=True)),
 ("refresh takes 70 s: time-out", (10, 2), dict(refresh=64000)), ("panel stuck for good", (10, 3), dict(refresh=1e9)), ("power off slow", (11, 3), dict(poff=1e9)),
 ("crash while sending the picture", (12, 0), dict(crash=6)), ("crash during the refresh", (12, 2), dict(crash=8, refresh=3000)),
]
def go(c): return run(c[0], c[1], **c[2])
if __name__ == "__main__":
    bad = 0
    with Pool(3) as pool:
        for n, ok, t in pool.imap(go, CASES): bad += not ok; print("ok  " if ok else "FAIL", n, "|", t, flush=True)
    print("ALL PASSED" if not bad else f"{bad} FAILED"); sys.exit(bad > 0)
