#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""usb_job.py through a pseudo terminal against the board's real USB code with a simulated chip (simboard.cpp)."""
import os, pathlib, pty, shutil, subprocess, sys, tempfile, threading, time, tty
HERE = pathlib.Path(__file__).resolve().parent; sys.path.insert(0, str(HERE.parent))
import usb_job as U
T = pathlib.Path(tempfile.mkdtemp(prefix="eslusb")); quiet = lambda *a: None
try:
    subprocess.run(["g++", "-std=c++17", "-O2", "-w", "-o", T / "simboard", HERE / "simboard.cpp"], check=True)
    class Board:
        def __init__(self, flash, *more): self.cmd = [T / "simboard", T / flash, *more]; self.master, self.slave = pty.openpty(); tty.setraw(self.slave); self.name = os.ttyname(self.slave)
        def on(self): self.p = subprocess.Popen(self.cmd, stdin=self.master, stdout=self.master); return self
        def off(self): self.p.kill(); self.p.wait()
    def go(b, job, want):
        s = U.job(b.name, job, "img", 120, quiet); assert s["stage"] == want, (job, s); return s
    b = Board("a").on()
    go(b, "verify", "differs"); assert go(b, "write", "written")["written"] == 4; go(b, "verify", "same"); go(b, "start", "started"); go(b, "enter", "started")
    assert U.ask(b.name, "go write other 5")["note"] == "other image" and U.ask(b.name, "go erase img 5")["note"] == "not understood" and U.ask(b.name, "nonsense" * 30, 1.0, 1) is None and U.ask(b.name, "?")
    b.off(); print("ok   write, verify, start and enter over USB; wrong image and unknown jobs refused")
    b = Board("b").on(); threading.Timer(1.5, lambda: (b.off(), b.on())).start()
    try: U.job(b.name, "write", "img", 60, quiet); print("     (it was faster than the power cut)")
    except (SystemExit, OSError) as e: print("     power cut:", e)
    time.sleep(1); go(b, "write", "written"); go(b, "verify", "same"); b.off(); print("ok   board loses its power while writing: the next run completes it")
    b = Board("c", "1").on(); go(b, "write", "secure-boot"); b.off(); assert set((T / "c").read_bytes()) == {255}; print("ok   chip that wants signed programs: stopped, nothing erased")
finally: shutil.rmtree(T)
