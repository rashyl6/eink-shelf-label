#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The picture. Writes picture.png and planes.bin (black plane, then red plane, 10560 bytes each).
Layout: 480 lines of 22 bytes, top bit first. black = 1/0, red = 0/1, white = 0/0. The panel shows line n at column 479-n."""
import math, pathlib, sys
from PIL import Image, ImageDraw, ImageFont
here = pathlib.Path(__file__).resolve().parent
W,H=480,176;K=(0,0,0);R=(200,0,0);S=(255,255,255)
im=Image.new('RGB',(W,H),S);d=ImageDraw.Draw(im);d.fontmode='1'
F=lambda n:ImageFont.truetype(sys.argv[1] if len(sys.argv)>1 else 'DejaVuSans-Bold.ttf',n)      # another font: give its file name
d.rectangle((0,0,W-1,H-1),outline=K,width=4)
d.text((26,14),'Hello from',font=F(44),fill=K)
d.text((24,64),'a label',font=F(74),fill=R)
cx,cy=412,72
def heart(s,c):
    d.polygon([(cx+s*16*math.sin(t)**3,cy-s*(13*math.cos(t)-5*math.cos(2*t)-2*math.cos(3*t)-math.cos(4*t))) for t in [i/200*2*math.pi for i in range(200)]],fill=c)
heart(3.1,K);heart(2.6,R)
im.save(here/'picture.png')
code={S:(0,0),K:(1,0),R:(0,1)}; p=[bytearray(W*22),bytearray(W*22)]
for x in range(W):
    for y in range(H):
        for k in (0,1):
            if code[im.getpixel((x,y))][k]: p[k][(W-1-x)*22+y//8]|=0x80>>y%8
(here/'planes.bin').write_bytes(p[0]+p[1]); print('planes', len(p[0]), len(p[1]))
