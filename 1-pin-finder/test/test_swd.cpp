// SPDX-License-Identifier: GPL-3.0-or-later
// Host-side simulation: a target SWJ-DP written from the ARM ADIv5.2 rules, wired to three simulated pins.
//   g++ -std=c++17 -Wall -Wextra -o /tmp/swdtest test/test_swd.cpp && /tmp/swdtest
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <string>
#include "../src/swd.h"

enum Mode { JTAG, SWD, DORMANT, DEAD };

struct Target {
  Mode mode = JTAG;
  uint32_t id = 0x6BA02477;
  int clkPin = 3, dioPin = 4;
  int ackCode = 1;
  bool badParity = false;
  bool driving = false, out = true;
  int ones = 0; bool resetSeen = false, active = false;
  std::string hist;              // last sampled bits, oldest first
  int phase = 0;                 // 0 idle, 1 request, 2 respond
  int nreq = 0; uint8_t req = 0;
  std::deque<int> tx;            // -1 = not driving
  int reads = 0, otherRequests = 0, badRequests = 0;

  static std::string lsb(const char *msbHex) {  // hex string, most significant first -> bits in send order
    std::string b;
    for (const char *p = msbHex; *p; p++) {
      int v = *p <= '9' ? *p - '0' : *p - 'A' + 10;
      for (int i = 3; i >= 0; i--) b += ((v >> i) & 1) ? '1' : '0';
    }
    return std::string(b.rbegin(), b.rend());
  }
  static bool ends(const std::string &s, const std::string &t) {
    return s.size() >= t.size() && s.compare(s.size() - t.size(), t.size(), t) == 0;
  }

  void rising(bool d) {
    if (mode == DEAD) return;
    if (phase == 2) {            // response running: put out the next bit after this edge
      if (tx.empty()) { phase = 0; driving = false; }
      else { int b = tx.front(); tx.pop_front(); driving = b >= 0; if (b >= 0) out = b; }
      return;
    }
    hist += d ? '1' : '0';
    if (hist.size() > 400) hist.erase(0, 200);
    ones = d ? ones + 1 : 0;
    if (mode == JTAG) {
      if (ends(hist, std::string(50, '1') + lsb("E79E"))) { mode = SWD; active = false; resetSeen = false; ones = 0; }
      return;
    }
    if (mode == DORMANT) {
      static const std::string wake = std::string(8, '1') + lsb("19BC0EA2E3DDAFE986852D956209F392") + "0000" + lsb("1A");
      if (ends(hist, wake)) { mode = SWD; active = false; resetSeen = false; ones = 0; }
      return;
    }
    if (ones >= 50) { resetSeen = true; active = false; phase = 0; return; }
    if (resetSeen && !active) { if (ends(hist, "00")) { active = true; resetSeen = false; phase = 0; } return; }
    if (!active) return;
    if (phase == 0) { if (!d) return; phase = 1; nreq = 0; req = 0; }
    req |= (uint8_t)d << nreq++;
    if (nreq < 8) return;
    bool ap = req & 2, rd = req & 4; int a = (req >> 3) & 3;
    bool par = (req >> 5) & 1, stop = (req >> 6) & 1, park = (req >> 7) & 1;
    bool want = (ap ^ rd ^ (a & 1) ^ (a >> 1)) & 1;
    if (par != want || stop || !park) { badRequests++; active = false; phase = 0; return; }
    if (ap || !rd || a) { otherRequests++; active = false; phase = 0; return; }
    reads++;
    // This edge is the park bit. The next rising edge ends the turnaround: ACK bit 0 appears after it.
    phase = 2;
    tx.clear();
    for (int i = 0; i < 3; i++) tx.push_back((ackCode >> i) & 1);
    if (ackCode == 1) {
      bool p = false;
      for (int i = 0; i < 32; i++) { bool b = (id >> i) & 1; tx.push_back(b); p ^= b; }
      tx.push_back(p ^ badParity);
    }
    tx.push_back(-1);
  }
};

struct Sim {
  static const int N = 8;
  Target t;
  int state[N] = {};             // 0 released, 1 pull-up, 2 output
  bool level[N] = {};
  int stuck[N];                  // -1 free, 0/1 wired to something strong
  bool noisy = false;
  int contention = 0, halves = 0;
  long cutAfterReads = -1;       // probe slips off after this many answers
  int shortA = -1, shortB = -1;  // two dots bridged
  Sim() { for (int i = 0; i < N; i++) stuck[i] = -1; }

  bool line(int p) {
    if (stuck[p] >= 0) return stuck[p];
    if (t.driving && p == t.dioPin && connected()) return t.out;
    if (state[p] == 2) return level[p];
    int o = p == shortA ? shortB : p == shortB ? shortA : -1;
    if (o >= 0 && state[o] == 2) return level[o];
    if (state[p] == 1) return true;
    return noisy ? rand() & 1 : false;
  }
  bool connected() const { return cutAfterReads < 0 || t.reads <= cutAfterReads; }
  void check() { if (t.driving && connected() && state[t.dioPin] == 2 && level[t.dioPin] != t.out) contention++; }
  void drive(int p, bool l) {
    bool before = line(t.clkPin);
    level[p] = l; state[p] = 2;
    check();
    if (p == t.clkPin && connected() && !before && line(p)) t.rising(line(t.dioPin));
  }
  void release(int p) { state[p] = 0; }
  void pullup(int p) { state[p] = 1; }
  bool read(int p) { return line(p) ^ (noisy && t.mode == DEAD && (rand() & 1)); }
  void half() { check(); halves++; }
};

static int fails = 0;
#define CHECK(c, name) do { bool ok_ = (c); printf("%s  %s\n", ok_ ? "ok  " : "FAIL", name); fails += !ok_; } while (0)

static const int PINS[3] = {3, 4, 5};

static int sweep(Sim &s, Hit &h) {
  int hits = 0;
  for (int c : PINS) for (int d : PINS) if (c != d) {
    Hit x;
    if (probePair(s, c, d, x)) { hits++; h = x; }
  }
  return hits;
}
static bool safe(const Sim &s) {
  bool z = true;
  for (int p : PINS) z = z && s.state[p] == 0;
  return z && s.t.otherRequests == 0 && s.contention == 0;
}

int main() {
  char name[160];
  for (Mode m : {JTAG, SWD, DORMANT})
    for (int c : PINS) for (int d : PINS) if (c != d) {
      Sim s; s.t.mode = m; s.t.clkPin = c; s.t.dioPin = d;
      Hit h; int n = sweep(s, h);
      snprintf(name, sizeof name, "found, start=%s SWCLK=GPIO%d SWDIO=GPIO%d", m == JTAG ? "JTAG" : m == SWD ? "SWD" : "dormant", c, d);
      CHECK(n == 1 && h.clk == c && h.dio == d && h.id == 0x6BA02477 && h.dormant == (m == DORMANT) && safe(s), name);
    }
  Hit h;
  { Sim s; s.t.mode = DEAD; CHECK(sweep(s, h) == 0 && safe(s), "nothing connected: no hit"); }
  { Sim s; s.t.mode = DEAD; s.noisy = true; srand(1); int n = 0; for (int i = 0; i < 20000; i++) n += sweep(s, h);
    CHECK(n == 0 && safe(s), "pure noise, 20000 sweeps: no hit"); }
  for (int v : {0, 1}) { Sim s; s.t.mode = DEAD; for (int p : PINS) s.stuck[p] = v;
    CHECK(sweep(s, h) == 0, v ? "all dots at battery voltage: no hit" : "all dots grounded: no hit"); }
  { Sim s; s.t.mode = DEAD; s.shortA = 3; s.shortB = 4; CHECK(sweep(s, h) == 0, "two dots bridged: no hit"); }
  { Sim s; s.t.badParity = true; CHECK(sweep(s, h) == 0 && safe(s), "wrong parity: no hit"); }
  { Sim s; s.t.ackCode = 2; CHECK(sweep(s, h) == 0, "ACK WAIT: no hit"); }
  { Sim s; s.t.ackCode = 4; CHECK(sweep(s, h) == 0, "ACK FAULT: no hit"); }
  { Sim s; s.t.id = 0; CHECK(sweep(s, h) == 0, "ID all zeros: no hit"); }
  { Sim s; s.t.id = 0xFFFFFFFF; CHECK(sweep(s, h) == 0, "ID all ones: no hit"); }
  { Sim s; s.cutAfterReads = 2; CHECK(sweep(s, h) == 0, "contact lost after 2 good reads: no hit"); }
  { Sim s; s.cutAfterReads = 3; CHECK(sweep(s, h) == 1, "3 good reads in a row: hit"); }
  { Sim s; Hit a; bool ok = true; for (int i = 0; i < 500; i++) ok = ok && sweep(s, a) == 1; CHECK(ok && safe(s), "500 sweeps in a row all find it"); }
  { Sim s; s.t.mode = DEAD; probePair(s, 3, 4, h); printf("      one silent pair = %d clocks\n", s.halves / 2); }
  printf(fails ? "\n%d FAILED\n" : "\nALL PASSED\n", fails);
  return fails != 0;
}
