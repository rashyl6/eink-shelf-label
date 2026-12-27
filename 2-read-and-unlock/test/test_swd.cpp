// SPDX-License-Identifier: GPL-3.0-or-later
// Simulated EFR32FG22 debug port (ADIv5.2 rules + Silicon Labs DCI) against the real src/swd.h.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "../src/swd.h"
#include "../src/unlock.h"

struct Chip {
  enum Mode { JTAG, SWD, DORMANT, DEAD } mode = JTAG;
  uint32_t lockWord = 0x27, seVer = 0x0101020E, bootWord = 0x20, idr1 = DCI_IDR;
  int words = 5, respCode = 0, waitEvery = 0, seDelay = 3; bool noPower = false, seSilent = false;
  std::vector<uint8_t> flash = std::vector<uint8_t>(0x80000), user = std::vector<uint8_t>(0x400), info = std::vector<uint8_t>(0x400);
  // results
  int badRequest = 0, resets = 0, xfers = 0, memReads = 0, statusCmds = 0, contention = 0;
  std::vector<std::string> illegal;
  // state
  uint32_t ctrl = 0, sel = 0, rdbuff = 0, tar[4] = {}, csw[4] = {}; bool sticky = false;
  std::deque<uint32_t> resp; std::vector<uint32_t> cmd; int delay = 0;
  std::string hist; int ones = 0; bool resetSeen = false, active = false, driving = false, out = true;
  int phase = 0, n = 0; uint8_t req = 0; std::deque<int> tx; uint64_t din = 0; bool wr = false;
  bool eraseOk = false, erased = false, dieOnErase = false; int erases = 0, eraseCode = 0, eraseDelay = 50;
  bool sleeper = false; long awakeFor = 0; int pinResets = 0;  // factory program: falls asleep some time after a reset
  void pinReset() {
    pinResets++; if (mode != DEAD || dieOnErase) mode = JTAG;
    ctrl = sel = 0; sticky = false; resp.clear(); cmd.clear(); active = resetSeen = driving = false; phase = 0; ones = 0; delay = 0;
    if (erased) { lockWord = 2; sleeper = false; }
    awakeFor = 3000;
  }
  bool asleep() const { return sleeper && awakeFor <= 0; }
  long cutAfter = -1;  // contact gone after this many transfers

  bool here() const { return mode != DEAD && !asleep() && (cutAfter < 0 || xfers < cutAfter); }
  static std::string lsb(const char *m) {
    std::string b;
    for (; *m; m++) { int v = *m <= '9' ? *m - '0' : *m - 'A' + 10; for (int i = 3; i >= 0; i--) b += (v >> i & 1) ? '1' : '0'; }
    return std::string(b.rbegin(), b.rend());
  }
  bool ends(const std::string &t) { return hist.size() >= t.size() && !hist.compare(hist.size() - t.size(), t.size(), t); }
  void bad(const char *what, uint32_t a, uint32_t b) { char s[120]; snprintf(s, sizeof s, "%s %08X %08X", what, a, b); illegal.push_back(s); }

  uint32_t mem(uint32_t a) {
    const uint8_t *p = a < 0x80000 ? &flash[a] : a >= 0x0FE00000 && a < 0x0FE00400 ? &user[a - 0x0FE00000]
                     : a >= 0x0FE08000 && a < 0x0FE08400 ? &info[a - 0x0FE08000] : nullptr;
    if (!p || (lockWord & 0x20)) { sticky = true; return 0; }
    memReads++;
    uint32_t v; memcpy(&v, p, 4); return v;
  }
  uint32_t apRead(int r) {
    int ap = sel >> 24, reg = (sel & 0xF0) | r;
    if (reg == 0xFC) return ap == 0 ? 0x84770001 : ap == 1 ? idr1 : 0;
    if (ap == 0 && reg == 0x0C) {
      uint32_t v = mem(tar[0]);
      if (csw[0] & 0x10) tar[0] = (tar[0] & ~0x3FFu) | ((tar[0] + 4) & 0x3FF);  // wraps at 1 KB
      return v;
    }
    if (ap == 1 && reg == 0x0C) {
      if (tar[1] == 0x1008) { if (delay) { delay--; return 0; } return resp.empty() ? 0 : 0x100; }
      if (tar[1] == 0x1004) { if (resp.empty()) return 0; uint32_t v = resp.front(); resp.pop_front(); return v; }
    }
    return 0;
  }
  void apWrite(int r, uint32_t v) {
    int ap = sel >> 24, reg = (sel & 0xF0) | r;
    if (ap > 1) { bad("write to AP", ap, v); return; }
    if (reg == 0) { csw[ap] = v; return; }
    if (reg == 4) { tar[ap] = v; return; }
    if (ap == 0 || reg != 0x0C || tar[1] != 0x1000) { bad("data write", tar[ap], v); return; }
    cmd.push_back(v);
    if (cmd.size() < 2) return;
    if (eraseOk && cmd[0] == 8 && cmd[1] == 0x430F0000) {
      erases++; cmd.clear();
      if (eraseCode) { resp.push_back((uint32_t)eraseCode << 16 | 4); return; }
      for (auto &b : flash) b = 0xFF;
      erased = true; delay = eraseDelay;
      if (dieOnErase) mode = DEAD; else resp.push_back(4);
      return;
    }
    if (cmd[0] == 8 && cmd[1] == 0xFE010000) {
      statusCmds++;
      if (!seSilent) {
        resp.push_back((uint32_t)respCode << 16 | (respCode ? 4 : (words + 1) * 4));
        if (!respCode) {
          for (int i = 5; i < words; i++) resp.push_back(0xAAAAAAAA);
          for (uint32_t x : {bootWord, seVer, 0xFFFFFFFFu, lockWord, 0xFFFFFFFFu}) resp.push_back(x);
        }
      }
      delay = seDelay;
    } else if (cmd[1] == 8) resp.push_back(1u << 16 | 4);  // left over from an interrupted try: "invalid command"
    else bad("Secure Engine command", cmd[0], cmd[1]);
    cmd.clear();
  }
  uint32_t dpRead(int r) {
    if (r == 0) return 0x6BA02477;
    if (r == 4) return ctrl | (noPower ? 0 : (ctrl & 0x50000000) << 1) | (sticky ? 0x20 : 0);
    return r == 0xC ? rdbuff : 0;
  }
  void dpWrite(int r, uint32_t v) {
    if (r == 0) { if (v != 0x1E) bad("ABORT", 0, v); sticky = false; }
    else if (r == 4) ctrl = v;
    else if (r == 8) sel = v;
    else bad("DP write", r, v);
  }
  void rising(bool d) {
    if (!here()) { driving = false; return; }
    if (phase == 2) {
      if (tx.empty()) { driving = false; phase = wr ? 3 : 0; n = 0; din = 0; }
      else { int b = tx.front(); tx.pop_front(); driving = b >= 0; if (b >= 0) out = b; }
      return;
    }
    if (phase == 3) {
      din |= (uint64_t)d << n++;
      if (n < 33) return;
      phase = 0;
      uint32_t v = (uint32_t)din;
      if (__builtin_parity(v) != (int)(din >> 32)) { bad("write parity", v, 0); return; }
      int r = (req >> 3 & 3) << 2;
      if (req & 2) apWrite(r, v); else dpWrite(r, v);
      return;
    }
    hist += d ? '1' : '0';
    if (hist.size() > 400) hist.erase(0, 200);
    ones = d ? ones + 1 : 0;
    if (mode == JTAG) { if (ends(std::string(50, '1') + lsb("E79E"))) { mode = SWD; ones = 0; active = resetSeen = false; } return; }
    if (mode == DORMANT) {
      if (ends(std::string(8, '1') + lsb("19BC0EA2E3DDAFE986852D956209F392") + "0000" + lsb("1A"))) { mode = SWD; ones = 0; active = resetSeen = false; }
      return;
    }
    if (ones == 50) resets++;
    if (ones >= 50) { resetSeen = true; active = false; phase = 0; return; }
    if (!active) { if (resetSeen && ends("00")) { active = true; resetSeen = false; } return; }
    if (phase == 0) { if (!d) return; phase = 1; n = 0; req = 0; }
    req |= (uint8_t)d << n++;
    if (n < 8) return;
    phase = 0;
    if (__builtin_parity(req >> 1 & 0xF) != (req >> 5 & 1) || (req & 0x40) || !(req & 0x80)) { badRequest++; active = false; return; }
    xfers++;
    bool ap = req & 2, rd = req & 4; int r = (req >> 3 & 3) << 2;
    int ack = 1;
    if (ap && (sticky || !(ctrl & 0x50000000))) ack = 4;
    else if ((ap || r == 0xC) && waitEvery && xfers % waitEvery == 0) ack = 2;
    phase = 2; wr = !rd && ack == 1; tx.clear();
    for (int i = 0; i < 3; i++) tx.push_back(ack >> i & 1);
    if (rd && ack == 1) {
      uint32_t v;
      if (ap) { v = rdbuff; rdbuff = apRead(r); } else v = dpRead(r);
      for (int i = 0; i < 32; i++) tx.push_back(v >> i & 1);
      tx.push_back(__builtin_parity(v));
    }
    tx.push_back(-1);
  }
};

struct Sim {
  Chip c; int state[8] = {}; bool level[8] = {}; int stuck = -1; bool noise = false; int clkPin = 5, dioPin = 3;
  bool line(int p) {
    if (stuck >= 0) return stuck;
    if (p == dioPin && c.driving && c.here()) return c.out;
    if (state[p] == 2) return level[p];
    if (noise) return rand() & 1;
    return state[p] == 1;
  }
  void check() { if (c.driving && c.here() && state[dioPin] == 2 && level[dioPin] != c.out) c.contention++; }
  void drive(int p, bool l) { bool b = line(clkPin); level[p] = l; state[p] = 2; check(); if (p == clkPin && !b && line(p)) c.rising(line(dioPin)); }
  void release(int p) { state[p] = 0; }
  void pullup(int p) { state[p] = 1; }
  bool read(int p) { return line(p); }
  void half() { check(); }
  void ms(int n) { c.awakeFor -= n; }
  bool rstLow = false; void resetLow() { rstLow = true; } void resetRelease() { if (rstLow) c.pinReset(); rstLow = false; }
  // A chip already in SWD sees the JTAG-to-SWD code and a line reset as malformed requests and ignores them: at most one per line reset.
  bool clean() {  // nothing written that should not be, no electrical conflict, both wires let go, debug power off
    for (auto &s : c.illegal) printf("      ILLEGAL: %s\n", s.c_str());
    return c.illegal.empty() && !c.contention && c.badRequest <= c.resets && !state[clkPin] && !state[dioPin] && !(c.ctrl & 0x50000000);
  }
};
static int fails = 0;
static void check(bool ok, const char *n) { printf("%s  %s\n", ok ? "ok  " : "FAIL", n); fails += !ok; }
static Err status(Sim &s, Status &st) { SwdReader<Sim> r(s, 5, 3); Err e = r.open(); return e ? e : r.getStatus(st); }

int main() {
  srand(7);
  const char *names[] = {"locked chip, starting in JTAG", "locked chip, starting in SWD", "locked chip, starting dormant"};
  for (int m = 0; m < 3; m++) {
    Sim s; s.c.mode = (Chip::Mode)m; Status st; Err e = status(s, st);
    check(!e && st.locked() && st.eraseAllowed() && st.keyUnlock() && st.seVersion == 0x0101020E && s.c.statusCmds == 1 && !s.c.memReads && s.clean(), names[m]);
  }
  { Sim s; SwdReader<Sim> r(s, 5, 3); uint32_t a[4]; bool ok = !r.open(); for (int i = 0; i < 4; i++) ok = ok && !r.apId(i, a[i]); r.close();
    check(ok && a[0] == 0x84770001 && a[1] == DCI_IDR && !a[2] && !a[3] && s.clean(), "access port list"); }
  { Sim s; s.c.lockWord = 2; Status st; check(!status(s, st) && !st.locked() && st.eraseAllowed() && s.clean(), "open chip reads as open"); }
  { Sim s; s.c.lockWord = 0x20; Status st; check(!status(s, st) && st.locked() && !st.eraseAllowed() && s.clean(), "only the hardware lock bit set: counts as locked"); }
  { Sim s; s.c.words = 9; Status st; check(!status(s, st) && st.locked() && st.seVersion == 0x0101020E && s.clean(), "long status answer (36 bytes)"); }
  { Sim s; s.c.waitEvery = 3; Status st; check(!status(s, st) && st.locked() && s.clean(), "chip asks us to wait every third time"); }
  { Sim s; s.c.respCode = 1; Status st; check(status(s, st) == SE_ERROR && s.clean(), "Secure Engine error is reported"); }
  { Sim s; s.c.seSilent = true; Status st; check(status(s, st) == TIMEOUT && s.clean(), "silent Secure Engine: time-out"); }
  { Sim s; s.c.idr1 = 0x24770011; Status st; check(status(s, st) == NOT_SERIES2 && !s.c.statusCmds && s.clean(), "other chip: no command sent"); }
  { Sim s; s.c.noPower = true; Status st; check(status(s, st) == NO_POWER && s.clean(), "debug side does not power up"); }
  { Sim s; s.c.cmd = {8}; Status st; Err a = status(s, st), b = status(s, st);
    if (!(a && !b)) printf("      a=%d b=%d\n", a, b);
    bool cl = s.clean(); if (!cl) printf("      bad=%d resets=%d contention=%d ctrl=%x\n", s.c.badRequest, s.c.resets, s.c.contention, s.c.ctrl);
    check(a && !b && st.locked() && cl, "recovers after a command was cut in half"); }
  { Sim s; s.c.resp = {1, 2, 3}; Status st; check(!status(s, st) && s.clean(), "old unread answer is thrown away"); }
  { bool ok = true; int good = 0;
    for (int cut = 1; cut < 200; cut++) {
      Sim s; s.c.cutAfter = cut; Status st; Err e = status(s, st);
      ok = ok && s.c.illegal.empty() && !s.c.contention && !s.state[5] && !s.state[3];
      if (!e) { good++; ok = ok && st.lock == 0x27; }
      s.c.cutAfter = -1; s.c.driving = false; s.c.phase = 0;
      Status t; bool back = false;
      for (int i = 0; i < 3 && !back; i++) back = !status(s, t);
      if (!back || t.lock != 0x27 || !s.c.illegal.empty()) { ok = false; printf("      cut at %d\n", cut); }
    }
    check(ok && good, "contact lost at every possible point: never a wrong result, recovers"); }
  { Sim s; s.c.mode = Chip::DEAD; Status st; check(status(s, st) == NO_CONTACT && s.clean(), "nothing connected"); }
  for (int v : {0, 1}) { Sim s; s.c.mode = Chip::DEAD; s.stuck = v; Status st; check(status(s, st) == NO_CONTACT, v ? "wires held high" : "wires held low"); }
  { Sim s; s.c.mode = Chip::DEAD; s.noise = true; int n = 0; Status st; for (int i = 0; i < 20000; i++) n += status(s, st) == GOOD; check(!n, "noise, 20000 tries: no result"); }
  { Sim s; s.c.lockWord = 2; for (auto *m : {&s.c.flash, &s.c.user, &s.c.info}) for (auto &b : *m) b = rand();
    s.c.waitEvery = 7; SwdReader<Sim> r(s, 5, 3); bool ok = !r.open(); uint32_t b[256];
    struct { const Region *r; std::vector<uint8_t> *m; } R[] = {{&FLASH, &s.c.flash}, {&USER, &s.c.user}, {&INFO, &s.c.info}};
    for (auto &x : R) for (uint32_t o = 0; ok && o < x.r->size; o += 1024) ok = !r.readMem(*x.r, o, b, 256) && !memcmp(b, &(*x.m)[o], 1024);
    ok = ok && r.readMem(FLASH, 0x80000, b, 1) == REFUSED && r.readMem(FLASH, 0x200, b, 256) == REFUSED && r.readMem(USER, 0x400, b, 1) == REFUSED;
    r.close(); check(ok && s.clean(), "open chip: 512 KB flash, user data and device info copied exactly"); }
  { Sim s; SwdReader<Sim> r(s, 5, 3); uint32_t b[4], v; bool ok = !r.open() && r.readMem(FLASH, 0, b, 4) == FAULT && !r.apId(1, v) && v == DCI_IDR;
    r.close(); check(ok && s.clean(), "locked chip refuses memory: error, link still fine"); }
  int burns = 0; bool burnOk = true, burnedFirst = false;
  auto run = [&](Sim &s) { burns = 0; s.c.eraseOk = true;
    return unlockOnce(s, 5, 3, [&] { burns++; burnedFirst = !s.c.erases; return burnOk; }, [](const char *, uint32_t) {}); };
  auto is = [](const UnlockResult &r, const char *t) { bool k = !strcmp(r.stage, t); if (!k) printf("      stage %s, wanted %s\n", r.stage, t); return k; };
  { Sim s; s.c.sleeper = true; auto u = run(s); check(is(u, "unlocked") && s.c.erases == 1 && burns == 1 && burnedFirst && u.reads == 3 && !u.err && !s.rstLow && s.clean(), "unlock: sleeping label is woken, erased once, open afterwards"); }
  { Sim s; s.c.waitEvery = 3; auto u = run(s); check(is(u, "unlocked") && s.c.erases == 1 && s.clean(), "unlock: chip asks us to wait every third time, still one erase"); }
  { Sim s; s.c.lockWord = 0x25; auto u = run(s); check(is(u, "refused") && !s.c.erases && !burns && s.clean(), "unlock: device erase not allowed, nothing sent"); }
  { Sim s; s.c.lockWord = 2; auto u = run(s); check(is(u, "refused") && !s.c.erases && !burns, "unlock: chip already open, nothing sent"); }
  { Sim s; s.c.seVer = 0x01010210; auto u = run(s); check(is(u, "refused") && !s.c.erases && !burns, "unlock: other SE firmware, nothing sent"); }
  { Sim s; s.c.idr1 = 0x24770011; auto u = run(s); check(is(u, "no-stable-status") && !s.c.erases && !burns, "unlock: other chip, nothing sent"); }
  { Sim s; s.c.mode = Chip::DEAD; auto u = run(s); check(is(u, "no-stable-status") && !s.c.erases && !burns, "unlock: no contact, nothing sent"); }
  { Sim s; burnOk = false; auto u = run(s); burnOk = true; check(is(u, "not-saved") && !s.c.erases, "unlock: 'used' mark cannot be saved, nothing sent"); }
  { Sim s; s.c.eraseCode = 3; auto u = run(s); check(is(u, "erase-error") && s.c.erases == 1 && u.head >> 16 == 3 && u.after.locked() && s.clean(), "unlock: chip refuses the erase, reported, not repeated"); }
  { Sim s; s.c.dieOnErase = true; auto u = run(s); check(is(u, "unlocked") && s.c.erases == 1 && u.err, "unlock: contact lost during the erase, one erase, checked after reset"); }
  { bool ok = true; int hit = 0;
    for (int cut = 1; cut < 400; cut++) { Sim s; s.c.cutAfter = cut; auto u = run(s); hit += s.c.erases;
      ok = ok && s.c.erases <= 1 && burns <= 1 && (!s.c.erases || u.sent) && s.c.illegal.empty() && !s.c.contention; }
    check(ok && hit, "unlock: contact lost at every possible point: never two erases, 'sent' always honest"); }
  { Sim s; s.c.eraseOk = true; SwdReader<Sim> r(s, 5, 3); bool sent; uint32_t a, b; r.open(); Err e = r.eraseUnlock(sent, a, b); r.close();
    check(e == REFUSED && !sent && !s.c.erases, "erase without arming is refused"); }
  if (fails) printf("\n%d FAILED\n", fails); else puts("\nALL PASSED");
  return fails != 0;
}
