# SPDX-License-Identifier: GPL-3.0-or-later
"""The real panel shows data line n at column 479-n (seen on a photo of the label). Is the picture the right way round?"""
import pathlib, sys
from PIL import Image, ImageOps
root = pathlib.Path(__file__).resolve().parent.parent
W, H = 480, 176
COL = {(0, 0): (255, 255, 255), (1, 0): (0, 0, 0), (0, 1): (200, 0, 0), (1, 1): (200, 0, 0)}
def real(b):
    im = Image.new("RGB", (W, H)); px = im.load()
    for n in range(W):
        for y in range(H): px[W - 1 - n, y] = COL[tuple(b[k * 10560 + n * 22 + y // 8] >> 7 - y % 8 & 1 for k in (0, 1))]
    return im
bad = 0
def want(ok, t):
    global bad; bad += not ok; print("ok  " if ok else "FAIL", t)
same = lambda a, b: a.tobytes() == b.tobytes()
design = Image.open(root / "panel/picture.png").convert("RGB")
want(same(real((root / "panel/planes.bin").read_bytes()), design), "the data on the real panel: the design, readable")
# asymmetric pattern through the same packing code as the picture: F shape, red corner, steps
t = Image.new("RGB", (W, H), (255, 255, 255)); K, R = (0, 0, 0), (200, 0, 0)
for box, c in (((20, 20, 40, 150), K), ((20, 20, 120, 40), K), ((20, 75, 90, 95), K), ((440, 0, 479, 25), R), ((300, 160, 330, 175), R), ((200, 100, 207, 103), K), ((1, 175, 1, 175), K)): t.paste(c, (box[0], box[1], box[2] + 1, box[3] + 1))
src = (root / "panel/picture.py").read_text(); pack = src[src.index("code={S"):src.index("(here/'planes.bin')")]
env = dict(W=W, H=H, S=(255, 255, 255), K=K, R=R, im=t); exec(pack, env); pt = bytes(env["p"][0] + env["p"][1])
want(same(real(pt), t) and not any(same(real(pt), o) for o in (ImageOps.mirror(t), ImageOps.flip(t), t.rotate(180))), "asymmetric pattern: right way round, not mirrored, upside down or turned")
print("ALL PASSED" if not bad else f"{bad} FAILED"); sys.exit(bad > 0)
