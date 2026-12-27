// SPDX-License-Identifier: GPL-3.0-or-later
// The version 5 job: confirm unlocked, stop the core, read, check that flash is blank, then the harmless panel test.
// Hardware independent. Writes nothing to flash and contains no erase.
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "swd.h"

struct PanelResult {
  bool ran = false, supplyOff = false, answered = false, otpMedium = false;
  uint8_t id[4][3] = {}, flag[2] = {}, otp[2][113] = {};  // id/otp: read with SDA pulled up, pulled down (id: twice)
  int otpLen = 0;
  uint8_t busy[7] = {};  // bit 0/1 = PA7 with pull-up/down, bit 2/3 = PA8
  Err err = GOOD;
};
struct JobResult {
  const char *stage = "none";  // none running / no-contact locked wrong-chip not-stopped read-failed not-blank panel-failed done
  const char *doing = "";
  int percent = 0, attempts = 0, recoveries = 0;
  Status st;
  bool unlocked = false, stopped = false, infoOk = false, userOk = false, flashOk = false;
  uint32_t part = 0, msize = 0, flashKB = 0, used = 0, firstUsed = 0, user[256] = {}, info[256] = {};
  PanelResult panel;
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
  enum How { ATTACH, UNDER, PULSE };
  struct Try { How how; int wait, half; };

  void log(const char *f, ...) {
    char b[200];
    va_list a;
    va_start(a, f);
    vsnprintf(b, sizeof b, f, a);
    va_end(a);
    out(b);
  }
  void doing(const char *w, int pct = 0) { r.doing = w; r.percent = pct; tick(); }
  void pulse(int wait) { h.resetLow(); h.ms(50); h.resetRelease(); h.ms(wait); }

  // One logged step: name, answer code (1 ok, 2 wait, 4 fault, 7 or 0 silence) and CTRL/STAT.
  bool step(const char *name, Err e) {
    int ack = swd.lastAck;
    uint32_t cs = 0;
    Err c = swd.ctrlStat(cs);
    log("  %-22s %s, ack %d, ctrl/stat %s%08lX", name, errText(e), ack, c ? "unreadable " : "", (unsigned long)cs);
    return !e;
  }

  const char *steps() {
    doing("Checking that the chip is unlocked");
    Err e = NO_CONTACT;
    const char *verdict = nullptr;
    static const int W[] = {20, 200, 5, 500, 50, 1000};
    for (int i = 0; i < 6; i++) {
      h.setHalf(i < 3 ? 5 : 20);
      pulse(W[i]);
      if (!(e = swd.connect()) && !(e = swd.power())) e = swd.getStatus(r.st);
      log("status try %d: %s, ack %d", i + 1, errText(e), swd.lastAck);
      if (!e) break;
    }
    // A blank chip may reset itself faster than this check takes: then stop the core first and ask again.
    if (!e && !(verdict = judge())) r.unlocked = true;
    if (verdict) return verdict;

    doing("Stopping the processor");
    if (!stopCore()) return swd.dpidr ? "not-stopped" : "no-contact";
    r.stopped = true;
    if (!r.unlocked) {
      for (int t = 0; t < 3 && (e = swd.getStatus(r.st)); t++) if (swd.connect() || swd.power()) h.ms(5);
      log("status with the core stopped: %s", errText(e));
      if (e) return "read-failed";
      if ((verdict = judge())) return verdict;
      r.unlocked = true;
    }
    return readAll();
  }

  const char *judge() {
    log("id %08lX, SE version %08lX, lock word %02lX", (unsigned long)swd.dpidr, (unsigned long)r.st.seVersion, (unsigned long)r.st.lock);
    if (swd.dpidr != 0x6BA02477 || (r.st.seVersion >> 24) != 1) return "wrong-chip";
    return r.st.locked() ? "locked" : nullptr;
  }

  const char *readAll() {
    doing("Reading chip facts");
    if (!block(INFO, 0, r.info)) return "read-failed";
    r.infoOk = true;
    r.part = r.info[1]; r.msize = r.info[3];
    r.flashKB = r.msize & 0xFFFF;
    log("part %08lX, flash %lu KB, RAM %lu KB", (unsigned long)r.part, (unsigned long)r.flashKB, (unsigned long)(r.msize >> 16 & 0x7FF));
    if (!r.flashKB || r.flashKB > 512) return "read-failed";
    doing("Reading user data");
    if (!block(USER, 0, r.user)) return "read-failed";
    r.userOk = true;

    static uint32_t buf[256];
    for (uint32_t kb = 0; kb < r.flashKB; kb++) {
      if (!(kb & 7)) doing("Checking that the program memory is empty", kb * 100 / r.flashKB);
      if (!block(FLASH, kb * 1024, buf)) return "read-failed";
      for (int i = 0; i < 256; i++) if (buf[i] != 0xFFFFFFFFu) { if (!r.used++) r.firstUsed = kb * 1024 + i * 4; }
    }
    r.flashOk = true;
    log("flash: %lu words of %lu are not empty, first at %08lX", (unsigned long)r.used, (unsigned long)r.flashKB * 256, (unsigned long)r.firstUsed);
    if (r.used) return "not-blank";
    if (!isStopped()) return "not-stopped";

    doing("Asking the screen who it is");
    panelTest();
    return r.panel.err || !r.panel.supplyOff ? "panel-failed" : "done";
  }

  bool isStopped() { uint32_t v; return !swd.peek(DHCSR, v) && (v & S_HALTED); }

  bool block(const Region &g, uint32_t off, uint32_t *to) {
    Err e = GOOD;
    for (int t = 0; t < 4; t++) {
      if (!(e = swd.readMem(g, off, to, 256))) return true;
      log("%s at %lX: %s, ack %d", g.name, (unsigned long)off, errText(e), swd.lastAck);
      if (++r.recoveries > 20) return false;
      if (swd.connect() || swd.power() || !isStopped()) if (!stopCore()) return false;
    }
    return false;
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
  // Debug enable + stop at the reset vector. Tries both usual bus settings if the chip refuses.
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
      // The connection may or may not survive the release. No logging before the stop request: time matters here.
      Err e = armedInReset ? swd.poke(DHCSR, 0xA05F0003) : LINK;
      if (e && !(e = attach()) && !(e = arm())) e = swd.poke(DHCSR, 0xA05F0003);
      if (!step("released: stop", e)) return false;
    } else {
      Err e = attach();
      if (!e) e = arm();
      if (!e) e = swd.poke(DHCSR, 0xA05F0003);
      if (!step("connect, arm, stop", e)) {  // find out where it breaks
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

  // ---- panel: supply, reset, BUSY and read commands only. Every command byte goes through command().
  enum { SDA = 1, SCK = 2, CS = 4, DC = 8, RST = 16, OFF = 64 };  // PC0-PC4, PC6 (high = supply off)
  Err pe = GOOD;
  void put(const uint8_t *v, int n) { if (!pe) pe = swd.pins(v, n); }
  void put(uint8_t v) { put(&v, 1); }
  void sda(int mode) { if (!pe) pe = swd.change(PC_MODEL, 0xF, mode); }

  // reading: the last clock stays high, so that SDA is an input before the panel starts to drive it
  bool command(uint8_t c, bool reading = false) {
    bool medium = r.panel.otpMedium;
    if (!(c == 0x70 || c == 0x71 || c == 0xA2 || (medium && (c == 0x90 || c == 0x92)))) { if (!pe) pe = REFUSED; return false; }
    put(RST | DC);         // CS low
    put(RST);              // DC low
    byteOut(c, RST, reading);
    return true;
  }
  void byteOut(uint8_t b, uint8_t base, bool reading = false) {
    uint8_t v[25];
    int n = 0;
    for (int i = 7; i >= 0; i--) { uint8_t d = base | (b >> i & 1); v[n++] = d; v[n++] = d | SCK; v[n++] = d; }
    v[n++] = base;
    put(v, reading ? n - 2 : n);
  }
  // up: SDA pulled up or down by the label chip while the panel should drive it
  void bytesIn(uint8_t *to, int n, bool up) {
    uint8_t base = RST | DC | (up ? SDA : 0);
    sda(2);
    put(base | SCK);
    put(base);
    for (int i = 0; i < n && !pe; i++) {
      to[i] = 0;
      for (int k = 0; k < 8 && !pe; k++) {
        put(base | SCK);
        uint32_t d = 0;
        if (!pe) pe = swd.peek(PC_DIN, d);
        to[i] = to[i] << 1 | (d & 1);
        put(base);
      }
    }
    put(RST | CS | DC);     // the panel lets go of SDA first
    sda(4);
  }
  void ask(uint8_t c, uint8_t *to, int n, bool up) { if (command(c, true)) bytesIn(to, n, up); }
  uint8_t busy() {
    uint8_t v = 0;
    for (int up = 1; up >= 0; up--) {
      uint32_t d = 0;
      if (!pe) pe = swd.change(PA_DOUT, 0x180, up ? 0x180 : 0);
      h.ms(1);
      if (!pe) pe = swd.peek(PA_DIN, d);
      if (d & 0x80) v |= up ? 1 : 2;
      if (d & 0x100) v |= up ? 4 : 8;
    }
    return v;
  }

  void panelTest() {
    PanelResult &p = r.panel;
    p.ran = true;
    pe = swd.change(CLKEN0, 0, GPIO_CLK);
    if (!pe) pe = swd.change(PA_MODEL, 0xF0000000u, 0x20000000u);
    if (!pe) pe = swd.change(PA_MODEH, 0xF, 2);
    put(OFF);
    if (!pe) pe = swd.change(PC_MODEL, 0x0F0FFFFFu, 0x04044444u);
    h.ms(200);
    p.busy[0] = busy();                       // supply off
    put(0); h.ms(20);                         // supply on, all lines low
    p.busy[1] = busy();
    put(RST | CS | DC); h.ms(10);
    put(CS | DC); h.ms(20);                   // reset
    p.busy[2] = busy();
    put(RST | CS | DC); h.ms(10); p.busy[3] = busy();
    h.ms(90); p.busy[4] = busy();
    h.ms(400); p.busy[5] = busy();
    for (int i = 0; i < 4; i++) ask(0x70, p.id[i], 3, i % 2 == 0);
    for (int i = 0; i < 2; i++) ask(0x71, &p.flag[i], 1, i == 0);
    // Driven by the panel = the same whichever way the line is pulled
    p.answered = !pe && !memcmp(p.id[0], p.id[1], 3) && !memcmp(p.id[0], p.id[2], 3) && !memcmp(p.id[0], p.id[3], 3);
    p.otpMedium = p.answered && p.id[0][0] == 0x0D && p.id[0][1] == 0x04;
    if (p.answered) {
      p.otpLen = p.otpMedium ? 113 : 49;      // first byte is a dummy
      for (int i = 0; i < 2; i++) {
        tick();
        if (p.otpMedium) {
          command(0x90); put(RST | CS | DC);
          command(0xA2);
          for (uint8_t b : {0x00, 0x15, 0x00, 0x00, 0xE0}) byteOut(b, RST | DC);
          put(RST | CS | DC); h.ms(20);
          ask(0x92, p.otp[i], p.otpLen, i == 0);
        } else ask(0xA2, p.otp[i], p.otpLen, i == 0);
      }
    }
    p.busy[6] = busy();
    p.err = pe;
    log("panel test: %s, ack %d", errText(pe), swd.lastAck);
    // Supply off, whatever happened above.
    for (int t = 0; t < 5 && !p.supplyOff; t++) {
      pe = GOOD;
      if (t && (swd.connect() || swd.power())) { h.ms(20); continue; }
      sda(4);
      put(0); h.ms(200);
      put(OFF); h.ms(120);
      uint32_t d = 0, m = 0;
      p.supplyOff = !pe && !swd.peek(PC_DIN, d) && (d & OFF) && !swd.peek(PC_MODEL, m) && (m >> 24 & 15) == 4;
    }
    log("panel supply %s", p.supplyOff ? "off" : "NOT confirmed off");
    for (int i = 0; i < 4; i++) log("panel id, SDA pulled %s: %02X %02X %02X", i % 2 ? "down" : "up", p.id[i][0], p.id[i][1], p.id[i][2]);
    log("panel flags: %02X / %02X, answered: %s", p.flag[0], p.flag[1], p.answered ? "yes" : "no");
    static const char *B[] = {"supply off", "supply on", "in reset", "10 ms", "100 ms", "500 ms", "after reads"};
    for (int i = 0; i < 7; i++) log("BUSY %-11s PA7 up/down %d/%d, PA8 %d/%d", B[i], p.busy[i] & 1, p.busy[i] >> 1 & 1, p.busy[i] >> 2 & 1, p.busy[i] >> 3 & 1);
    for (int i = 0; i < 2 && p.otpLen; i++)
      for (int o = 0; o < p.otpLen; o += 16) {
        char b[60]; int n = 0;
        for (int k = o; k < o + 16 && k < p.otpLen; k++) n += snprintf(b + n, sizeof b - n, "%02X ", p.otp[i][k]);
        log("OTP %s %3d: %s", i ? "down" : "up  ", o, b);
      }
  }
};
