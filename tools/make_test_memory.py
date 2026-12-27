#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Makes a pretend panel memory for the simulations: random bytes, with only the marks and the checksum that panel.c looks for.
The real memory belongs to the panel's maker and is not in this repository.   usage: make_test_memory.py <panel.c> <output file>"""
import pathlib, random, re, sys
SIZE, SETTING_AT, M = 0x0FB6, 0x0FB4, 0xFFFFFFFF
def step(s, b): return ((s << 5 | s >> 27) + b) & M
def back(s, b): s = (s - b) & M; return (s >> 5 | s << 27) & M
def make(source):
    want = int(re.search(r"#define OTP_SUM 0x([0-9A-Fa-f]{8})u", pathlib.Path(source).read_text())[1], 16)
    r = random.Random(1); d = bytearray(r.randbytes(SIZE))
    d[0:2] = b"\xA5\xA5"; d[8] &= 0xCF; d[SETTING_AT:] = b"\xCF\x0D"
    a = SETTING_AT - 8                                 # eight free bytes: four forwards and four backwards until they meet
    s = 0
    for b in d[:a]: s = step(s, b)
    e = want
    for b in reversed(d[a + 8:]): e = back(e, b)
    seen = {}
    for _ in range(300000):
        t = r.randbytes(4); x = s
        for b in t: x = step(x, b)
        seen[x] = t
    while True:
        t = r.randbytes(4); x = e
        for b in reversed(t): x = back(x, b)
        if x in seen: d[a:a + 8] = seen[x] + t; break
    x = 0
    for b in d: x = step(x, b)
    assert x == want
    return bytes(d)
if __name__ == "__main__": pathlib.Path(sys.argv[2]).write_bytes(make(sys.argv[1]))
