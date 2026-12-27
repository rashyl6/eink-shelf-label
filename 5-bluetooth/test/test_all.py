#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Runs the real sender against the label's real code (test/sim.c). usage: test_all.py [part ...]; parts can run at the same time."""
import asyncio, ctypes, hashlib, hmac, os, random, statistics, struct, subprocess, sys, tempfile, zlib
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
sys.path.insert(0, f"{ROOT}/sender")
import esl_send as S
KEY = bytes(32)
S.log = lambda *a: None
_sleep = asyncio.sleep
async def quick(t): await _sleep(0)
S.asyncio.sleep = quick                          # no real waiting between tries

tmp = tempfile.mkdtemp(prefix="eslsim")
subprocess.run(["gcc", "-shared", "-fPIC", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=undefined", "-fno-sanitize-recover", "-o", f"{tmp}/sim.so", f"-I{ROOT}/fw/common", f"-I{ROOT}/fw/app", "-DBATT_HOST",
                f"{HERE}/sim.c", f"{ROOT}/fw/app/proto.c", f"{ROOT}/fw/common/state.c", f"{ROOT}/fw/common/sha256.c", f"{ROOT}/fw/app/listen.c", f"{ROOT}/fw/app/ble_batt.c"], check=True)
L = ctypes.CDLL(f"{tmp}/sim.so")
for f in ("listen_period", "listen_rest"): getattr(L, f).restype = ctypes.c_uint32
for f in ("listen_period", "listen_start", "listen_contact", "listen_searched"): getattr(L, f).argtypes = [ctypes.c_uint32] + [ctypes.c_bool] * (f == "listen_period")
L.listen_searched.restype = ctypes.c_bool
L.sim_flash.restype = ctypes.POINTER(ctypes.c_uint8)
FL = L.sim_flash()

class PowerFail(S.LinkError): pass

class SimLink:
    def __init__(self, loss=0.0, rnd=None):
        self.queue, self.loss, self.rnd = asyncio.Queue(), loss, rnd or random.Random(1)
        L.sim_disconnect()
    def pump(self, n=40):
        for _ in range(n):
            if L.sim_poll() == -2: raise PowerFail("power failed")
            b = (ctypes.c_uint8 * 24)()
            k = L.sim_take(b)
            if k and self.rnd.random() >= self.loss: self.queue.put_nowait(bytes(b[:k]))
    async def write(self, d, response):
        assert len(d) <= 20, "does not fit in one packet"
        if self.rnd.random() >= self.loss:
            if L.sim_rx(bytes(d), len(d)) == -2: raise PowerFail("power failed")
        self.pump()

def opener(loss=0.0, rnd=None, key=KEY):
    class Open:
        async def __aenter__(self):
            if ctypes.c_int.in_dll(L, "reboot_wanted").value: L.sim_boot(0)
            self.link = SimLink(loss, rnd)
            l = S.Label(self.link, key); w0 = l.wait
            async def wait(ops, timeout):                # simulated time: nothing in the queue after some polling = timeout
                for _ in range(60):
                    while not self.link.queue.empty():
                        m = self.link.queue.get_nowait()
                        if m[0] in ops: return m
                    self.link.pump()
                raise asyncio.TimeoutError
            l.wait = wait
            await l.hello(); return l
        async def __aexit__(self, *a): L.sim_disconnect()
    return Open

def image(slot, version, size=20 * 1024, seed=0):
    base = [0x6000, 0x20000][slot]
    body = random.Random(seed * 7 + version * 2 + slot).randbytes(size - 512)
    h = struct.pack("<IIII", 0x314C5345, size, version, base) + hashlib.sha256(body).digest()
    return h + b"\xff" * (512 - len(h)) + body
def put(addr, d): ctypes.memmove(ctypes.addressof(FL.contents) + addr, d, len(d))
def get(addr, n): return ctypes.string_at(ctypes.addressof(FL.contents) + addr, n)
def fresh(size=20 * 1024):
    L.sim_clear(); L.sim_free(25000)
    put(0x6000, image(0, 1, size)); put(0x20000, image(1, 1, size))
    assert L.sim_boot(0) == 0
class St:
    def __init__(self):
        b = (ctypes.c_uint8 * 32)(); L.sim_state(b)
        self.seq, self.confirmed, self.trial, self.tries, self.crashes, self.shown, self.interval, self.patient = struct.unpack("<IBBBBIHH", bytes(b)[:16])
PIC = random.Random(5).randbytes(21120)
run = asyncio.run

def t_crypto():
    r = random.Random(2)
    class C(ctypes.Structure): _fields_ = [("x", ctypes.c_uint8 * 100)]
    for n in list(range(0, 200)) + [1000, 4096]:
        d = r.randbytes(n); c = C(); o = (ctypes.c_uint8 * 32)()
        L.sha256_init(ctypes.byref(c)); k = r.randint(0, n)
        L.sha256_add(ctypes.byref(c), d[:k], k); L.sha256_add(ctypes.byref(c), d[k:], n - k); L.sha256_end(ctypes.byref(c), o)
        assert bytes(o) == hashlib.sha256(d).digest(), n
        key = r.randbytes(32); L.hmac256(key, d[:k], k, d[k:], n - k, o)
        assert bytes(o) == hmac.new(key, d, hashlib.sha256).digest(), n

def t_picture():
    for loss in (0, 0.02, 0.1):
        fresh(); s = run(S.send_picture(opener(loss, random.Random(9)), PIC, poll=0))
        assert get(0x3A000, 21120) == PIC and s["shown"] == hashlib.sha256(PIC).hexdigest()[:8]
    L.sim_free(3000)                                      # connection events too close for an erase: works anyway, later
    fresh(); L.sim_free(3000); run(S.send_picture(opener(), PIC[::-1], poll=0)); assert get(0x3A000, 21120) == PIC[::-1]
    assert L.sim_violations() == 0

def t_update():
    for loss in (0, 0.05):
        fresh()
        for v in (2, 3, 4):                              # A -> B -> A -> B
            s = run(S.update(opener(loss, random.Random(v)), {"A": image(0, v), "B": image(1, v)}))
            assert s["version"] == v and not s["trial"] and s["slot"] == "BAB"[v - 2]
        assert L.sim_boot(0) == 1 and L.sim_violations() == 0
    big = 0x1A000                                         # the largest image that fits
    fresh(); s = run(S.update(opener(), {"A": image(0, 9, big), "B": image(1, 9, big)})); assert s["version"] == 9

def t_security():
    fresh()
    async def expect(coro, text):
        try: await coro
        except S.LabelError as e: assert text in str(e), e; return
        raise AssertionError("was accepted")
    async def go():
        async with opener(key=b"\1" * 32)() as l:         # a neighbour without the key
            await expect(l.upload(1, PIC), "wrong key"); await expect(l.must(S.SHOW, "x"), "wrong key"); await expect(l.must(S.REBOOT, "x"), "wrong key")
        async with opener()() as l:
            m = l.signed(struct.pack("<BBI", 0x20, S.REBOOT, 0))
            await l.link.write(m, True); assert (await l.wait((0xA0,), 1))[2] == 0
            await l.link.write(m, True); assert (await l.wait((0xA0,), 1))[2] == 2, "replay accepted"
        async with opener()() as l:
            await l.link.write(m, True); assert (await l.wait((0xA0,), 1))[2] == 2, "replay on another connection accepted"
        async with opener()() as l:                       # chunks changed on the way
            w = l.link.write
            async def evil(d, r):
                if d[0] == 0x11 and d[1:3] == b"\x20\x00": d = d[:3] + b"evil" + d[7:]
                await w(d, r)
            l.link.write = evil
            try: await l.upload(1, PIC); raise AssertionError("changed picture accepted")
            except S.LinkError as e: assert "content" in str(e)
            assert not (await l.status())["picture"]
        async with opener()() as l:                       # an image for the wrong slot
            try: await l.upload(2, image(0, 5)); raise AssertionError("wrong slot accepted")
            except S.LinkError as e: assert "bad request" in str(e)
        r = random.Random(3)                              # nonsense never does damage
        async with opener()() as l:
            before = get(0, 0x40000)
            for _ in range(20000): await l.link.write(r.randbytes(r.randint(1, 20)), False)
            assert get(0, 0x40000) == before
    run(go()); assert L.sim_boot(0) == 0

def t_powercut():
    """The power fails at many different moments of an update: the label always starts, with the old or the complete new version."""
    r = random.Random(4); size = 6 * 1024; words = size // 4
    new = {"A": image(0, 2, size), "B": image(1, 2, size)}
    seen = set()
    for n in list(range(0, 20)) + [r.randint(0, words + 40) for _ in range(60)] + list(range(words - 50, words + 30)):
        fresh(size); L.sim_cut(n)
        try:
            run(S.update(opener(), new, tries=1))
        except (S.LinkError, S.LabelError):
            pass
        L.sim_cut(-1)
        s = L.sim_boot(0)
        assert s in (0, 1), (n, s)
        assert get([0x6000, 0x20000][s], size) in (image(s, 1, size), new["AB"[s]]), n
        if St().trial == s: assert get(0x20000, size) == new["B"]
        for _ in range(4): s = L.sim_boot(0)              # nobody confirms
        assert s == St().confirmed
        x = run(S.update(opener(), new)); assert x["version"] == 2, n     # and it can always be repeated
        seen.add(s)
    # power fails while the state log changes page
    fresh(size)
    for k in range(1500):
        if k % 7 == 0: L.sim_cut(r.randint(0, 5))
        a = L.sim_boot(1); L.sim_cut(-1)
        assert a in (0, 1, -2)
        if a == -2: assert L.sim_boot(0) in (0, 1)
    assert L.sim_violations() == 0

def t_rollback():
    fresh()
    async def load():
        async with opener()() as l: await l.upload(2, image(1, 2))
    run(load())
    assert [L.sim_boot(c) for c in (0, 1, 1)] == [1, 1, 1] and St().trial == 1      # three starts, then back
    assert L.sim_boot(1) == 0 and St().trial == 0xFF and St().confirmed == 0 and St().crashes == 0
    async def denied():                                   # in a trial the spare must not be overwritten
        run_ = L.sim_boot(0); assert run_ == 1
        async with opener()() as l:
            try: await l.upload(2, image(0, 3)); raise AssertionError
            except S.LabelError as e: assert "not allowed" in str(e)
    fresh(); run(load()); run(denied())
    # a confirmed version that crashes again and again: the spare takes over, and back again if that one crashes too
    # (only on trial, with a day to be found: the spare may be a version whose radio never worked)
    fresh(); got = [L.sim_boot(1) for _ in range(12)]
    assert got == [0, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0], got
    fresh(); [L.sim_boot(1) for _ in range(5)]; s = St(); assert (s.confirmed, s.trial, s.patient) == (0, 1, 1)
    L.sim_give_up(); assert L.sim_boot(0) == 0 and St().patient == 0                # nobody found it: back
    fresh(); [L.sim_boot(1) for _ in range(5)]
    run(S.send_picture(opener(), PIC, poll=0)); s = St(); assert (s.confirmed, s.trial, s.patient) == (1, 0xFF, 0)      # the sender found it: that is the confirmation
    fresh(); [L.sim_boot(1) for _ in range(5)]
    s = run(S.update(opener(), {"A": image(0, 2), "B": image(1, 2)})); assert s["version"] == 2 and s["slot"] == "A" and not s["trial"]
    # going back on request is a trial too
    fresh(); s = run(S.rollback(opener())); assert s["slot"] == "B" and not s["trial"] and St().confirmed == 1
    async def ask():
        async with opener()() as l: await l.must(S.ROLLBACK, "rollback")
    fresh(); run(ask()); assert L.sim_boot(0) == 1 and St().confirmed == 0 and St().trial == 1
    L.sim_give_up(); assert L.sim_boot(0) == 0 and St().confirmed == 0
    async def status():
        async with opener()() as l: return await l.status()
    fresh(); assert run(status())["spare_ok"]; put(0x20300, b"\0" * 64); assert not run(status())["spare_ok"]
    # one slot destroyed
    fresh(); put(0x6300, b"\0" * 64); assert L.sim_boot(0) == 1
    fresh(); put(0x6300, b"\0" * 64); put(0x20300, b"\0" * 64); assert L.sim_boot(0) == -1
    # log destroyed
    fresh(); put(0x2000, bytes(0x4000)); assert L.sim_boot(0) == 0
    r = random.Random(8)
    for _ in range(200): fresh(6144); put(0x2000, r.randbytes(0x4000)); assert L.sim_boot(r.randint(0, 1)) == 0
    # the log is full: goes on in the other page
    fresh(6144)
    for _ in range(1300): assert L.sim_boot(1) in (0, 1)
    assert L.sim_violations() == 0

def t_interval():
    """Set, kept over restarts and updates, refused when wrong, harmless when the memory holds nonsense."""
    fresh(); assert L.listen_get() == 100
    async def go(value, op=opener()):
        async with op() as l:
            r = await l.command(S.INTERVAL, value); return r, (await l.status())["interval_s"]
    assert run(go(50)) == (0, 5.0) and L.sim_boot(0) == 0 and L.listen_get() == 50 and St().interval == 50
    for bad in (1, 9, 151, 300, 65535, 65536 + 50, 2**32 - 1): assert run(go(bad)) == (1, 5.0), bad
    n = St().seq; assert run(go(50)) == (0, 5.0) and St().seq == n      # the same value again does not wear the memory
    s = run(S.update(opener(0.05, random.Random(1)), {"A": image(0, 2), "B": image(1, 2)})); assert s["interval_s"] == 5.0
    assert run(go(150)) == (0, 15.0) and run(go(10)) == (0, 1.0) and run(go(0)) == (0, 10.0)
    async def stranger():
        async with opener(key=b"\1" * 32)() as l: return await l.command(S.INTERVAL, 150)
    assert run(stranger()) == 2 and L.listen_get() == 100
    for v in range(65536):
        L.listen_set(v); assert 10 <= L.listen_get() <= 150
    for v in (1, 9, 151, 60000, 65535):
        fresh(6144); d = struct.pack("<IBBBBIHHIII", 9, 0, 255, 0, 0, 0, v, 0, 0, 0, 0)
        put(0x2000, d + struct.pack("<I", zlib.crc32(d))); assert L.sim_boot(0) == 0 and L.listen_get() == 100 and St().interval == v
        assert run(go(30)) == (0, 3.0)                    # and it can be put right over Bluetooth
    r = random.Random(6)
    for k in range(400):                                  # power fails while it is being stored: the old or the new value, never anything else
        if k % 40 == 0: fresh(6144); old = 100
        new = r.randint(10, 150); L.sim_cut(r.randint(0, 9))
        try: run(go(new))
        except S.LinkError: pass
        L.sim_cut(-1); assert L.sim_boot(0) == 0; now = L.listen_get(); assert now in (old, new); old = now
    assert L.sim_violations() == 0

def t_listen():
    """The main loop's timing (as in app_step) over simulated weeks: how long is the label silent, is the watchdog fed, how many advertisements."""
    M = 2**32
    def simulate(t, days, ds, trial=False, searches=0, contacts=0, seed=1):
        r = random.Random(seed); L.listen_set(ds); t0 = t; end = t + int(days * 86400000); nxt = last = fed = t; n = silent = unfed = 0
        L.listen_start(t % M)
        ev = sorted([(t + r.randint(0, end - t), "s") for _ in range(searches)] + [(t + r.randint(0, end - t), "c") for _ in range(contacts)])
        while t < end:
            unfed = max(unfed, t - fed); fed = t
            while ev and ev[0][0] <= t:
                k = ev.pop(0)[1]
                if k == "c": L.listen_contact(t % M); nxt = t
            if t >= nxt:
                n += 1; silent = max(silent, t - last); last = t
                if searches and r.random() < searches / days / 86400 * 10: L.listen_searched(t % M)
                nxt = t + L.listen_period(t % M, trial) + r.randint(0, 7)
            t += max(1, L.listen_rest(nxt - t)) + 3
        return n, silent / 1000, unfed / 1000
    for ds in (10, 50, 100, 150, 0, 300, 65535):
        want = ds / 10 if 10 <= ds <= 150 else 10
        for start in (0, M - 3 * 3600000, M // 2 - 3600000):      # also over the moments where the 32 bit clock turns over
            n, silent, unfed = simulate(start, 0.5, ds)
            assert silent <= want + 0.03 and unfed <= 8.1, (ds, start, silent, unfed)
            assert abs(n - (1800 + (43200 - 180) / want)) < 0.05 * n + 60, (ds, n)
    n, silent, unfed = simulate(0, 60, 150); assert silent <= 15.03 and unfed <= 8.1      # 60 days
    n, silent, unfed = simulate(0, 0.5, 150, trial=True); assert silent <= 2.03
    # somebody searches all the time: at most 6 + 1 per 10 minutes
    L.listen_start(0); t = 200000; n = 0
    for k in range(86400): n += L.listen_searched(t); t += 1000
    assert 144 <= n <= 151, n
    L.listen_start(t % M); assert L.listen_period((t + 179000) % M, False) == 100 and L.listen_period((t + 181000) % M, False) != 100
    L.listen_contact((t + 400000) % M); assert L.listen_period((t + 519000) % M, False) == 500 and L.listen_period((t + 521000) % M, False) > 500

def t_connect():
    """Linux: find (one advertisement), wait for another, ask for the next within 20 s. 1 of 5 advertisements is not heard. Counts the tries of esl_send.py."""
    r = random.Random(7)
    def trial_(gap, fast, miss=0.2):
        t = r.random() * gap; hot = -1.0; stage = 0; begin = 0.0
        while True:
            if t - begin > (S.FIND_S if stage == 0 else 40): return None      # 40 s: Linux's limit for the whole connection
            if stage == 2 and t - asked > 20: return None
            if r.random() > miss:
                if stage == 0: stage = 1; begin = t + 1.0; hot = t + 6 if fast else -1; t += 1.0 if not fast else 0
                elif t >= begin:
                    if stage == 1: stage = 2; asked = t
                    else: return t
            t += 0.25 if t < hot else gap
    for gap in (2, 5, 10, 15):
        for fast in (True, False):
            x = [trial_(gap, fast) for _ in range(20000)]; ok = [v for v in x if v is not None]; p = len(ok) / len(x); fail = (1 - p) ** S.TRIES
            print(f"      every {gap:2} s, faster rhythm {'on ' if fast else 'off'}: connected after {statistics.mean(ok):4.1f} s on average, 95 % within {sorted(ok)[int(len(ok) * .95)]:4.1f} s; one try works {100 * p:5.1f} %, {S.TRIES} tries {100 * (1 - fail):7.3f} %")
            assert fail < 0.01

def t_battery():
    fresh(); path = f"{tmp}/battery.csv"; seen = []
    log, S.log = S.log, lambda *a: seen.append(" ".join(map(str, a)))
    try: s = run(S.send_picture(opener(), PIC, poll=0, battery_log=path))
    finally: S.log = log
    assert (s["rest_mv"], s["load_min_mv"]) == (3030, 2790) and s["load_samples"] >= 4 and 2790 < s["load_mean_mv"] < 2900, s
    assert "lowest 2790" in seen[-1] and len(open(path).read().splitlines()) == 2
    open(path, "a").write("broken,line\n"); assert S.battery_record(s, path) == [] and S.battery_record(s, "/nonexistent/x.csv") == []
    row = lambda rest, low, c=21: dict(time=0, rest_mv=rest, load_min_mv=low, load_mean_mv=low, load_samples=9, load_celsius=c, refresh_ms=0, uptime_s=0)
    w = S.battery_warnings; good = [row(3030, 2850 + k % 3 * 10) for k in range(20)]
    assert w([]) == [] and w(good) == [] and w(good + [row(3000, 2600, 5)] * 3) == []        # cold is no reason
    assert w(good + [row(3000, 2650)] * 2) == [] and "ageing" in w(good + [row(3000, 2650)] * 3)[0]
    assert "nearly empty" in w(good + [row(2790, 2700)])[0] and "weak" in " ".join(w(good + [row(2950, 2490)] * 2))

if __name__ == "__main__":
    parts = sys.argv[1:] or [k[2:] for k in globals() if k.startswith("t_")]
    for p in parts:
        globals()["t_" + p](); print("ok  ", p, flush=True)
