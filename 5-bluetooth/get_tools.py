#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fetch the build tools for the label firmware (about 5.6 GB) to $EFR_BUILD, default ~/efr-build. Writes only into new, empty folders; never replaces anything.

- slc + ARM gcc: three layers of the public image ghcr.io/nabucasa/silabs-firmware-builder (the one SESoid's workflow uses),
  each unpacked in its own folder, sha256 checked while streaming.
- Gecko SDK 4.4.1: shallow, partial, sparse clone from GitHub (no LFS files).
"""
import hashlib, json, os, shutil, subprocess, sys, tarfile, urllib.request

B = os.environ.get("EFR_BUILD") or os.path.expanduser("~/efr-build")
REPO = "nabucasa/silabs-firmware-builder"
LAYERS = {
    "silabs": "a9f1f410471fc505251e5336d5b67811a680ff142428b8747ba8e3126c80ea4d",
    "toolchains": "617c02178931a6c079a464bb3b183085c8305033851a91245d5ac89f1a6c5077",
    "pythons": "2e8587fe1379fde879940716cf7d2a8e7c59e125eae54d6da771893d6033f040",
}

class Hashing:
    def __init__(self, f):
        self.f, self.h, self.n = f, hashlib.sha256(), 0
    def read(self, n=-1):
        d = self.f.read(n)
        self.h.update(d); self.n += len(d)
        return d

def layer(name, digest):
    out = f"{B}/layer-{name}"
    if os.path.exists(out):
        print(name, "already there"); return
    if shutil.disk_usage(B).free < 8 * 2**30:
        sys.exit("less than 8 GB free: stopped")
    tok = json.load(urllib.request.urlopen(f"https://ghcr.io/token?scope=repository:{REPO}:pull"))["token"]
    rq = urllib.request.Request(f"https://ghcr.io/v2/{REPO}/blobs/sha256:{digest}")
    rq.add_unredirected_header("Authorization", f"Bearer {tok}")
    os.mkdir(out)
    with urllib.request.urlopen(rq) as r:
        h = Hashing(r)
        with tarfile.open(fileobj=h, mode="r|*") as t:
            t.extractall(out, filter="tar")
        while h.read(1 << 20):
            pass
    ok = h.h.hexdigest() == digest
    print(name, h.n // 10**6, "MB", "checksum ok" if ok else "CHECKSUM WRONG, do not use", flush=True)
    if not ok:
        sys.exit(1)

def sdk():
    d = f"{B}/gecko_sdk"
    if os.path.exists(d):
        print("sdk already there"); return
    env = dict(os.environ, GIT_LFS_SKIP_SMUDGE="1", HOME=os.path.expanduser("~"))
    run = lambda *a: subprocess.run(a, check=True, env=env)
    run("git", "clone", "-q", "--depth", "1", "--filter=blob:none", "--no-checkout", "-b", "v4.4.1",
        "https://github.com/SiliconLabs/gecko_sdk.git", d)
    run("git", "-C", d, "sparse-checkout", "set", "--cone", "platform", "hardware", "util/third_party/crypto")
    run("git", "-C", d, "checkout", "-q", "v4.4.1")
    print("sdk ok", flush=True)

if __name__ == "__main__":
    os.makedirs(B, exist_ok=True)
    sdk()
    for n, d in LAYERS.items():
        layer(n, d)
    print("ALL DONE", flush=True)
