#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Starts ONE job on the board over the USB cable and shows its log. Only standard Python, Linux. The board needs ./flash.sh cable first.

  usb_job.py write | verify | start | enter [--port /dev/ttyACM0]        what they do: see run.sh. "write" changes the label.

An answer line is '@' + CRC-32 (8 hex digits) + ' ' + text; anything else on the line (start-up messages) is ignored. Protocol: src/usblink.h."""
import argparse, glob, json, os, pathlib, secrets, select, sys, termios, time, zlib

def answers(buf):
    for raw in buf.split(b"\n"):
        at = raw.rfind(b"@"); raw = raw[at:].strip()
        if at >= 0 and len(raw) > 10 and raw[9:10] == b" ":
            try:
                if int(raw[1:9], 16) == zlib.crc32(raw[10:]): yield raw[10:].decode("utf-8", "replace")
            except ValueError: pass

def ask(port, words, timeout=6.0, tries=3):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        t = termios.tcgetattr(fd)
        t[0] = t[1] = t[3] = 0; t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL       # no HUPCL: closing leaves the control lines alone
        termios.tcsetattr(fd, termios.TCSANOW, t); termios.tcflush(fd, termios.TCIFLUSH)
        for _ in range(tries):
            os.write(fd, b"\n" + words.encode() + b"\n"); buf = b""; end = time.monotonic() + timeout
            while time.monotonic() < end:
                if select.select([fd], [], [], 0.2)[0]:
                    try: got = os.read(fd, 4096)
                    except BlockingIOError: continue
                    if not got: raise OSError("the board went away")
                    buf += got
                lines = list(answers(buf[:buf.rfind(b"\n") + 1]))
                if words.startswith("log"):
                    if lines and lines[-1].startswith("E "):
                        body = [x[2:].split(" ", 1) for x in lines if x.startswith("L ")]; total, first = int(lines[-1][2:]), int(words.split()[1])
                        if [int(x[0]) for x in body] == list(range(first, min(total, first + 20))):
                            return {"total": total, "lines": [x[1] if len(x) > 1 else "" for x in body]}
                        break
                elif lines and lines[-1].startswith("{"): return json.loads(lines[-1])
        return None
    finally: os.close(fd)

def job(port, name, image, limit=900, show=print):
    """-> the board's last state. The same token twice starts nothing twice, so asking again after a lost answer is safe."""
    s = ask(port, "?")
    if not s: raise SystemExit("the board does not answer: is ./flash.sh cable done?")
    if s["image"] != image: raise SystemExit("the board holds another image: build and flash the writer again")
    if s["stage"] == "running": raise SystemExit("a job is running already")
    token = secrets.randbelow(2**32 - 1) + 1; s = ask(port, f"go {name} {image} {token}")
    if not s or s["token"] != token: raise SystemExit(f"not started: {s and s['note']}")
    seen, end, last = 0, time.monotonic() + limit, ""
    while time.monotonic() < end:
        s = ask(port, "?")
        if not s or s["token"] != token: raise SystemExit("the board has restarted: run the job again, it goes on where it stopped")
        while (r := ask(port, f"log {seen}")) and r["lines"]:
            for x in r["lines"]: show("  " + x)
            seen += len(r["lines"])
        if s["stage"] != "running": return s
        if s["doing"] != last: last = s["doing"]; show(f"{last} ...")
        time.sleep(0.5)
    raise SystemExit("no result in time")

if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("job", choices=["write", "verify", "start", "enter"]); p.add_argument("--port"); a = p.parse_args()
    port = a.port
    if not port:
        found = glob.glob("/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_*")
        if len(found) != 1: sys.exit(f"found {len(found)} boards: name one with --port")
        port = found[0]
    s = job(port, a.job, (pathlib.Path(__file__).resolve().parent / "gen/id").read_text().strip()); print("result:", s["stage"])
    sys.exit(s["stage"] not in ("written", "same", "started"))
