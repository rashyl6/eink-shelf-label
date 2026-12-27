#!/usr/bin/env python3
"""Read the label chip through the XIAO (read-only): wait for a result, save it, and if the chip is open copy flash,
user data and device info. Everything lands in backup/<time>/, readable only by you: it holds the chip's unique ID.
  ./read.py <address of the board> [minutes to wait, default 10]"""
import base64, hashlib, json, os, pathlib, re, sys, time, urllib.request
here = pathlib.Path(__file__).resolve().parent
if len(sys.argv) < 2: sys.exit(__doc__)
ip = sys.argv[1]
end = time.time() + 60 * float(sys.argv[2] if len(sys.argv) > 2 else 10)
page = os.environ.get("SWD_PAGE", f"http://{ip}")
dump = os.environ.get("SWD_DUMP", f"http://{ip}:81")
s = {}
while True:
    try:
        s = json.load(urllib.request.urlopen(page + "/s", timeout=5))
        if s.get("version") != 4: sys.exit("the board does not run version 4")
        if s.get("done"): break
    except (OSError, ValueError) as e: s = {"message": str(e)}
    if time.time() > end: sys.exit("no result from the chip: " + str(s.get("message")))
    time.sleep(2)
os.umask(0o077)
out = pathlib.Path(os.environ.get("SWD_OUT", here / "backup")) / time.strftime("%Y%m%d-%H%M%S")
out.mkdir(parents=True)
(out / "status.json").write_text(json.dumps(s, indent=1))
print(json.dumps(s, indent=1))
if s["locked"]:
    print("LOCKED: nothing can be copied. Unlock by erase allowed:", s["eraseUnlockAllowed"]); sys.exit()
pw = os.environ.get("OTA_PASS") or re.search(r"^OTA_PASS=['\"]?([^'\"\n]+)", (here.parent / "config.env").read_text(), re.M)[1]
auth = {"Authorization": "Basic " + base64.b64encode(f"swdfinder:{pw}".encode()).decode()}
def get(r):
    return urllib.request.urlopen(urllib.request.Request(f"{dump}/dump?r={r}", headers=auth), timeout=60).read()
bad = []
for r in ("info", "user", "flash"):
    for attempt in range(4):
        try:
            a, b = get(r), get(r)
            want = s["flashKB"] * 1024 if r == "flash" else 1024
            if a == b and len(a) == want: break  # the same twice and complete
            why = "two copies differ" if len(a) == len(b) == want else "incomplete"
        except Exception as e: why = str(e)
        print(f"{r}: {why}, trying again"); time.sleep(3)
    else: bad.append(r); continue
    (out / f"{r}.bin").write_bytes(a)
    print(f"{r}: {len(a)} bytes, read twice, sha256 {hashlib.sha256(a).hexdigest()[:16]}")
print("saved in", out)
if bad: sys.exit("NOT complete, missing: " + ", ".join(bad))
