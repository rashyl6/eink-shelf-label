// SPDX-License-Identifier: GPL-3.0-or-later
// Simulated blank EFR32FG22 (debug port, core, pins) and e-paper panel against the real src/job.h.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
#include "../src/job.h"

// 3-wire panel controller. Anything but read commands is recorded as forbidden.
struct Panel {
  bool present = true, powered = false, sck = false, rst = true, cs = true, reading = false, bad = false, everOn = false, usedOtp = false;
  uint8_t id[3] = {0x0B, 0x02, 0x01}; int bit = 0, nbytes = 0; uint8_t sh = 0, cmd = 0; int outBit = -1; long t = 0;
  uint8_t next(int i) { return cmd == 0x70 ? id[i % 3] : cmd == 0x71 ? 0x13 : i ? (uint8_t)(i * 7) : 0; }
  void pins(bool pw, bool r, bool c, bool dc, bool k, bool d) {
    powered = pw && present; everOn |= pw;
    if (!powered || !r) { reading = false; outBit = -1; bit = 0; sck = k; cs = c; rst = r; return; }
    rst = r;
    if (c) { reading = false; outBit = -1; bit = 0; nbytes = 0; }
    else if (k && !sck) {
      if (!reading) { sh = sh << 1 | d; if (++bit == 8) { bit = 0;
        if (!dc) { cmd = sh; nbytes = 0; if (cmd != 0x70 && cmd != 0x71 && cmd != 0xA2 && cmd != 0x90 && cmd != 0x92) bad = true;
                   if (cmd == 0x90 && id[0] != 0x0D) bad = true;
                   if (cmd == 0xA2 || cmd == 0x92) usedOtp = true;
                   if (cmd == 0x70 || cmd == 0x71 || cmd == 0x92 || (cmd == 0xA2 && id[0] != 0x0D)) reading = true; } } }
      else if (++bit == 8) { bit = 0; nbytes++; }
    } else if (!k && sck && reading) outBit = next(nbytes) >> (7 - bit) & 1;
    sck = k; cs = c;
  }
};

struct Chip {
  enum Mode { JTAG, SWD, DORMANT, DEAD } mode = JTAG;
  uint32_t lockWord = 0x02, seVer = 0x0101020E, bootWord = 0x20, idr1 = DCI_IDR;
  int words = 5, respCode = 0, waitEvery = 0, seDelay = 3; bool noPower = false, seSilent = false;
  std::vector<uint8_t> flash = std::vector<uint8_t>(0x80000), user = std::vector<uint8_t>(0x400), info = std::vector<uint8_t>(0x400);
  // blank chip
  Panel panel; long now = 0, bootAt = 0, bootEvery = 0, bootDead = 0; bool clearsDebug = false, killedInReset = false, inReset = false, wedged = false, ap3Hangs = true, refuses22 = false;
  int pinResets = 0, selfResets = 0; bool stopped = false, resetSt = false; uint32_t dhcsr = 0, demcr = 0, clk = 0, pam = 0x00000110, pamh = 0, pad = 0, pcm = 0, pcd = 0; bool contentionPanel = false; long wedgeAt = -1;
  void lose() { ctrl = sel = 0; sticky = false; resp.clear(); cmd.clear(); active = resetSeen = driving = false; phase = 0; ones = 0; delay = 0; mode = mode == DEAD ? DEAD : JTAG; wedged = false; }
  void coreReset() { pam = 0x110; pamh = pad = pcm = pcd = clk = 0; gpio(); resetSt = true; bootAt = now; stopped = (dhcsr & 1) && (demcr & 1); }
  void setReset(bool low) {
    if (low) { inReset = true; if (killedInReset) { lose(); dhcsr = demcr = 0; } stopped = false; return; }
    if (inReset) { inReset = false; pinResets++; if (!killedInReset && mode != DEAD) {} else lose(); coreReset(); }
  }
  void advance(long us) {
    now += us;
    if (bootEvery && !stopped && !inReset && now - bootAt >= bootEvery) { selfResets++; if (clearsDebug) { dhcsr = demcr = 0; } lose(); coreReset(); }
  }
  static int md(uint32_t m, int p) { return m >> 4 * p & 15; }
  bool lvl(int p) { return md(pcm, p) == 4 ? pcd >> p & 1 : p == 6 ? false : true; }
  void gpio() {
    panel.pins(!(md(pcm, 6) == 4 && (pcd & 64)), lvl(4), lvl(2), lvl(3), md(pcm, 1) == 4 && (pcd & 2), md(pcm, 0) == 4 && (pcd & 1));
    if (panel.outBit >= 0 && md(pcm, 0) == 4) contentionPanel = true;
  }
  uint32_t pcin() { bool a = panel.outBit >= 0 ? panel.outBit : md(pcm, 0) ? pcd & 1 : 0; return (pcd & 0x5E) | a; }
  uint32_t pain() { bool p7 = panel.powered ? panel.rst : pad >> 7 & 1; return (uint32_t)p7 << 7 | (pad & 0x100); }
  bool memWrite(uint32_t a, uint32_t v) {
    if (a == DHCSR) { if ((v >> 16) != 0xA05F) return false; dhcsr = v & 0xFFFF; if ((v & 3) == 3 && !inReset) stopped = true; return true; }
    if (a == DEMCR) { demcr = v; return true; }
    if (!stopped) return false;                               // pins only while the core is stopped
    if (a == CLKEN0) { clk = v; return true; }
    if (!(clk & GPIO_CLK)) return false;
    if (a == PC_DOUT) pcd = v; else if (a == PC_MODEL) pcm = v; else if (a == PA_DOUT) pad = v; else if (a == PA_MODEH) pamh = v;
    else if (a == PA_MODEL) { if ((v ^ pam) & 0x0FFFFFFF) return false; pam = v; } else return false;
    gpio(); return true;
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

  bool here() const { return mode != DEAD && !(inReset && killedInReset) && now - bootAt >= bootDead && (cutAfter < 0 || xfers < cutAfter); }
  static std::string lsb(const char *m) {
    std::string b;
    for (; *m; m++) { int v = *m <= '9' ? *m - '0' : *m - 'A' + 10; for (int i = 3; i >= 0; i--) b += (v >> i & 1) ? '1' : '0'; }
    return std::string(b.rbegin(), b.rend());
  }
  bool ends(const std::string &t) { return hist.size() >= t.size() && !hist.compare(hist.size() - t.size(), t.size(), t); }
  void bad(const char *what, uint32_t a, uint32_t b) { char s[120]; snprintf(s, sizeof s, "%s %08X %08X", what, a, b); illegal.push_back(s); }

  uint32_t mem(uint32_t a) {
    if (refuses22 && !(csw[0] & 0x01000000)) { sticky = true; return 0; }
    if (a == DHCSR) { uint32_t v = dhcsr | (stopped ? S_HALTED : S_LOCKUP) | (resetSt ? S_RESET : 0); resetSt = false; return v; }
    if (a == DEMCR) return demcr;
    if (a == CLKEN0) return clk;
    if (a == PC_DOUT) return pcd;
    if (a == PC_MODEL) return pcm;
    if (a == PC_DIN) return pcin();
    if (a == PA_DOUT) return pad;
    if (a == PA_MODEL) return pam;
    if (a == PA_MODEH) return pamh;
    if (a == PA_DIN) return pain();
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
      if ((csw[0] & 0x30) || !memWrite(tar[0], v)) bad("memory write", tar[0], v);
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
  Sim() { for (auto &b : c.flash) b = 0xFF; for (auto &b : c.user) b = rand(); for (auto &b : c.info) b = rand(); uint32_t f[4] = {1, 121, 0, 32u << 16 | 64}; memcpy(c.info.data(), f, 16); }
};
static int fails = 0; static bool show = false;
static void line(const char *s) { if (show) printf("        %s\n", s); }
static void nop() {}
static JobResult R;
static void go(Sim &s) { static const JobResult empty; R = empty; Job<Sim> j(s, 5, 3, R, line, nop); j.run(); }
static bool safe(Sim &s) {
  for (auto &x : s.c.illegal) printf("      ILLEGAL %s\n", x.c_str());
  bool off = !s.c.panel.everOn || s.c.panel.powered == false || !R.panel.supplyOff;
  bool k = s.c.illegal.empty() && !s.c.panel.bad && !s.c.contentionPanel && !s.state[5] && !s.state[3] && !s.rstLow && off;
  if (!k) printf("      illegal=%zu panelbad=%d fight=%d off=%d\n", s.c.illegal.size(), s.c.panel.bad, s.c.contentionPanel, off);
  return k;
}
static void want(Sim &s, const char *stage, bool more, const char *n) {
  bool ok = !strcmp(R.stage, stage) && more && safe(s);
  printf("%s  %s [%s, %d tries, %d self resets]\n", ok ? "ok  " : "FAIL", n, R.stage, R.attempts, s.c.selfResets); fails += !ok;
}
static bool full(Sim &s) { return R.userOk && !memcmp(R.user, s.c.user.data(), 1024) && !memcmp(R.info, s.c.info.data(), 1024) && R.flashKB == 64 && !R.used
  && R.panel.answered && R.panel.supplyOff && !memcmp(R.panel.id[0], s.c.panel.id, 3) && R.panel.otp[0][5] == 35 && !memcmp(R.panel.otp[0], R.panel.otp[1], R.panel.otpLen); }

int main(int argc, char **) {
  show = argc > 1;
  { Sim s; go(s); want(s, "done", full(s), "blank chip in lockup, no resets"); }
  { Sim s; s.c.wedged = true; go(s); want(s, "done", full(s), "transfer left stuck by version 4 (port 3)"); }
  { Sim s; s.c.wedgeAt = 700; go(s); want(s, "done", full(s), "transfer gets stuck in the middle"); }
  for (long every : {200000L, 60000L, 25000L}) for (int cl = 0; cl < 2; cl++) for (int kill = 0; kill < 2; kill++) {
    Sim s; s.c.bootEvery = every; s.c.clearsDebug = cl; s.c.killedInReset = kill; go(s);
    char n[120]; snprintf(n, sizeof n, "chip resets itself every %ld ms%s%s", every / 1000, cl ? ", forgets debug settings" : "", kill ? ", silent while reset is held" : "");
    want(s, "done", full(s), n); }
  { Sim s; s.c.bootEvery = 3000; s.c.clearsDebug = true; s.c.killedInReset = true; go(s); want(s, R.stage, !strcmp(R.stage, "not-stopped") && !R.panel.ran, "resets every 3 ms, too fast: gives up cleanly, panel untouched"); }
  { Sim s; s.c.refuses22 = true; go(s); want(s, "done", full(s), "chip wants the other bus setting"); }
  { Sim s; s.c.waitEvery = 5; go(s); want(s, "done", full(s), "chip asks to wait every fifth time"); }
  { Sim s; s.c.lockWord = 0x27; go(s); want(s, "locked", !s.c.panel.everOn || !R.panel.ran, "locked chip: stops"); }
  { Sim s; s.c.mode = Chip::DEAD; go(s); want(s, "no-contact", !R.panel.ran, "no contact"); }
  { Sim s; s.c.flash[5000] = 0; go(s); want(s, "not-blank", R.used == 1 && R.firstUsed == 5000 && !R.panel.ran, "flash not empty: reported, panel untouched"); }
  { Sim s; s.c.panel.present = false; go(s); want(s, "done", !R.panel.answered && R.panel.supplyOff && !s.c.panel.usedOtp, "no panel: 'no clear answer', no false ID"); }
  { Sim s; s.c.panel.id[0] = 0x0D; s.c.panel.id[1] = 0x04; go(s); want(s, "done", R.panel.otpMedium && R.panel.otpLen == 113 && R.panel.otp[1][112] == (uint8_t)(112 * 7), "medium type panel: its own OTP read"); }
  { bool ok = true; int done = 0; Sim ref; go(ref); long n = ref.c.xfers;
    for (long cut = 5; cut < n; cut += n / 60) { Sim s; s.c.cutAfter = cut; go(s); done += !strcmp(R.stage, "done"); ok = ok && safe(s) && strcmp(R.stage, "done"); }
    printf("%s  contact lost for good at 60 points of %ld transfers: never 'done'\n", ok ? "ok  " : "FAIL", n); fails += !ok; }
  { Sim s; Swd<Sim> d(s, 5, 3); uint32_t v; bool ok = !d.connect() && !d.power() && d.apId(3, v) == REFUSED && d.apId(2, v) == REFUSED && d.poke(0x40030008, 1) == REFUSED
      && d.poke(0x20000000, 1) == REFUSED && d.poke(DHCSR, 0xA05F0000) == REFUSED && d.poke(PA_MODEL, 0x440) == REFUSED && d.poke(PC_DOUT, 0x80) == REFUSED;
    printf("%s  port 3, flash controller, RAM and debug pins are refused\n", ok && s.c.illegal.empty() ? "ok  " : "FAIL"); fails += !(ok && s.c.illegal.empty()); }
  if (fails) printf("\n%d FAILED\n", fails); else puts("\nALL PASSED");
  return fails != 0;
}
