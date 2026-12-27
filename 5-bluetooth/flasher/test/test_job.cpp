// SPDX-License-Identifier: GPL-3.0-or-later
// Simulated EFR32FG22 (from 4-first-picture/test/test_job.cpp, plus the flash controller and the label's own program) against the real src/job.h.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "../src/job.h"
#ifdef REAL
#include "../gen/image.h"
#endif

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
  bool catchWorks = false, forgetWorks = true, retired = false; uint32_t shcsr = 0, wdogEn = 0, wdogCfg = 0xB0002, clken = 0; int wdogReads = 0, stopFails = 0, flipAt = -1; uint32_t wrongPc = 0;
  void crash() { reg[16] = 0x01000003; shcsr = 4; retired = true; }
  uint32_t &w(uint32_t o) { return *(uint32_t *)&ram[o]; }
  // ---- the label's own program: door of 2 s with everything open, then page locks, then deep sleep. Runs only if the boot loader page is complete.
  const uint8_t *image = nullptr; bool alive = false, wdogOn = false, silentAsleep = true, noDoor = false, locksStay = false; uint32_t sboot = 0xFFFFFFFF;
  uint32_t pagelock = 0, mscStatus = 0, addrb = 0; bool mscOpen = false, wren = false; long busyUntil = 0, ops = 0, resetAtOp = -1, dieAtOp = -1, deaf0 = -1, deaf1 = -1; int erases = 0, words_ = 0; long flipWord = -1;
  bool bootComplete() const { return image && !memcmp(&flash[0], image, 0x2000); }
  void program() {
    if (!alive || stopped) return;
    long t = now - bootAt;
    if (t > (noDoor ? 100 : 2000000)) pagelock = 0xFFFF; if (t > 2500000) slept = true;
  }
  bool asleepSilent() const { return slept && silentAsleep; }
  // one flash operation; the battery may fail in the middle
  bool op() { ops++; if (ops == resetAtOp) { lose(); coreReset(); stopped = false; dhcsr = demcr = 0; return false; } if (dieAtOp >= 0 && ops >= dieAtOp) { cutAfter = 0; return false; } return true; }
  bool msc(uint32_t a, uint32_t v) {
    if (!(clken1 & 1u << 17)) { sticky = true; return true; }      // no clock: the bus refuses
    if (!stopped) { bad("flash register while the core runs", a, v); return true; }
    if (a == MSC_LOCK) { mscOpen = v == 0x1B71; return true; }
    if (!mscOpen) { mscStatus |= 1u << 16; return true; }
    if (now < busyUntil) bad("flash still busy", a, v);
    if (a == MSC_WRITECTRL) { wren = v & 1; return true; }
    if (a == MSC_ADDRB) { addrb = v; if (v >= 0x40000) mscStatus |= 4; return v < 0x40000; }
    if (!wren) { bad("flash write not enabled", a, v); return true; }
    uint32_t page = addrb / 0x2000;
    if (pagelock >> page & 1) { mscStatus |= 2; return true; }
    if (a == MSC_WRITECMD && v == 4) return true;
    if (a == MSC_WRITECMD && v == 2) { if (addrb & 0x1FFF) bad("erase address", addrb, 0); bool ok = op(); memset(&flash[page * 0x2000], 0xFF, ok ? 0x2000 : 0x1000); erases++; busyUntil = now + 13000;
      if (page && !blank(0)) bad("page erased while a boot loader is there", page, 0); return true; }
    if (a == MSC_WDATA) { uint32_t old; memcpy(&old, &flash[addrb], 4); if (old != 0xFFFFFFFF) bad("word written twice", addrb, 0);
      if (page == 0) for (int p = 1; p < 32; p++) if (image && p < npages && memcmp(&flash[p * 0x2000], image + p * 0x2000, 0x2000)) { bad("boot loader written before page", p, 0); break; }
      if (!op()) return true; old &= v; if (words_ == flipWord) old &= old - 1; words_++; memcpy(&flash[addrb], &old, 4); busyUntil = now + 90; return true; }
    return false;
  }
  int npages = 32; uint32_t clken1 = 0;
  bool blank(int p) const { for (int i = 0; i < 0x2000; i++) if (flash[p * 0x2000 + i] != 0xFF) return false; return true; }
  void lose() { ctrl = sel = 0; sticky = false; resp.clear(); cmd.clear(); active = resetSeen = driving = false; phase = 0; ones = 0; delay = 0; mode = mode == DEAD ? DEAD : JTAG; wedged = false; }
  void coreReset() { slept = false; pagelock = mscStatus = 0; mscOpen = wren = false; clken1 = 0; alive = bootComplete(); vtor = 0; for (auto &x : reg) x = 0; reg[16] = 0x01000000; shcsr = 0; clken = 0;
    resetSt = true; bootAt = now; dhcsr &= ~2u; stopped = catchWorks && (dhcsr & 1) && (demcr & 1); if (stopped) dhcsr |= 2; else if (!alive) crash(); wdogEn = alive || wdogOn; }
  void setReset(bool low) {
    if (low) { inReset = true; if (killedInReset) { lose(); dhcsr = demcr = 0; } stopped = false; return; }
    if (inReset) { inReset = false; pinResets++; if (!killedInReset && mode != DEAD) {} else lose(); coreReset(); }
  }
  void advance(long us) {
    now += us;
    program();
    if (bootEvery && !alive && !stopped && !inReset && now - bootAt >= bootEvery) { selfResets++; if (clearsDebug) { dhcsr = demcr = 0; } lose(); coreReset(); }
  }
  bool memWrite(uint32_t a, uint32_t v) {
    if (a == DHCSR) { if ((v >> 16) != 0xA05F) return false; dhcsr = v & 0xFFFF; if ((v & 3) == 3 && !inReset) { if (stopFails > 0) { stopFails--; dhcsr &= ~2u; } else stopped = true; }
      if (!(v & 2)) stopped = false;
      return true; }
    if (a == DEMCR) { demcr = v; return true; }
    if (a == CLKEN1_SET) { clken1 |= v; return stopped; }
    if (a >= 0x40030000 && a < 0x40031000) return msc(a, v);
    if (a == CLKEN0_SET) { clken |= v; return stopped && v == 0x2000; }
    if (!stopped) return false;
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

  bool here() const { return mode != DEAD && !asleepSilent() && !(xfers >= deaf0 && now < deaf1) && !(inReset && killedInReset) && now - bootAt >= bootDead && (cutAfter < 0 || xfers < cutAfter); }
  static std::string lsb(const char *m) {
    std::string b;
    for (; *m; m++) { int v = *m <= '9' ? *m - '0' : *m - 'A' + 10; for (int i = 3; i >= 0; i--) b += (v >> i & 1) ? '1' : '0'; }
    return std::string(b.rbegin(), b.rend());
  }
  bool ends(const std::string &t) { return hist.size() >= t.size() && !hist.compare(hist.size() - t.size(), t.size(), t); }
  void bad(const char *what, uint32_t a, uint32_t b) { char s[120]; snprintf(s, sizeof s, "%s %08X %08X", what, a, b); illegal.push_back(s); }

  uint32_t mem(uint32_t a) {
    if (refuses22 && !(csw[0] & 0x01000000)) { sticky = true; return 0; }
    if (a == DHCSR) { uint32_t v = 1u << 20 | (dhcsr & 0xFFFF) | (stopped ? S_HALTED | S_REGRDY : alive ? 0 : S_LOCKUP) | (resetSt ? S_RESET : 0) | (retired ? 1u << 24 : 0); resetSt = retired = false; return v; }
    if (a == DEMCR) return demcr;
    if (a == VTOR) return vtor;
    if (a == SHCSR) return shcsr;
    if (a == WDOG_EN || a == WDOG_CFG) { if (!(clken & 0x2000)) { sticky = true; return 0; } wdogReads++; return a == WDOG_EN ? wdogEn : wdogCfg; }
    if (a == MSC_STATUS || a == MSC_PAGELOCK0) { if (!(clken1 & 1u << 17)) { sticky = true; return 0; } return a == MSC_PAGELOCK0 ? pagelock : mscStatus | 0x08000008 | (now < busyUntil); }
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
          for (uint32_t x : {bootWord, seVer, 0xFFFFFFFFu, lockWord, sboot}) resp.push_back(x);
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

static int fails = 0; static bool show = false; static std::string LOG; static size_t most = 0; static JobResult R;
static void line(const char *s) { LOG += "123456 ms  "; LOG += s; LOG += "\n"; if (LOG.size() > most) most = LOG.size(); if (show) printf("        %s\n", s); }
static void nop() {}
static const int N = 5;                          // small image: boot loader, two full pages, one half, one blank
static uint32_t IMG[N * 2048];
static void go(Sim &s, JobKind k, const uint32_t *img = IMG, int pages = N) { static const JobResult empty; R = empty; LOG.clear(); s.c.image = (const uint8_t *)img; s.c.npages = pages; Job<Sim> j(s, 5, 3, R, line, nop, img, pages, 0x200003E0, 40); j.run(k); }
static bool right(Sim &s) { return !memcmp(&s.c.flash[0], IMG, sizeof IMG); }
static void want(Sim &s, const char *stage, bool more, const char *n) {
  for (auto &x : s.c.illegal) printf("      ILLEGAL %s\n", x.c_str());
  bool ok = !strcmp(R.stage, stage) && more && s.c.illegal.empty() && !s.rstLow && !s.state[5] && !s.state[3];
  for (int i = N * 0x2000; i < 0x80000 && ok; i++) ok = s.c.flash[i] == 0xFF;
  printf("%s  %s [%s, round %d, %d erased, %d written]\n", ok ? "ok  " : "FAIL", n, R.stage, R.rounds, R.erased, R.written); fails += !ok;
}
static bool has(const char *t) { return LOG.find(t) != std::string::npos; }
static bool untouched(Sim &s) { return s.c.ops == 0; }
#ifdef REAL
int main() {
  Sim s; long t0 = s.c.now; go(s, WRITE, IMAGE, 32);
  bool ok = !strcmp(R.stage, "written") && !memcmp(&s.c.flash[0], IMAGE, 0x40000) && s.c.illegal.empty() && s.c.stopped;
  printf("%s  the real image, all 256 KB: %s after %.0f s of wire time, %d pages written, longest log %zu\n", ok ? "ok  " : "FAIL", R.stage, (s.c.now - t0) / 1e6, R.written, most);
  return !ok || most > 38000;
}
#else
int main(int argc, char **argv) {
  show = argc > 2; int part = argc > 1 ? atoi(argv[1]) : 0;
  srand(5); memset(IMG, 0xFF, sizeof IMG); for (int i = 0; i < 3 * 2048 + 1000; i++) IMG[i] = (uint32_t)rand() * 77777u ^ rand(); for (int i = 700; i < 2048; i++) IMG[i] = 0xFFFFFFFF;
  if (part == 0) {
  { Sim s; go(s, WRITE); want(s, "written", right(s) && R.erased == 0 && R.written == 4 && s.c.stopped, "blank chip"); int o = s.c.ops;
    go(s, WRITE); want(s, "written", right(s) && s.c.ops == o, "again: nothing is erased or written"); go(s, VERIFY); want(s, "same", s.c.ops == o, "compare");
    go(s, START); want(s, "started", s.c.ops == o && !(s.c.ctrl) && !(s.c.dhcsr & 1), "start: debugger completely off"); s.ms(10000); bool z = s.c.slept;
    go(s, ENTER); want(s, "started", z && !R.awakeSeen && s.c.ops == o, "asleep and silent: a reset pulse gets in through the door");
    s.ms(10000); s.c.silentAsleep = false; go(s, ENTER); want(s, "started", R.awakeSeen && has("radio counters  32:") && s.c.ops == o, "asleep but answering: counters read, then in through the door");
    s.ms(10000); s.c.silentAsleep = true; s.c.flash[0x2100] ^= 1; go(s, VERIFY); want(s, "differs", R.wrong == 1 && s.c.ops == o, "one bit different is found");
    go(s, WRITE); want(s, "written", right(s) && R.erased == 2 && R.written == 2, "running, asleep label written again: only the wrong page and the boot loader"); }
  for (long every : {200000L, 25000L}) { Sim s; s.c.stopped = false; s.c.dhcsr = 0; s.c.bootEvery = every; s.c.clearsDebug = true; s.c.killedInReset = every < 100000; go(s, WRITE); want(s, "written", right(s), "blank chip that keeps resetting"); }
  { Sim s; s.c.waitEvery = 5; go(s, WRITE); want(s, "written", right(s), "chip asks to wait every fifth time"); }
  { Sim s; s.c.refuses22 = true; go(s, WRITE); want(s, "written", right(s), "chip wants the other bus setting"); }
  { Sim s; s.c.stopFails = 40; go(s, WRITE); want(s, "written", right(s), "first 40 stop requests ignored"); }
  { Sim s; s.c.flipWord = 3000; go(s, WRITE); want(s, "written", right(s) && R.erased >= 1, "one word written wrongly: page done again"); }
  { Sim s; for (int i = 0; i < 0x2000 * N; i++) s.c.flash[i] = (uint8_t)rand(); go(s, WRITE); want(s, "written", right(s) && R.erased == N, "full of something else"); }
  // refusals, before anything is touched
  { Sim s; s.c.sboot = 1; go(s, WRITE); want(s, "secure-boot", untouched(s), "secure boot on: refused"); }
  { Sim s; s.c.sboot = 7; go(s, WRITE); want(s, "secure-boot", untouched(s), "unknown secure boot word: refused"); }
  { Sim s; s.c.lockWord = 0x27; go(s, WRITE); want(s, "locked", untouched(s), "locked chip"); }
  { Sim s; s.c.info[4] = 0; go(s, WRITE); want(s, "wrong-chip", untouched(s), "other chip"); }
  { Sim s; s.c.mode = Chip::DEAD; go(s, WRITE); want(s, "no-contact", untouched(s), "no contact"); }
  { Sim s; s.c.stopFails = 1 << 30; go(s, WRITE); want(s, "not-stopped", untouched(s), "stop never works"); }
  { Sim s; s.c.wdogOn = true; s.c.wdogCfg = 0xB0012; go(s, WRITE); want(s, "watchdog", untouched(s), "watchdog that counts while stopped"); }
  { Sim s; memcpy(&s.c.flash[0], IMG, sizeof IMG); s.c.flash[0x2100] ^= 1; s.c.noDoor = true; s.c.image = (uint8_t *)IMG; go(s, WRITE); want(s, "flash-locked", untouched(s), "a boot loader without the door: said so, nothing broken (why the door is needed)"); }
  { Sim s; go(s, START); want(s, "differs", untouched(s), "start without our program: refused"); }
  { Sim s; Swd<Sim> d(s, 5, 3); uint32_t v = 1; bool ok = !d.connect() && !d.power() && d.apId(3, v) == REFUSED;
    const uint32_t no[][2] = {{0x40030040, 0}, {0x40030120, 1}, {0x40031120, 1}, {MSC_WRITECMD, 0x100}, {MSC_WRITECMD, 0x20}, {MSC_ADDRB, 0x40000}, {MSC_ADDRB, 0x0FE00000}, {MSC_ADDRB, 2}, {MSC_LOCK, 1}, {MSC_WRITECTRL, 2}, {AIRCR, 0x05FA0004}, {WDOG_EN, 0}, {0x4003C070, 0}, {0x20000000, 0}, {CLKEN1_SET, 1}};
    for (auto &x : no) ok = ok && d.poke(x[0], x[1]) == REFUSED;
    ok = ok && d.program(0x3FFFC, IMG, 2) == REFUSED && d.program(0x0FE00000, IMG, 1) == REFUSED && s.c.illegal.empty() && untouched(s);
    printf("%s  mass erase, page locks, user data page, resets, pins, RAM, port 3: refused\n", ok ? "ok  " : "FAIL"); fails += !ok; }
  }
  if (part >= 1) {                                // interrupted at many points, then the same job once more
    Sim ref; go(ref, WRITE); long n = ref.c.xfers, m = ref.c.ops; int bad = 0, c = 0, half = 0;
    auto judge = [&](Sim &s, const char *what, long at) {
      c++; bool b0 = s.c.bootComplete(); uint32_t sv; memcpy(&sv, &s.c.flash[4], 4); bool empty = sv == 0xFFFFFFFF; bool okMid = empty || (b0 && right(s)); half += !right(s);
      s.c.cutAfter = -1; s.c.dieAtOp = -1; s.c.mode = Chip::JTAG; s.c.lose(); s.c.coreReset(); s.c.stopped = false; s.c.dhcsr = 0; go(s, WRITE);
      if (!okMid || strcmp(R.stage, "written") || !right(s) || !s.c.illegal.empty()) { bad++; printf("FAIL %s %ld: %s%s\n", what, at, R.stage, okMid ? "" : ", half a boot loader with a start address"); for (auto &x : s.c.illegal) printf("     %s\n", x.c_str()); } };
    for (int i = part - 1; i < 24; i += 3) { Sim s; s.c.cutAfter = 5 + (n - 6) * i / 24; go(s, WRITE); judge(s, "contact lost at", i); }
    for (int i = part - 1; i < 24; i += 3) { Sim s; s.c.dieAtOp = 1 + (m - 1) * i / 23; go(s, WRITE); judge(s, "battery out at", i); }
    if (part == 3) for (long at : {m, m - 1, m - 3, m - 4, m - 5}) { Sim s; s.c.dieAtOp = at; go(s, WRITE); judge(s, "battery out near the end at", at); }
    for (int i = part - 1; i < 12; i += 3) { Sim s; for (int k = 0; k < 0x2000 * N; k++) s.c.flash[k] = (uint8_t)(k * 7); s.c.dieAtOp = 1 + (m + 4) * i / 12; go(s, WRITE); if (!i) { go(s, VERIFY); } judge(s, "old contents, battery out at", i); }
    // short trouble the job has to get over by itself
    for (int i = part - 1; i < 12; i += 3) { Sim s; s.c.resetAtOp = 1 + (m - 1) * i / 11; go(s, WRITE); c++; if (strcmp(R.stage, "written") || !right(s) || !s.c.illegal.empty()) { bad++; printf("FAIL chip restarted at %d: %s\n", i, R.stage); for (auto &x : s.c.illegal) printf("     %s\n", x.c_str()); } }
    for (int i = part - 1; i < 12; i += 3) { Sim s; s.c.wedgeAt = 300 + (n - 400) * i / 12; go(s, WRITE); c++; if (strcmp(R.stage, "written") || !right(s) || !s.c.illegal.empty()) { bad++; printf("FAIL transfer stuck at %d: %s\n", i, R.stage); for (auto &x : s.c.illegal) printf("     %s\n", x.c_str()); } }
    printf("%s  part %d: %d interruptions, %d left a half-written chip; the next run always completed it\n", bad ? "FAIL" : "ok  ", part, c, half); fails += bad;
  }
  printf("%s  longest log %zu\n", most < 38000 ? "ok  " : "FAIL", most); fails += most >= 38000;
  return fails != 0;
}
#endif
