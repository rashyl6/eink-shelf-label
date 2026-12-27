#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes your label's key once: 32 random bytes in secret/key.hex. Never replaces one. Keep a copy somewhere safe: without it the label only listens to wires."""
import os, pathlib, secrets, sys
p = pathlib.Path(__file__).resolve().parent.parent / "secret/key.hex"
if p.exists(): sys.exit("there is a key already, nothing done")
p.parent.mkdir(mode=0o700, exist_ok=True)
with os.fdopen(os.open(p, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w") as f: f.write(secrets.token_hex(32) + "\n")
print("made", p, "- keep a copy outside this computer too, and never publish it")
