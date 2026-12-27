#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sends pictures and firmware to the e-ink label over Bluetooth LE (GPL-3.0-or-later). Runs on Linux; needs bluez and `pip install bleak pillow`.

  esl_send.py status
  esl_send.py picture file.png [--dither]     480x176; other sizes are fitted on white. Exit code 0 = the panel reported success
  esl_send.py update <folder>                 picks slotA.eslfw or slotB.eslfw, restarts, reconnects, confirms
  esl_send.py white | reboot | rollback
  esl_send.py interval <seconds>              how often the label listens when nothing happens, 1 to 15 s; 0 = its default, 10 s
  esl_send.py accept <folder> pictures|update|interrupt|crash      the tests in README.md, chapter 6

After every picture the battery voltages are added to --battery-log (default battery.csv next to this file); warnings begin with WARNING.

The key (64 hex characters) is read from --key, $ESL_KEY_FILE or key.hex next to this file. Protocol: fw/app/proto.h."""
import argparse, asyncio, csv, hashlib, hmac, os, statistics, struct, sys, time

SERVICE = "53455300-0400-4f45-5000-534c49444500"
RX, TX = "53455301-0400-4f45-5000-534c49444500", "53455302-0400-4f45-5000-534c49444500"
W, H = 480, 176
PAGE, CHUNK, WINDOW = 256, 16, 6
STATUS = {0: "ok", 1: "bad request", 2: "wrong key", 3: "busy", 4: "storage error", 5: "not allowed now", 6: "pages missing", 7: "content wrong"}
PANEL = {0: "ok", 1: "not ready", 2: "unexpected panel ID", 3: "panel memory unreadable", 4: "unexpected panel setting", 5: "no answer after the setting",
         6: "converter did not start", 7: "no refresh seen", 8: "refresh took too long", 9: "converter stop not confirmed", 10: "too cold or too warm"}
SHOW, CONFIRM, REBOOT, ROLLBACK, WHITE, HANG, INTERVAL = 1, 2, 3, 4, 5, 6, 7
# The label may be silent for 15 s (listen.h). Finding it takes one advertisement, connecting two more (Linux waits for one, then asks for the next), and one can be missed.
MAX_INTERVAL = 15
FIND_S, CONNECT_S = 3 * MAX_INTERVAL + 5, 3 * MAX_INTERVAL + 5
TRIES = 6

class LabelError(Exception):
    """The label said no: trying the same again does not help."""
class LinkError(Exception):
    """Radio trouble: worth another try."""

def log(*a):
    print(time.strftime("%H:%M:%S"), *a, flush=True)

# ---- picture: 480 lines of 22 bytes, top bit first; first plane black = 1, second plane red = 1. On the real label line 0
# lies at the right end, so column x goes to line 479 - x: byte = (479-x)*22 + y//8
def planes(path, dither=False):
    from PIL import Image
    im = Image.open(path)
    if im.mode in ("RGBA", "LA", "P"):
        im = im.convert("RGBA"); bg = Image.new("RGBA", im.size, "white"); im = Image.alpha_composite(bg, im)
    im = im.convert("RGB")
    if im.size != (W, H):
        im.thumbnail((W, H), Image.LANCZOS)
        full = Image.new("RGB", (W, H), "white"); full.paste(im, ((W - im.width) // 2, (H - im.height) // 2)); im = full
    pal = Image.new("P", (1, 1)); pal.putpalette([255, 255, 255, 0, 0, 0, 200, 0, 0] + [255, 255, 255] * 253)
    q = im.quantize(palette=pal, dither=Image.Dither.FLOYDSTEINBERG if dither else Image.Dither.NONE)
    px, out = q.load(), [bytearray(W * 22), bytearray(W * 22)]
    for x in range(W):
        for y in range(H):
            c = px[x, y]
            if c in (1, 2):
                out[c - 1][(W - 1 - x) * 22 + y // 8] |= 0x80 >> (y % 8)
    return bytes(out[0] + out[1])

class Label:
    """One connection. `link` has: async write(bytes, response), and puts notifications into the queue it is given."""
    def __init__(self, link, key):
        self.link, self.key, self.ctr, self.nonce, self.q = link, key, 0, None, link.queue

    async def wait(self, ops, timeout):
        end = time.monotonic() + timeout
        while True:
            left = end - time.monotonic()
            if left <= 0:
                raise asyncio.TimeoutError
            m = await asyncio.wait_for(self.q.get(), left)
            if m is None:
                raise LinkError("connection lost")
            if m[0] in ops:
                return m

    async def ask(self, msg, ops, timeout=4.0, tries=3):
        for _ in range(tries):
            await self.link.write(msg, True)
            try:
                return await self.wait(ops, timeout)
            except asyncio.TimeoutError:
                pass
        raise LinkError(f"no answer to {msg[0]:02x}")

    async def hello(self):
        m = await self.ask(b"\x01", (0x81,))
        if m[1] != 1:
            raise LabelError(f"unknown protocol {m[1]}")
        self.nonce = m[2:18]

    def signed(self, body):
        self.ctr += 1
        if self.ctr > 255:
            raise LinkError("too many commands on one connection")
        body += bytes([self.ctr])
        return body + hmac.new(self.key, self.nonce + body, hashlib.sha256).digest()[:8]

    async def command(self, cmd, arg=0):
        for _ in range(3):
            await self.link.write(self.signed(struct.pack("<BBI", 0x20, cmd, arg)), True)      # a new counter for every try
            try:
                m = await self.wait((0xA0,), 4)
                break
            except asyncio.TimeoutError:
                continue
        else:
            raise LinkError("no answer to a command")
        return m[2]

    async def must(self, cmd, what, arg=0):
        st = await self.command(cmd, arg)
        if st:
            raise LabelError(f"{what}: {STATUS.get(st, st)}")

    async def status(self):
        a = await self.ask(b"\x02", (0x82,))
        b = await self.wait((0x83,), 3)
        c = await self.wait((0x84,), 3)
        f = a[4]
        listen, rest, low, mean, samples = struct.unpack_from("<H", c, 1)[0], *struct.unpack_from("<HHHH", c, 4)
        return dict(version=struct.unpack_from("<H", a, 1)[0], slot="AB"[a[3] & 1], trial=bool(f & 1), picture=bool(f & 2), panel_busy=bool(f & 4), spare_ok=bool(f & 32), panel_answers=c[15:20].hex(),
                    flash_chip=f"{b[11]:02x}{b[10]:02x}{b[9]:02x}" if f & 8 else None, nfc=bool(f & 16), millivolt=struct.unpack_from("<H", a, 5)[0],
                    celsius=struct.unpack_from("<b", a, 7)[0], panel=PANEL.get(a[8], a[8]), refresh_ms=struct.unpack_from("<H", a, 9)[0], panel_runs=a[11],
                    uptime_s=struct.unpack_from("<I", a, 12)[0], reset_cause=a[16], crashes=a[17], taps=a[18], rssi=struct.unpack_from("<b", a, 19)[0],
                    stored=b[1:5].hex(), shown=b[5:9].hex(), panel_id=struct.unpack_from("<H", b, 12)[0], panel_setting=struct.unpack_from("<H", b, 14)[0],
                    other_version=struct.unpack_from("<H", b, 16)[0],
                    interval_s=listen / 10, rhythm={0: "normal", 1: "after a start", 2: "after a contact", 3: "searched for"}.get(c[3], c[3]),
                    rest_mv=rest, load_min_mv=low, load_mean_mv=mean, load_samples=samples, load_celsius=c[12], searches=struct.unpack_from("<H", c, 13)[0])

    async def upload(self, kind, data, stop_after=None):
        """Returns when the label has checked the complete content in its own memory."""
        for _ in range(3):
            await self.link.write(self.signed(struct.pack("<BBI", 0x10, kind, len(data))), True)
            try:
                m = await self.wait((0x90,), 15)
            except asyncio.TimeoutError:
                continue
            if m[1] == 3:                                   # busy: perhaps with our first BEGIN, whose answer is on its way
                try:
                    m = await self.wait((0x90,), 15)
                except asyncio.TimeoutError:
                    continue
            break
        else:
            raise LinkError("no answer to BEGIN")
        if m[1]:
            raise LabelError(f"upload refused: {STATUS.get(m[1], m[1])}")
        pages = (len(data) + PAGE - 1) // PAGE
        done, sent, silent = 0, 0, 0
        async def send(page, mask=0):
            for k in range(16):
                part = data[page * PAGE + k * CHUNK:page * PAGE + (k + 1) * CHUNK]
                if part and not mask >> k & 1:
                    await self.link.write(struct.pack("<BH", 0x11, page * 16 + k) + part.ljust(CHUNK, b"\xff"), False)
            await self.link.write(struct.pack("<BH", 0x12, page), False)
        while done < pages:
            if stop_after is not None and done >= stop_after:
                raise LinkError("stopped on purpose")
            while sent < pages and sent < done + WINDOW:
                await send(sent); sent += 1
            try:
                m = await self.wait((0x92, 0x93), 1.5)
            except asyncio.TimeoutError:
                silent += 1
                if silent > 8:
                    raise LinkError("the label stopped answering")
                await self.link.write(struct.pack("<BH", 0x12, done), True)
                continue
            silent = 0
            page = struct.unpack_from("<H", m, 1)[0]
            if m[0] == 0x93:
                await send(page, struct.unpack_from("<H", m, 3)[0])
            elif m[3]:
                raise LinkError(f"page {page}: {STATUS.get(m[3], m[3])}")
            elif page >= done:
                done = page + 1
        digest = hashlib.sha256(data).digest()
        mac = hmac.new(self.key, self.nonce + b"END" + struct.pack("<BI", kind, len(data)) + digest, hashlib.sha256).digest()[:16]
        m = await self.ask(b"\x13" + mac, (0x94,), 10)
        if m[1]:
            raise LinkError(f"content check: {STATUS.get(m[1], m[1])}")
        return digest

# ---- battery. All limits are guesses until this label has a history of its own.
FIELDS = ["time", "rest_mv", "load_min_mv", "load_mean_mv", "load_samples", "load_celsius", "refresh_ms", "uptime_s"]
def battery_warnings(rows):
    """rows: dicts of ints, oldest first, one per picture. The rest voltage of this cell stays flat until it is nearly empty, so the drop under load is watched too."""
    rows = [r for r in rows if r["rest_mv"] and r["load_samples"]]
    if not rows:
        return []
    out, last = [], rows[-1]
    if last["rest_mv"] <= 2800:
        out.append(f"battery nearly empty: {last['rest_mv']} mV at rest")
    two = rows[-2:]
    if all(r["load_min_mv"] <= 2500 for r in two) and (len(two) == 2 or last["load_min_mv"] <= 2400):
        out.append(f"battery weak: falls to {last['load_min_mv']} mV during a picture")
    warm = [r["rest_mv"] - r["load_min_mv"] for r in rows if r["load_celsius"] >= 15]      # cold makes every battery weaker for a while
    if len(warm) >= 8 and last["load_celsius"] >= 15:
        usual, now = statistics.median(warm[:5]), min(warm[-3:])
        if now >= 1.6 * usual and now - usual >= 80:
            out.append(f"battery ageing: drops {now} mV during a picture, {usual:.0f} mV when it was new here")
    return out

def battery_record(s, path):
    if not path or not s["load_samples"]:
        return []
    try:
        new = not os.path.exists(path)
        with open(path, "a", newline="") as f:
            w = csv.writer(f)
            if new:
                w.writerow(FIELDS)
            w.writerow([int(time.time())] + [s[k] for k in FIELDS[1:]])
        with open(path, newline="") as f:
            rows = []
            for r in csv.DictReader(f):
                try:
                    rows.append({k: int(r[k]) for k in FIELDS})
                except (TypeError, ValueError, KeyError):
                    pass                                    # a damaged line must not stop anything
    except OSError as e:
        log(f"battery log: {e}")
        return []
    return battery_warnings(rows)

# ---- jobs; `open_label` is an async context manager that gives a Label after hello()
async def retry(job, tries, what):
    for n in range(1, tries + 1):
        try:
            return await job()
        except (LinkError, asyncio.TimeoutError, OSError) as e:
            log(f"{what}: try {n} of {tries} failed: {e or type(e).__name__}")
            if n == tries:
                raise LinkError(f"{what}: gave up after {tries} tries")
            await asyncio.sleep(2 * n)

async def send_picture(open_label, data, tries=TRIES, poll=3.0, battery_log=None):
    want = hashlib.sha256(data).digest()[:4].hex()
    async def store():
        async with open_label() as l:
            s = await l.status()
            if s["trial"]:                                      # the spare took over after crashes: it can be reached and knows the key, so it is good
                log("WARNING the label had changed to its spare program; confirming it")
                await l.must(CONFIRM, "confirm")
            if s["stored"] != want or not s["picture"]:
                await l.upload(1, data)
    await retry(store, tries, "store the picture")
    log("the picture is stored and checked")
    state = {"runs": None}
    async def show():
        async with open_label() as l:
            s = await l.status()
            if state["runs"] is None or (s["panel_runs"] == state["runs"] and not s["panel_busy"]):
                state["runs"] = s["panel_runs"]                # not started yet (or the command never arrived): a refresh is never repeated blindly
                await l.must(SHOW, "show")
            for _ in range(60):
                await asyncio.sleep(poll)
                s = await l.status()
                if not s["panel_busy"] and s["panel_runs"] != state["runs"]:
                    if s["panel"] != "ok":
                        raise LabelError(f"panel: {s['panel']}")
                    if s["shown"] != want:
                        raise LabelError("the label does not confirm this picture")
                    return s
            raise LinkError("the panel did not finish")
    s = await retry(show, tries, "show the picture")
    log(f"shown, refresh {s['refresh_ms'] / 1000:.1f} s, battery {s['rest_mv']} mV before, lowest {s['load_min_mv']} mV during the picture")
    for w in battery_record(s, battery_log):
        log("WARNING", w)
    if not s["spare_ok"]:
        log("WARNING the spare program is damaged: send an update soon")
    return s

async def update(open_label, images, tries=TRIES, stop_after=None):
    """images: {'A': bytes, 'B': bytes}"""
    async def load():
        async with open_label() as l:
            s = await l.status()
            if s["trial"]:
                if s["version"] == struct.unpack_from("<I", images[s["slot"]], 8)[0]:
                    return s["slot"]                            # it had already restarted, only the answer got lost
                await l.must(CONFIRM, "confirm")                # left over from earlier: it can be reached and knows the key
            to = "B" if s["slot"] == "A" else "A"
            log(f"running version {s['version']} in slot {s['slot']}, sending {len(images[to])} bytes to slot {to}")
            await l.upload(2, images[to], stop_after)
            await l.must(REBOOT, "restart")
            return to
    to = await retry(load, tries, "send the firmware")
    version = struct.unpack_from("<I", images[to], 8)[0]
    log("stored and checked, the label restarts")
    async def confirm():
        async with open_label() as l:
            s = await l.status()
            if s["slot"] != to:
                raise LabelError(f"the label went back to slot {s['slot']}, version {s['version']}: the new version does not work")
            if s["trial"]:
                await l.must(CONFIRM, "confirm")
                s = await l.status()
            if s["trial"] or s["version"] != version:
                raise LinkError("not confirmed")
            return s
    await asyncio.sleep(4)
    s = await retry(confirm, 8, "confirm")
    log(f"version {s['version']} runs in slot {s['slot']} and is confirmed; the old one stays as a spare")
    return s

async def rollback(open_label, tries=TRIES):
    """Leaves a trial, or tries the spare program; that one also has to be confirmed, otherwise the label comes back by itself after 10 minutes."""
    async def ask():
        async with open_label() as l:
            s = await l.status()
            await l.must(ROLLBACK, "rollback")
            return s["slot"]
    old = await retry(ask, tries, "rollback")
    await asyncio.sleep(4)
    async def confirm():
        async with open_label() as l:
            s = await l.status()
            if s["slot"] == old:
                raise LinkError("still the same program")
            if s["trial"]:
                await l.must(CONFIRM, "confirm")
            return await l.status()
    s = await retry(confirm, 8, "confirm")
    log(f"version {s['version']} runs in slot {s['slot']}")
    return s

# ---- Bluetooth (bleak)
class BleakLink:
    def __init__(self, address):
        self.address, self.queue = address, asyncio.Queue()
    async def __aenter__(self):
        from bleak import BleakClient, BleakScanner
        from bleak.exc import BleakError
        self.err = BleakError
        try:
            if self.address:
                d = await BleakScanner.find_device_by_address(self.address, timeout=FIND_S)
            else:
                d = await BleakScanner.find_device_by_filter(lambda _, a: SERVICE in (a.service_uuids or []), timeout=FIND_S)
            if not d:
                raise LinkError(f"label not found (not heard for {FIND_S} s; it speaks at least every {MAX_INTERVAL} s)")
            self.c = BleakClient(d, disconnected_callback=lambda _: self.queue.put_nowait(None), timeout=CONNECT_S)
            await self.c.connect()
            await self.c.start_notify(TX, lambda _, v: self.queue.put_nowait(bytes(v)))
        except BaseException as e:
            if getattr(self, "c", None):
                await self.__aexit__()                          # a half-made connection would keep the label busy
            if isinstance(e, BleakError):
                raise LinkError(str(e))
            raise
        return self
    async def __aexit__(self, *a):
        try:
            await self.c.disconnect()
        except Exception:
            pass
    async def write(self, d, response):
        try:
            await self.c.write_gatt_char(RX, d, response=response)
        except self.err as e:
            raise LinkError(str(e))

def opener(address, key):
    class Open:
        async def __aenter__(self):
            self.l = BleakLink(address)
            await self.l.__aenter__()
            try:
                x = Label(self.l, key); await x.hello(); return x
            except BaseException:
                await self.l.__aexit__(); raise
        async def __aexit__(self, *a):
            await self.l.__aexit__(*a)
    return Open

def load_images(folder):
    return {s: open(os.path.join(folder, f"slot{s}.eslfw"), "rb").read() for s in "AB"}

async def accept(op, a, what):
    if what == "pictures":
        from PIL import Image, ImageDraw
        for n in range(1, 6):
            im = Image.new("RGB", (W, H), "white"); d = ImageDraw.Draw(im)
            d.rectangle((0, 0, W - 1, H - 1), outline="black", width=4)
            for k in range(n):
                d.rectangle((20 + k * 90, 40, 90 + k * 90, 130), fill=(200, 0, 0) if k % 2 else "black")
            p = os.path.join(a.folder, f"accept{n}.png"); im.save(p)
            await send_picture(op, planes(p)); log(f"PASS picture {n} of 5")
    elif what == "update":
        await update(op, load_images(a.folder)); log("PASS update")
    elif what == "interrupt":
        try:
            await update(op, load_images(a.folder), tries=1, stop_after=100)
        except LinkError:
            pass
        async def look():
            async with op() as l:
                before = await l.status()
                await l.must(REBOOT, "restart")
            return before
        before = await retry(look, 5, "reconnect")
        await asyncio.sleep(4)
        async def again():
            async with op() as l:
                return await l.status()
        after = await retry(again, 8, "reconnect after the restart")
        ok = after["slot"] == before["slot"] and after["version"] == before["version"] and not after["trial"]
        log("PASS the old version still runs" if ok else f"FAIL {after}")
        if not ok:
            return 1
        await update(op, load_images(a.folder)); log("PASS a full update works afterwards")
    elif what == "crash":
        async def hang():
            async with op() as l:
                await l.link.write(l.signed(struct.pack("<BBI", 0x20, HANG, 0x474E4148)), True)
        await retry(hang, 3, "hang"); log("the program hangs now; the watchdog should restart it within 16 s")
        await asyncio.sleep(20)
        async def back():
            async with op() as l:
                return await l.status()
        s = await retry(back, 8, "reconnect")
        log("PASS" if s["reset_cause"] & 8 and s["uptime_s"] < 120 else "FAIL", s)
    return 0

async def run(a):
    path = a.key or os.environ.get("ESL_KEY_FILE") or os.path.join(os.path.dirname(os.path.abspath(__file__)), "key.hex")
    op = opener(a.address, bytes.fromhex(open(path).read().strip()))
    if a.job == "picture":
        await send_picture(op, planes(a.what[0], a.dither), battery_log=a.battery_log)
    elif a.job == "update":
        await update(op, load_images(a.what[0]))
    elif a.job == "accept":
        a.folder = a.what[0]
        return await accept(op, a, a.what[1])
    elif a.job == "rollback":
        await rollback(op)
    else:
        if a.job == "interval":
            seconds = float(a.what[0])
            if seconds and not 1 <= seconds <= MAX_INTERVAL:
                raise LabelError(f"the interval has to be 1 to {MAX_INTERVAL} s, or 0 for the default")
        async def one():
            async with op() as l:
                if a.job == "status":
                    for k, v in (await l.status()).items():
                        print(f"{k:14} {v}")
                elif a.job == "interval":
                    await l.must(INTERVAL, "interval", round(seconds * 10))
                    log(f"listens every {(await l.status())['interval_s']:g} s from now on")
                else:
                    await l.must({"white": WHITE, "reboot": REBOOT}[a.job], a.job)
        await retry(one, TRIES, a.job)
    return 0

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("job", choices=["status", "picture", "update", "white", "reboot", "rollback", "interval", "accept"])
    p.add_argument("what", nargs="*")
    p.add_argument("--battery-log", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "battery.csv"))
    p.add_argument("--address"); p.add_argument("--key"); p.add_argument("--dither", action="store_true")
    try:
        sys.exit(asyncio.run(run(p.parse_args())))
    except (LabelError, LinkError) as e:
        log("FAILED:", e); sys.exit(1)
