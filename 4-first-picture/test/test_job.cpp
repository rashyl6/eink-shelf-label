// SPDX-License-Identifier: GPL-3.0-or-later
// Simulated EFR32FG22 (debug port, core, RAM, a stand-in for the panel program) against the real src/job.h.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "../src/job.h"

struct Chip {
  enum Mode { JTAG, SWD, DORMANT, DEAD } mode = JTAG;
  uint32_t lockWord = 0x02, seVer = 0x0101020E, bootWord = 0x20, idr1 = DCI_IDR;
  int words = 5, respCode = 0, waitEvery = 0, seDelay = 3; bool noPower = false, seSilent = false;
  std::vector<uint8_t> flash = std::vector<uint8_t>(0x80000), user = std::vector<uint8_t>(0x400), info = std::vector<uint8_t>(0x400);
  // blank chip
  long now = 0, bootAt = 0, bootEvery = 0, bootDead = 0; bool clearsDebug = false, killedInReset = false, inReset = false, wedged = false, ap3Hangs = true, refuses22 = false;
  int pinResets = 0, selfResets = 0; bool stopped = false, resetSt = false; uint32_t dhcsr = 0, demcr = 0, vtor = 0, dcrdr = 0; long wedgeAt = -1;
  // program model: started with clean registers it needs 22 s, keeps its result, sleeps when told to or after 60 s
  std::vector<uint8_t> ram = std::vector<uint8_t>(0x8000); uint32_t reg[21] = {}; bool ran = false, slept = false, catchFails = false, resetWhileOn = false; long startedAt = 0, okAt = 0; int starts = 0;
  uint32_t outcomeErr = 0, outcomeHv = 2; bool ignoresStart = false;
  // As measured on the real chip (logs of versions 5 and 6): after a requested reset the core is NOT caught at the reset vector. It runs on into
  // the empty flash and locks up; the stop request is gone, debugging stays on (DHCSR 00180001). A plain stop request does stop it (03130003).
  // A core stopped out of that lockup is still "inside" the crash handler.
  bool catchWorks = false, forgetWorks = true, retired = false; uint32_t shcsr = 0, wdogEn = 0, clken = 0; int wdogReads = 0, stopFails = 0, flipAt = -1; uint32_t wrongPc = 0;
  void crash() { reg[16] = 0x01000003; shcsr = 4; retired = true; }
  uint32_t &w(uint32_t o) { return *(uint32_t *)&ram[o]; }
  void program() {
    if (!ran || slept) return;
    long t = (now - startedAt) / 1000; auto b = [&](int i) -> uint32_t & { return w(0x40 + 4 * i); };
    b(1) = t < 1000 ? 4 : t < 21000 ? (outcomeHv ? 8 : 4) : 99; b(3) = t < 1000 ? 0 : t < 21000 ? (outcomeHv ? 1 : 0) : outcomeHv;
    if (t >= 21000) { b(2) = outcomeErr; b(9) = 0xD00E; for (int i = 0; i < 4022; i++) ram[0x6280 + i] = (uint8_t)(i * 3); }
    if (b(10) == 0x51EE && !okAt) okAt = now;
    if (b(9) == 0xD00E && ((okAt && now - okAt > 300000) || t > 81000)) slept = true;
  }
  void lose() { ctrl = sel = 0; sticky = false; resp.clear(); cmd.clear(); active = resetSeen = driving = false; phase = 0; ones = 0; delay = 0; mode = mode == DEAD ? DEAD : JTAG; wedged = false; }
  void coreReset() { if (ran && !slept) resetWhileOn = true; ran = slept = false; vtor = 0; for (auto &x : reg) x = 0; reg[16] = 0x01000000; shcsr = 0; clken = 0;
    resetSt = true; bootAt = now; dhcsr &= ~2u; stopped = catchWorks && (dhcsr & 1) && (demcr & 1); if (stopped) dhcsr |= 2; else crash(); }
  void setReset(bool low) {
    if (low) { inReset = true; if (killedInReset) { lose(); dhcsr = demcr = 0; } stopped = false; return; }
    if (inReset) { inReset = false; pinResets++; if (!killedInReset && mode != DEAD) {} else lose(); coreReset(); }
  }
  void advance(long us) {
    now += us;
    program();
    if (bootEvery && !ran && !stopped && !inReset && now - bootAt >= bootEvery) { selfResets++; if (clearsDebug) { dhcsr = demcr = 0; } lose(); coreReset(); }
  }
  bool memWrite(uint32_t a, uint32_t v) {
    if (a == DHCSR) { if ((v >> 16) != 0xA05F) return false; dhcsr = v & 0xFFFF; if ((v & 3) == 3 && !inReset) { if (stopFails > 0) { stopFails--; dhcsr &= ~2u; } else stopped = true; }
      if (!(v & 2) && stopped) { stopped = false; bool ok = vtor == 0x20000000 && reg[15] == 0x20000100 && reg[13] == 0x20008000 && reg[16] == 0x01000000 && !shcsr && !wdogEn && w(0x40) == 0x484A3036 && !memcmp(&ram[0x1000], PICTURE, sizeof PICTURE) && !memcmp(&ram[0x100], PROGRAM + 64, sizeof PROGRAM - 256);
        if (!ok) bad("start with wrong contents", reg[15], reg[16]); else if (!ignoresStart) { ran = true; startedAt = now; starts++; } }
      return true; }
    if (a == DEMCR) { demcr = v; return true; }
    if (a >= 0x20000000 && a < 0x20008000) { if (ran && a != SLEEP_OK) return false; w(a - 0x20000000) = v; return true; }
    if (a == CLKEN0_SET) { clken |= v; return stopped && v == 0x2000; }
    if (a == CLKEN0_CLR) { clken &= ~v; return stopped && v == 0x2000; }
    if (!stopped) return a == AIRCR && !ran;
    if (a == VTOR) { vtor = v; return true; }
    if (a == SHCSR) { if (forgetWorks) shcsr = v; return v == 0; }
    if (a == AIRCR && v == 0x05FA0002) { if (forgetWorks) { reg[16] &= ~0x1FFu; shcsr = 0; } return true; }
    if (a == DCRDR) { dcrdr = v; return true; }
    if (a == DCRSR) { int n = v & 0x7F; if (n > 20) return false; if (v & 0x10000) { reg[n] = n == 16 && !forgetWorks ? (dcrdr & ~0x1FFu) | 3 : n == 15 && wrongPc ? wrongPc : dcrdr; if (n == 13 || n == 17) reg[13] = reg[17] = dcrdr; if (n == 15 && flipAt >= 0) ram[flipAt] ^= 4; } else dcrdr = reg[n]; return true; }
    if (a == AIRCR) { selfResets++; if (catchFails) demcr = 0; coreReset(); return true; }
    return false;
  }
  // results
  int badRequest = 0, resets = 0, xfers = 0, memReads = 0, statusCmds = 0, contention = 0;
  std::vector<std::string> illegal;
  // state
  uint32_t ctrl = 0, sel = 0, rdbuff = 0, tar[4] = {}, csw[4] = {}; bool sticky = false;
  std::deque<uint32_t> resp; std::vector<uint32_t> cmd; int delay = 0;
  std::string hist; int ones = 0; bool resetSeen = false, active = false, driving = false, out = true;
  int phase = 0, n = 0; uint8_t req = 0; std::deque<int> tx; uint64_t din = 0; bool wr = false;
  long cutAfter = -1;  // contact gone after this many transfers

  bool here() const { return mode != DEAD && !slept && !(inReset && killedInReset) && now - bootAt >= bootDead && (cutAfter < 0 || xfers < cutAfter); }
  static std::string lsb(const char *m) {
    std::string b;
    for (; *m; m++) { int v = *m <= '9' ? *m - '0' : *m - 'A' + 10; for (int i = 3; i >= 0; i--) b += (v >> i & 1) ? '1' : '0'; }
    return std::string(b.rbegin(), b.rend());
  }
  bool ends(const std::string &t) { return hist.size() >= t.size() && !hist.compare(hist.size() - t.size(), t.size(), t); }
  void bad(const char *what, uint32_t a, uint32_t b) { char s[120]; snprintf(s, sizeof s, "%s %08X %08X", what, a, b); illegal.push_back(s); }

  uint32_t mem(uint32_t a) {
    if (refuses22 && !(csw[0] & 0x01000000)) { sticky = true; return 0; }
    if (a == DHCSR) { uint32_t v = 1u << 20 | (dhcsr & 0xFFFF) | (stopped ? S_HALTED | S_REGRDY : S_LOCKUP) | (resetSt ? S_RESET : 0) | (retired ? 1u << 24 : 0); resetSt = retired = false; return v; }
    if (a == DEMCR) return demcr;
    if (a == VTOR) return vtor;
    if (a == SHCSR) return shcsr;
    if (a == WDOG_EN || a == WDOG_CFG) { if (!(clken & 0x2000)) { sticky = true; return 0; } wdogReads++; return a == WDOG_EN ? wdogEn : 0xF0000; }
    if (a == DCRDR) return dcrdr;
    if (a >= 0x20000000 && a < 0x20008000) return w(a - 0x20000000);
    const uint8_t *p = a < 0x80000 ? &flash[a] : a >= 0x0FE00000 && a < 0x0FE00400 ? &user[a - 0x0FE00000]
                     : a >= 0x0FE08000 && a < 0x0FE08400 ? &info[a - 0x0FE08000] : nullptr;
    if (!p || (lockWord & 0x20)) { sticky = true; return 0; }
    memReads++;
    uint32_t v; memcpy(&v, p, 4); return v;
  }
  uint32_t apRead(int r) {
    int ap = sel >> 24, reg = (sel & 0xF0) | r;
    if (ap == 3 && ap3Hangs) { wedged = true; return 0; }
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
    if (ap == 0 && reg == 0x0C) {
      if (refuses22 && !(csw[0] & 0x01000000)) { sticky = true; return; }
      if (!memWrite(tar[0], v)) bad("memory write", tar[0], v);
      if (csw[0] & 0x10) tar[0] = (tar[0] & ~0x3FFu) | ((tar[0] + 4) & 0x3FF);
      return;
    }
    if (ap == 0 || reg != 0x0C || tar[1] != 0x1000) { bad("data write", tar[ap], v); return; }
    cmd.push_back(v);
    if (cmd.size() < 2) return;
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
    if (r == 0) { if (v & 1) wedged = false; if (v != 0x1E && v != 0x1F) bad("ABORT", 0, v); sticky = false; }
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
    if (wedgeAt > 0 && xfers == wedgeAt) wedged = true;
    if (wedged && (ap || r == 0xC)) ack = 2;
    else if (ap && (sticky || !(ctrl & 0x50000000))) ack = 4;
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
  Chip c; int state[8] = {}; bool level[8] = {}; int clkPin = 5, dioPin = 3; bool rstLow = false; int hu = 5;
  bool line(int p) { if (p == dioPin && c.driving && c.here()) return c.out; return state[p] == 2 ? level[p] : state[p] == 1; }
  void check() { if (c.driving && c.here() && state[dioPin] == 2 && level[dioPin] != c.out) c.contention++; }
  void drive(int p, bool l) { bool b = line(clkPin); level[p] = l; state[p] = 2; check(); if (p == clkPin && !b && line(p)) c.rising(line(dioPin)); }
  void release(int p) { state[p] = 0; }
  void pullup(int p) { state[p] = 1; }
  bool read(int p) { return line(p); }
  void half() { check(); c.advance(hu + 1); }
  void setHalf(int u) { hu = u; }
  void ms(int n) { for (int i = 0; i < n * 4; i++) c.advance(250); }
  void resetLow() { if (!rstLow) c.setReset(true); rstLow = true; }
  void resetRelease() { if (rstLow) c.setReset(false); rstLow = false; }
  Sim() { for (auto &b : c.flash) b = 0xFF; for (auto &b : c.info) b = rand(); uint32_t f[4] = {1, 0x00160849, 0, 32u << 16 | 256}; memcpy(c.info.data(), f, 16); c.dhcsr = 3; c.stopped = true; }
};
static int fails = 0; static bool show = false; static std::string LOG;
static size_t most = 0;
static void line(const char *s) { LOG += "123456 ms  "; LOG += s; LOG += "\n"; if (LOG.size() > most) most = LOG.size(); if (show) printf("        %s\n", s); }
static void nop() {}
static JobResult R;
static void go(Sim &s) { static const JobResult empty; R = empty; LOG.clear(); Job<Sim> j(s, 5, 3, R, line, nop); j.run(); }
static void want(Sim &s, const char *stage, bool more, const char *n) {
  for (auto &x : s.c.illegal) printf("      ILLEGAL %s\n", x.c_str());
  bool ok = !strcmp(R.stage, stage) && more && s.c.illegal.empty() && s.c.starts <= 1 && !s.c.resetWhileOn && !s.rstLow && !s.state[5] && !s.state[3];
  printf("%s  %s [%s, %d tries, %d starts%s]\n", ok ? "ok  " : "FAIL", n, R.stage, R.attempts, s.c.starts, s.c.resetWhileOn ? ", RESET WHILE RUNNING" : ""); fails += !ok;
}
static bool full(Sim &s) { bool o = R.otpOk && R.asleep && R.supplyOff && s.c.slept; for (int i = 0; i < 4022; i++) o = o && ((uint8_t *)R.otp)[i] == (uint8_t)(i * 3); return o; }

static bool has(const char *t) { return LOG.find(t) != std::string::npos; }

int main(int argc, char **) {
  show = argc > 1;
  { Sim s; go(s); want(s, "done", full(s), "chip as version 5 left it"); }
  for (long every : {200000L, 25000L}) for (int cl = 0; cl < 2; cl++) for (int kill = 0; kill < 2; kill++) {
    Sim s; s.c.stopped = false; s.c.dhcsr = 0; s.c.bootEvery = every; s.c.clearsDebug = cl; s.c.killedInReset = kill; go(s);
    char n[120]; snprintf(n, sizeof n, "blank chip resetting every %ld ms%s%s", every / 1000, cl ? ", forgets debug settings" : "", kill ? ", silent in reset" : ""); want(s, "done", full(s), n); }
  { Sim s; s.c.waitEvery = 5; go(s); want(s, "done", full(s), "chip asks to wait every fifth time"); }
  { Sim s; s.c.refuses22 = true; go(s); want(s, "done", full(s), "chip wants the other bus setting"); }
  { Sim s; s.c.wedgeAt = 3000; go(s); want(s, "done", full(s), "transfer gets stuck while loading"); }
  { Sim s; go(s); want(s, "done", full(s) && has("core state 03130003, stopped") && has("program status when stopped: 01000003") && R.attempts == 1 && !s.c.clken && s.c.wdogReads == 2, "same core state as version 5 saw; crash forgotten, watchdog read"); }
  for (int nf : {1, 4, 40, 120}) { Sim s; s.c.stopFails = nf; go(s); char n[90]; snprintf(n, sizeof n, "first %d stop requests ignored (round %d)", nf, R.rounds); want(s, "done", full(s), n); }
  { Sim s; s.c.stopFails = 1 << 30; go(s); want(s, "not-stopped", !s.c.starts && has("round 5 of 5") && !has("round 6"), "stop never works: gives up after 5 rounds, not started"); }
  { Sim s; s.c.forgetWorks = false; go(s); want(s, "check-failed", !s.c.starts, "crash state stays: not started"); }
  { Sim s; s.c.wdogEn = 1; go(s); want(s, "check-failed", !s.c.starts, "watchdog is on: not started"); }
  { Sim s; s.c.wrongPc = 0x20000104; go(s); want(s, "check-failed", !s.c.starts, "wrong start address: not started"); }
  for (int at : {0x4, 0x74, 0x300, 0x1000, 0x5000, 0x627F}) { Sim s; s.c.flipAt = at; go(s); char n[90]; snprintf(n, sizeof n, "one bit changed in RAM at %X after loading: not started", at); want(s, "check-failed", !s.c.starts, n); }
  { Sim s; s.c.lockWord = 0x27; go(s); want(s, R.stage, !s.c.starts, "locked chip: not started"); }
  { Sim s; s.c.info[4] = 0; go(s); want(s, "wrong-chip", !s.c.starts, "other chip: not started"); }
  { Sim s; s.c.mode = Chip::DEAD; go(s); want(s, "no-contact", !s.c.starts, "no contact"); }
  { Sim s; s.c.outcomeHv = 0; s.c.outcomeErr = 6; go(s); want(s, "panel-refused", full(s), "program stops before high voltage"); }
  { Sim s; s.c.outcomeErr = 10; go(s); want(s, "picture-error", R.supplyOff, "refresh time-out is reported"); }
  { Sim s; s.c.ignoresStart = true; go(s); want(s, "no-final-status", !R.supplyOff, "program does not start: no claim of success"); }
  { Sim ref; go(ref); long n = ref.c.xfers; bool ok = true; int after = 0;
    for (long cut = 5; cut < n; cut += n / 45) { Sim s; s.c.cutAfter = cut; go(s); after += s.c.starts; ok = ok && s.c.illegal.empty() && !s.c.resetWhileOn && s.c.starts <= 1 && !R.asleep == !(R.supplyOff && R.asleep) && (strcmp(R.stage, "done") || R.supplyOff); }
    for (long cut = n - 1; cut > n - 160; cut -= 7) { Sim s; s.c.cutAfter = cut; go(s); after += s.c.starts; s.ms(90000); ok = ok && s.c.illegal.empty() && !s.c.resetWhileOn && (s.c.slept || !s.c.starts); }
    printf("%s  contact lost for good at 67 points (%d after the start): never reset while running, chip sleeps by itself\n", ok && after ? "ok  " : "FAIL", after); fails += !(ok && after); }
  { Sim s; Swd<Sim> d(s, 5, 3); uint32_t v = 1; bool ok = !d.connect() && !d.power() && d.apId(3, v) == REFUSED && d.poke(0x40030008, 1) == REFUSED && d.poke(0x4003C070, 0) == REFUSED && d.writeRam(0x20008000, &v, 1) == REFUSED && d.poke(AIRCR, 0x05FA0004) == REFUSED && d.poke(WDOG_EN, 0) == REFUSED && d.poke(CLKEN0_CLR, 0x04000000) == REFUSED;
    d.running = true; ok = ok && d.writeRam(0x20001000, &v, 1) == REFUSED && d.poke(DHCSR, 0xA05F0003) == REFUSED && d.poke(AIRCR, 0x05FA0002) == REFUSED && s.c.illegal.empty();
    printf("%s  port 3, flash controller, pins refused; after the start also stop, reset and RAM\n", ok ? "ok  " : "FAIL"); fails += !ok; }
  printf("%s  longest log: %zu characters, room for 40000\n", most < 38000 ? "ok  " : "FAIL", most); fails += most >= 38000;
  if (fails) printf("\n%d FAILED\n", fails); else puts("\nALL PASSED");
  return fails != 0;
}
