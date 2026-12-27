"""Pretend board for read.py and the page. Port 18080 + state: 0 no contact, 1 almost, 2 locked, 3 open, 4 open but the
first flash copy is wrong, 5 copying."""
import http.server, json, pathlib, random, re, threading, urllib.parse
page = re.search(r'R"HTML\((.*)\)HTML"', (pathlib.Path(__file__).parent.parent / "src/page.h").read_text(), re.S)[1].encode()
base = dict(version=4, contact=False, done=False, message="no contact", dumping="", dumpPercent=0)
seen = dict(base, contact=True, dpidr="0x6BA02477", message="contact lost")
done = dict(seen, done=True, message="ok", locked=True, eraseUnlockAllowed=True, family="EFR32xG22", seFirmware="1.2.14")
opened = dict(done, locked=False, part="EFR32FG22, device number 121", flashKB=256)
states = [base, seen, done, opened, opened, dict(opened, dumping="flash", dumpPercent=42)]
data = {"flash": random.Random(1).randbytes(262144), "user": bytes(1024), "info": random.Random(2).randbytes(1024)}
def serve(i):
    count = [0]
    class H(http.server.BaseHTTPRequestHandler):
        def log_message(self, *a): pass
        def do_GET(self):
            u = urllib.parse.urlparse(self.path); b = page
            if u.path == "/s": b = json.dumps(states[i]).encode()
            if u.path == "/dump":
                if not self.headers.get("Authorization"): self.send_error(401); return
                r = urllib.parse.parse_qs(u.query)["r"][0]; b = data[r]
                if r == "flash":
                    count[0] += 1
                    if i == 4 and count[0] == 1: b = b"X" + b[1:]
            self.send_response(200); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    http.server.ThreadingHTTPServer(("127.0.0.1", 18080 + i), H).serve_forever()
for i in range(6): threading.Thread(target=serve, args=(i,)).start()
