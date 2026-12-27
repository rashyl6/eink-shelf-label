// SPDX-License-Identifier: GPL-3.0-or-later
// The version 9 job: stop the core the way version 5 (3-chip-check) did, load the panel program and the picture into RAM, check everything, start it once,
// watch, let the chip sleep. The chip does the picture and the power-off alone. After the start this side never resets or stops it.
// Flash is not touched.
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "swd.h"
#include "program.h"

struct JobResult {
  // none running / before the start: no-contact locked wrong-chip not-stopped load-failed check-failed
  // after the start: panel-refused (no high voltage used), picture-error, done, no-final-status
  const char *stage = "none", *doing = "", *why = "";
  bool started = false, supplyOff = false, asleep = false, otpOk = false;
  int percent = 0, attempts = 0, rounds = 0;
  uint32_t box[32] = {};
  uint32_t otp[1024] = {};
};

template <class Hal>
class Job {
 public:
  typedef void (*Log)(const char *);
  typedef void (*Tick)();
  Job(Hal &h, int clk, int dio, JobResult &r, Log out, Tick tick) : h(h), swd(h, clk, dio), r(r), out(out), tick(tick) {}
  void run() {
    r.stage = "running";
    r.stage = steps();
    swd.release();
    h.resetRelease();
    r.doing = "";
    log("result: %s", r.stage);
  }

 private:
  Hal &h;
  Swd<Hal> swd;
  JobResult &r;
  Log out;
  Tick tick;
  bool quiet = false;  // rounds 2-4: only the outcome, so that the board's log (40 KB) always has room for the start
  enum { STAGE = 1, ERROR, HV, PSR, ID, PON_MS, REFRESH_MS, POFF_MS, FINISHED, OK_SLEEP, MS };
  enum How { ATTACH, UNDER, PULSE };
  struct Try { How how; int wait, half; };

  void log(const char *f, ...) {
    if (quiet) return;
    char b[200];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    out(b);
  }
  void doing(const char *w, int pct = 0) { r.doing = w; r.percent = pct; tick(); }

  const char *steps() {
    const char *s = "no-contact";
    // Nothing has been drawn while this loop runs. Only contact problems are tried again.
    for (r.rounds = 1; r.rounds <= 5; r.rounds++) {
      log("round %d of 5", r.rounds);
      s = prepare();
      if (!s) break;
      log("round %d: %s", r.rounds, s);
      if (strcmp(s, "no-contact") && strcmp(s, "not-stopped") && strcmp(s, "load-failed")) return s;
      h.ms(1000);
    }
    if (s) return s;
    if ((r.why = check())[0]) { log("NOT started: %s", r.why); return "check-failed"; }

    doing("Starting");
    Err e = swd.poke(DHCSR, 0xA05F0001);
    r.started = true;           // whatever the answer was: it may be running
    swd.running = true;
    log("started: %s", errText(e));
    return watch();
  }

  // nullptr = stopped, right chip, program and picture in RAM
  const char *prepare() {
    quiet = r.rounds > 1 && r.rounds < 5;
    const char *s = stopLikeVersion5();
    quiet = false;
    if (s) return s;
    uint32_t info[4];
    if (swd.readMem(INFO, 0, info, 4)) return "not-stopped";
    log("part %08lX, memory %08lX", (unsigned long)info[1], (unsigned long)info[3]);
    if (info[1] != 0x00160849 || (info[3] >> 16 & 0x7FF) != 32) return "wrong-chip";

    doing("Sending the picture to the chip");
    uint32_t box[48];
    fillBox(box);
    if (!load(0x20000000, PROGRAM, sizeof PROGRAM / 4, 0) || !load(0x20001000, PICTURE, sizeof PICTURE / 4, 10) || !load(MAILBOX, box, 48, 100)) return "load-failed";
    return nullptr;
  }
  static void fillBox(uint32_t *box) { memset(box, 0, 48 * 4); box[0] = 0x484A3036; box[12] = 21; box[13] = PICTURE_SUM; }

  // ---- From here to the next line of dashes: version 5's way to the stopped core, step by step the same (proven on this chip).
  void pulse(int wait) { h.resetLow(); h.ms(50); h.resetRelease(); h.ms(wait); }
  bool step(const char *name, Err e) {
    int ack = swd.lastAck;
    uint32_t cs = 0;
    Err c = swd.ctrlStat(cs);
    log("  %-22s %s, ack %d, ctrl/stat %s%08lX", name, errText(e), ack, c ? "unreadable " : "", (unsigned long)cs);
    return !e;
  }
  const char *stopLikeVersion5() {
    doing("Checking that the chip is unlocked");
    Err e = NO_CONTACT;
    const char *verdict = nullptr;
    Status st;
    bool unlocked = false;
    static const int W[] = {20, 200, 5, 500, 50, 1000};
    for (int i = 0; i < 6; i++) {
      h.setHalf(i < 3 ? 5 : 20);
      pulse(W[i]);
      if (!(e = swd.connect()) && !(e = swd.power())) e = swd.getStatus(st);
      log("status try %d: %s, ack %d", i + 1, errText(e), swd.lastAck);
      if (!e) break;
    }
    if (!e && !(verdict = judge(st))) unlocked = true;
    if (verdict) return verdict;

    doing("Stopping the processor");
    if (!stopCore()) return swd.dpidr ? "not-stopped" : "no-contact";
    if (!unlocked) {
      for (int t = 0; t < 3 && (e = swd.getStatus(st)); t++) if (swd.connect() || swd.power()) h.ms(5);
      log("status with the core stopped: %s", errText(e));
      if (e) return "not-stopped";
      if ((verdict = judge(st))) return verdict;
    }
    return nullptr;
  }
  const char *judge(const Status &st) {
    log("id %08lX, SE version %08lX, lock word %02lX", (unsigned long)swd.dpidr, (unsigned long)st.seVersion, (unsigned long)st.lock);
    if (swd.dpidr != 0x6BA02477 || (st.seVersion >> 24) != 1) return "wrong-chip";
    return st.locked() ? "locked" : nullptr;
  }
  bool stopCore() {
    static const Try T[] = {{ATTACH, 0, 5}, {UNDER, 0, 5}, {PULSE, 0, 5}, {PULSE, 1, 5}, {PULSE, 3, 5}, {PULSE, 10, 5}, {PULSE, 50, 5},
                            {UNDER, 0, 20}, {UNDER, 2, 20}, {PULSE, 0, 20}, {PULSE, 2, 20}, {PULSE, 20, 20}, {PULSE, 200, 20}, {ATTACH, 0, 50}, {UNDER, 0, 50}};
    for (int round = 0; round < 2; round++)
      for (const Try &t : T) {
        r.attempts++;
        log("stop try %d: %s, wait %d ms, half clock %d us", r.attempts, t.how == ATTACH ? "attach" : t.how == UNDER ? "under reset" : "after a reset pulse", t.wait, t.half);
        h.setHalf(t.half);
        bool ok = tryStop(t);
        h.resetRelease();
        if (ok) return true;
        tick();
        h.ms(20);
      }
    return false;
  }
  Err attach() { Err e = swd.connect(); return e ? e : swd.power(); }
  Err arm() {
    Err e = GOOD;
    for (uint32_t base : {0x22000000u, 0x23000000u}) {
      swd.cswBase = base;
      if (!(e = swd.poke(DHCSR, 0xA05F0001)) && !(e = swd.poke(DEMCR, 1))) return GOOD;
      if (e != FAULT) return e;
    }
    return e;
  }
  bool tryStop(const Try &t) {
    if (t.how == PULSE) pulse(t.wait);
    if (t.how == UNDER) {
      h.resetLow(); h.ms(20);
      bool armedInReset = step("held in reset: connect", attach());
      if (armedInReset) armedInReset = step("held in reset: arm", arm());
      h.resetRelease();
      if (t.wait) h.ms(t.wait);
      Err e = armedInReset ? swd.poke(DHCSR, 0xA05F0003) : LINK;
      if (e && !(e = attach()) && !(e = arm())) e = swd.poke(DHCSR, 0xA05F0003);
      if (!step("released: stop", e)) return false;
    } else {
      Err e = attach();
      if (!e) e = arm();
      if (!e) e = swd.poke(DHCSR, 0xA05F0003);
      if (!step("connect, arm, stop", e)) {
        uint32_t v = 0;
        if (!step("  connect", attach())) return false;
        if (!step("  memory port id", swd.apId(0, v))) return false;
        log("    id %08lX", (unsigned long)v);
        if (!step("  memory port setting", swd.readCsw(v))) return false;
        log("    setting %08lX", (unsigned long)v);
        if (!step("  arm", arm())) return false;
        if (!step("  stop", swd.poke(DHCSR, 0xA05F0003))) return false;
      }
    }
    uint32_t v = 0;
    if (!step("read core state", swd.peek(DHCSR, v))) return false;
    log("    core state %08lX%s%s", (unsigned long)v, v & S_HALTED ? ", stopped" : "", v & S_LOCKUP ? ", lockup" : "");
    for (int i = 0; i < 10; i++) {  // must stay stopped, without a reset in between
      h.ms(20);
      Err e = swd.peek(DHCSR, v);
      if (e || !(v & S_HALTED) || (v & S_RESET)) { log("    did not stay stopped: %s, core state %08lX", errText(e), (unsigned long)v); return false; }
    }
    return true;
  }
  // -------------------------------------------------------------------------------------------------------------------------------

  bool load(uint32_t to, const uint32_t *w, int n, int pct) {
    static uint32_t back[256];
    for (int o = 0; o < n;) {
      uint32_t a = to + o * 4;
      int k = (0x400 - (a & 0x3FF)) / 4;
      if (k > n - o) k = n - o;
      bool ok = false;
      for (int t = 0; t < 4 && !ok; t++) {
        Err e = swd.writeRam(a, w + o, k);
        if (!e) e = swd.readMem(RAM, a - 0x20000000, back, k);
        ok = !e && !memcmp(back, w + o, k * 4);
        if (!ok) { log("load at %08lX: %s, again", (unsigned long)a, errText(e)); if (attach()) h.ms(20); }
      }
      if (!ok) return false;
      o += k;
      if (n > 1000) doing("Sending the picture to the chip", pct + o * (100 - pct) / n);
    }
    return true;
  }

  static uint32_t crc(uint32_t c, const uint32_t *w, int n) {
    for (int i = 0; i < n; i++) { c ^= w[i]; for (int k = 0; k < 32; k++) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0); }
    return c;
  }
  // Reads the chip's RAM once more and compares checksums.
  bool sameInRam(const char *name, uint32_t at, const uint32_t *w, int n) {
    static uint32_t back[256];
    uint32_t c = 0xFFFFFFFF;
    for (int o = 0; o < n;) {
      int k = (0x400 - ((at + o * 4) & 0x3FF)) / 4;
      if (k > n - o) k = n - o;
      Err e = swd.readMem(RAM, at - 0x20000000 + o * 4, back, k);
      if (e) { log("reading %s back: %s", name, errText(e)); return false; }
      c = crc(c, back, k);
      o += k;
    }
    uint32_t good = crc(0xFFFFFFFF, w, n);
    log("%s in RAM: checksum %08lX, expected %08lX", name, (unsigned long)c, (unsigned long)good);
    return c == good;
  }

  // Everything that must be true before the start. "" = all right, otherwise the reason. Starts nothing.
  const char *check() {
    doing("Checking everything before the start");
    Err e;
    uint32_t v = 0, sp = PROGRAM[0], pc = PROGRAM[1] & ~1u, psr = 0x01000000, zero = 0;
    // The blank chip crashed before it was stopped (empty program memory). Make the core forget that, or the program would run as a
    // crash handler and its own safety net (switch off after a fault) would not work.
    if ((e = swd.coreReg(16, false, v))) return "the processor state could not be read";
    log("program status when stopped: %08lX", (unsigned long)v);
    if ((e = swd.poke(AIRCR, 0x05FA0002)) || (e = swd.poke(SHCSR, 0)) || (e = swd.poke(VTOR, 0x20000000)) || (e = swd.coreReg(20, true, zero)) ||
        (e = swd.coreReg(13, true, sp)) || (e = swd.coreReg(17, true, sp)) || (e = swd.coreReg(15, true, pc)) || (e = swd.coreReg(16, true, psr)))
      return "the start values could not be written";

    // The watchdog. Its bus clock is normally off; on only for the reading.
    uint32_t en = 1, cfg = 0;
    e = swd.poke(CLKEN0_SET, WDOG_CLK);
    if (!e) e = swd.peek(WDOG_EN, en);
    if (!e) e = swd.peek(WDOG_CFG, cfg);
    Err off = swd.poke(CLKEN0_CLR, WDOG_CLK);
    log("watchdog: %s, enable %lu, setting %08lX", errText(e ? e : off), (unsigned long)en, (unsigned long)cfg);
    if (e || off) return "the watchdog could not be read";
    if (en) return "the watchdog is on and could cut the picture short";

    static uint32_t box[48], prog[sizeof PROGRAM / 4];
    fillBox(box);
    memcpy(prog, PROGRAM, sizeof PROGRAM);
    memcpy(prog + 16, box, sizeof box);
    if (!sameInRam("program", 0x20000000, prog, sizeof prog / 4)) return "the program in the chip is not the same";
    if (!sameInRam("picture", 0x20001000, PICTURE, sizeof PICTURE / 4)) return "the picture in the chip is not the same";

    uint32_t gotPc = 0, gotSp = 0, gotMain = 0, gotPsr = 0, gotVt = 0, act = 0, masks = 0;
    if ((e = swd.coreReg(15, false, gotPc)) || (e = swd.coreReg(13, false, gotSp)) || (e = swd.coreReg(17, false, gotMain)) || (e = swd.coreReg(16, false, gotPsr)) ||
        (e = swd.coreReg(20, false, masks)) || (e = swd.peek(VTOR, gotVt)) || (e = swd.peek(SHCSR, act)) || (e = swd.peek(DHCSR, v)))
      return "the start values could not be read back";
    log("start address %08lX, stack %08lX / %08lX, program status %08lX", (unsigned long)gotPc, (unsigned long)gotSp, (unsigned long)gotMain, (unsigned long)gotPsr);
    log("vectors %08lX, crash flags %08lX, masks %08lX, core state %08lX", (unsigned long)gotVt, (unsigned long)act, (unsigned long)masks, (unsigned long)v);
    if (gotPc != pc) return "wrong start address";
    if (gotSp != sp || gotMain != sp) return "wrong stack pointer";
    if (gotVt != 0x20000000) return "wrong vector table";
    if ((gotPsr & 0x010001FF) != 0x01000000 || (act & 0x0030FDBF) || masks) return "the processor still remembers the crash";
    if (!(v & S_HALTED) || (v & (S_LOCKUP | S_RESET))) return "the processor did not stay stopped";
    return "";
  }

  bool readBox() {
    uint32_t b[32];
    if (swd.readMem(RAM, 0x40, b, 32)) return false;
    if (b[0] != 0x484A3036) return false;
    memcpy(r.box, b, sizeof b);
    return true;
  }

  const char *watch() {
    uint32_t last = 0xFFFFFFFF;
    int silent = 0;
    // The program is finished after at most about 90 s; it would sleep by itself 60 s later.
    for (int s = 0; s < 130; s++) {
      h.ms(1000);
      if (!readBox()) {
        if (!silent++) log("%d s: cannot read the chip right now, it goes on by itself", s + 1);
        if (!attach()) (void)readBox();
        continue;
      }
      silent = 0;
      uint32_t st = r.box[STAGE];
      if (st != last) log("%d s: step %lu, high voltage state %lu, error %lX", s + 1, (unsigned long)st, (unsigned long)r.box[HV], (unsigned long)r.box[ERROR]);
      last = st;
      doing(st < 7 ? "Preparing the screen" : st < 9 ? "The screen is changing. It flickers for about 20 seconds" : "Switching the screen off", 0);
      if (r.box[FINISHED] == 0xD00E) break;
    }
    if (r.box[FINISHED] != 0xD00E) return "no-final-status";
    r.supplyOff = true;
    log("panel id %04lX, setting %04lX, chip time %lu ms", (unsigned long)r.box[ID], (unsigned long)r.box[PSR], (unsigned long)r.box[MS]);
    log("power on %lu ms, refresh %lu ms, power off %lu ms, high voltage state %lu (2 = off, confirmed)", (unsigned long)r.box[PON_MS], (unsigned long)r.box[REFRESH_MS],
        (unsigned long)r.box[POFF_MS], (unsigned long)r.box[HV]);
    const uint32_t *b = r.box;
    log("panel id %06lX, memory checksums %08lX %08lX, slowly %08lX %08lX", (unsigned long)b[31], (unsigned long)b[16], (unsigned long)b[17], (unsigned long)b[18], (unsigned long)b[19]);
    log("status answers (1xx = asked): start %lX, picture sent %lX, power on %lX, refreshed %lX, power off %lX", (unsigned long)b[20], (unsigned long)b[21], (unsigned long)b[22],
        (unsigned long)b[23], (unsigned long)b[25]);
    log("BUSY ms: after reset %lu, soft reset %lu, picture %lu, fell %lu after refresh command; fell at power on: %lu", (unsigned long)b[26], (unsigned long)b[27], (unsigned long)b[28],
        (unsigned long)b[29], (unsigned long)b[30]);
    r.otpOk = true;
    for (int k = 0; k < 4 && r.otpOk; k++)   // the copy lies at 0x6280: pieces must not cross a 1 KB border
      r.otpOk = !swd.readMem(RAM, 0x6280 + k * 1024, r.otp + k * 256, 96) && !swd.readMem(RAM, 0x6400 + k * 1024, r.otp + k * 256 + 96, 160);
    // Let it sleep: tell the program, then take the debugger away.
    Err e = swd.poke(SLEEP_OK, 0x51EE);
    if (!e) e = swd.poke(DEMCR, 0);
    if (!e) e = swd.poke(DHCSR, 0xA05F0000);
    if (!e) e = swd.debugOff();
    swd.release();
    log("told to sleep: %s", errText(e));
    h.ms(3000);
    r.asleep = !e && swd.connect() == NO_CONTACT;   // a sleeping chip does not answer
    log("chip %s", r.asleep ? "is silent: asleep" : "still answers");
    if (r.box[HV] == 0) return "panel-refused";
    return r.box[ERROR] || r.box[HV] != 2 ? "picture-error" : "done";
  }
};
