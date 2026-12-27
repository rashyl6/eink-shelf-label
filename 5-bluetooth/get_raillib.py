#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fetch the one large file the build needs (RAIL radio library for EFR32xG22) out of the official gecko-sdk.zip release on GitHub,
with range requests (the zip is 1 GB), and check it against the sha256 in the SDK repository. Never replaces a file."""
import hashlib, io, os, urllib.request, zipfile
OID = "4b87147c35f67485111601601f4860d0ee169ccde7307e3f7e1031cd03e82221"
OUT = (os.environ.get("EFR_BUILD") or os.path.expanduser("~/efr-build")) + "/lib/librail_efr32xg22_gcc_release.a"
URL = "https://github.com/SiliconLabs/gecko_sdk/releases/download/v4.4.1/gecko-sdk.zip"
NAME = "platform/radio/rail_lib/autogen/librail_release/librail_efr32xg22_gcc_release.a"

class Http(io.RawIOBase):
    def __init__(self, url):
        with urllib.request.urlopen(urllib.request.Request(url, method="HEAD")) as r:
            self.url, self.size = r.url, int(r.headers["Content-Length"])
        self.pos = 0
    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.pos
    def seek(self, o, w=0):
        self.pos = o if w == 0 else self.pos + o if w == 1 else self.size + o
        return self.pos
    def readinto(self, b):
        if self.pos >= self.size: return 0
        end = min(self.size, self.pos + len(b)) - 1
        rq = urllib.request.Request(self.url, headers={"Range": f"bytes={self.pos}-{end}"})
        d = urllib.request.urlopen(rq).read()
        b[:len(d)] = d; self.pos += len(d)
        return len(d)

z = zipfile.ZipFile(io.BufferedReader(Http(URL), 4 << 20))
n = [i for i in z.namelist() if i.endswith(NAME)]
data = z.read(n[0])
assert hashlib.sha256(data).hexdigest() == OID, "checksum mismatch"
os.makedirs(os.path.dirname(OUT), exist_ok=True)
with open(OUT, "xb") as f:
    f.write(data)
print("ok", len(data))
