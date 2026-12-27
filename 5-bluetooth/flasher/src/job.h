// SPDX-License-Identifier: GPL-3.0-or-later
// The jobs of the writer. Stopping the core is done the way that worked in steps 3 and 4 (stop.inc, the same as in 4-first-picture/src/job.h).
//   WRITE  compares all 256 KB with the image, erases and writes only what differs, reads each page back; then resets the chip, stops it again (now through
//          the new boot loader's 2 s door) and compares everything once more. Leaves the core stopped: nothing of ours has run except the door.
//          Safe to repeat at any time. The boot loader page is erased FIRST and written LAST, its start address (word 1) as the very last word, so a chip
//          left half written looks blank.
//   VERIFY compares only. ENTER looks at the running label (without a reset), then proves that the wires get in, then restarts it. START restarts it.
// The log never contains flash contents: the image holds the key.
#pragma once
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "swd.h"

enum JobKind { WRITE = 0, VERIFY, ENTER, START };

struct JobResult {
  // none running / written same differs started
  // no-contact not-stopped locked wrong-chip secure-boot watchdog flash-locked write-failed
  const char *stage = "none", *doing = "";
  int percent = 0, attempts = 0, rounds = 0, erased = 0, written = 0, wrong = 0;
  bool awakeSeen = false;                 // ENTER: the chip answered without a reset
  uint32_t secureBoot = 0;
};

template <class Hal>
class Job {
 public:
  typedef void (*Log)(const char *);
  typedef void (*Tick)();
  Job(Hal &h, int clk, int dio, JobResult &r, Log out, Tick tick, const uint32_t *image, int pages = 32, uint32_t diag = 0, int diagWords = 0)
      : h(h), swd(h, clk, dio), r(r), out(out), tick(tick), image(image), pages(pages), diag(diag), diagWords(diagWords) {}
  void run(JobKind k) {
    r.stage = "running";
    const char *s = steps(k);
    swd.release();
    h.resetRelease();
    r.doing = "";
    r.stage = s;
    log("result: %s", s);
  }

 private:
  Hal &h;
  Swd<Hal> swd;
  JobResult &r;
  Log out;
  Tick tick;
  const uint32_t *image;
  int pages;
  uint32_t diag;
  int diagWords;
  uint32_t good = 0;       // pages known to be right
  bool quiet = false;
  enum How { ATTACH, UNDER, PULSE };
  struct Try { How how; int wait, half; };
  enum Page { SAME, BLANK, OTHER, UNREAD };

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
  static bool again(const char *s) { return !strcmp(s, "no-contact") || !strcmp(s, "not-stopped") || !strcmp(s, "flash-locked") || !strcmp(s, "lost"); }

  const char *steps(JobKind k) {
    static const int ROUNDS = 6;
    const char *s = "no-contact";
    if (k == ENTER) look();
    for (r.rounds = 1; r.rounds <= ROUNDS; r.rounds++) {
      quiet = r.rounds > 2 && r.rounds < ROUNDS;
      s = prepare();
      if (!s) s = k == WRITE ? write() : k == VERIFY ? verify() : restart();
      quiet = false;
      log("round %d of %d: %s", r.rounds, ROUNDS, s);
      if (!again(s)) return s;
      h.ms(500);
    }
    r.rounds = ROUNDS;
    return strcmp(s, "lost") ? s : "no-contact";
  }

  // nullptr = core stopped straight after a reset, right chip, allowed to write
  const char *prepare() {
    const char *s = stopLikeVersion5();
    if (s) return s;
    uint32_t info[4], v = 0, en = 0, cfg = 0, locks = 0;
    if (swd.readMem(INFO, 0, info, 4)) return "lost";
    log("part %08lX, memory %08lX", (unsigned long)info[1], (unsigned long)info[3]);
    if (info[1] != 0x00160849 || (info[3] >> 16 & 0x7FF) != 32 || (info[3] & 0xFFFF) != 256) return "wrong-chip";
    // Only the status question right after this session's reset counts, see stopLikeVersion5
    if (secureBoot != 0 && secureBoot != 0xFFFFFFFF) return "secure-boot";
    if (swd.poke(CLKEN0_SET, WDOG_CLK) || swd.peek(WDOG_EN, en) || swd.peek(WDOG_CFG, cfg)) return "lost";
    if (swd.poke(CLKEN1_SET, MSC_CLK) || swd.peek(MSC_PAGELOCK0, locks) || swd.peek(MSC_STATUS, v)) return "lost";
    log("watchdog %lu, setting %08lX; page locks %08lX, flash status %08lX", (unsigned long)en, (unsigned long)cfg, (unsigned long)locks, (unsigned long)v);
    if ((en & 1) && (cfg & 0x10)) return "watchdog";         // would go on counting while the core is stopped
    if (locks) return "flash-locked";                        // stopped too late, after the boot loader's door: next round
    return nullptr;
  }

  // The label as it is, asleep or not: does it answer without a reset? Then its own radio counters are worth a look. Nothing is stopped or changed.
  void look() {
    doing("Looking at the label without a reset");
    uint32_t v;
    for (int t = 0; t < 4 && !r.awakeSeen; t++) { h.setHalf(t < 2 ? 5 : 20); r.awakeSeen = !attach() && !swd.peek(DHCSR, v); if (!r.awakeSeen) h.ms(50); }
    log("without a reset: %s", r.awakeSeen ? "answers" : "silent (that is allowed)");
    if (!r.awakeSeen) return;
    log("core state %08lX", (unsigned long)v);
    uint32_t w[8];
    for (int i = 0; i < diagWords; i += 8) {
      int k = diagWords - i < 8 ? diagWords - i : 8;
      if ((diag + i * 4) >> 10 != (diag + (i + k) * 4 - 4) >> 10) { memset(w, 0, sizeof w); bool bad = false; for (int j = 0; j < k; j++) bad = bad || swd.readMem(RAM, diag + (i + j) * 4 - RAM.base, w + j, 1); if (bad) return; }
      else if (swd.readMem(RAM, diag + i * 4 - RAM.base, w, k)) return;
      char b[100]; int n = 0;
      for (int j = 0; j < k; j++) n += snprintf(b + n, sizeof b - n, " %08lX", (unsigned long)w[j]);
      log("radio counters %3d:%s", i, b);
    }
  }

  Page look(int p) {
    static uint32_t b[256];
    bool same = true, blank = true;
    for (uint32_t o = 0; o < PAGE_BYTES; o += 1024) {
      Err e = GOOD;
      for (int t = 0; t < 3; t++) { if (!(e = swd.readMem(FLASH, p * PAGE_BYTES + o, b, 256))) break; if (attach()) h.ms(20); }
      if (e) { log("page %d: %s", p, errText(e)); return UNREAD; }
      if (memcmp(b, at(p) + o / 4, 1024)) same = false;
      for (uint32_t x : b) if (x != 0xFFFFFFFF) blank = false;
      if (!same && !blank) break;
    }
    return same ? SAME : blank ? BLANK : OTHER;
  }
  const uint32_t *at(int p) const { return image + p * (PAGE_BYTES / 4); }
  uint32_t all() const { return pages == 32 ? 0xFFFFFFFFu : (1u << pages) - 1; }
  bool stillStopped() { uint32_t v; return !swd.peek(DHCSR, v) && (v & S_HALTED) && !(v & S_RESET); }

  const char *compare(const char *what) {
    good = 0;
    for (int p = 0; p < pages; p++) {
      doing(what, p * 100 / pages);
      Page s = look(p);
      if (s == UNREAD) return "lost";
      if (s == SAME) good |= 1u << p; else log("page %d differs", p);
    }
    return stillStopped() ? nullptr : "lost";
  }
  const char *verify() {
    const char *s = compare("Comparing the program memory");
    if (s) return s;
    r.wrong = 0;
    for (int p = 0; p < pages; p++) r.wrong += !(good >> p & 1);
    return r.wrong ? "differs" : "same";
  }

  const char *write() {
    const char *s = compare("Reading what is there");
    if (s) return s;
    if (good != all()) {
      if (swd.poke(MSC_LOCK, MSC_UNLOCK) || swd.poke(MSC_WRITECTRL, 1)) return "lost";
      s = writePages();
      bool closed = stillStopped() && !swd.poke(MSC_WRITECTRL, 0) && !swd.poke(MSC_LOCK, 0);
      if (s) return s;
      if (!closed) return "lost";
    } else log("everything is there already, nothing written");
    // A new start for the chip, and in again through the door of the boot loader that was just written.
    log("all pages written and read back; now a reset, in again, and everything compared once more");
    if ((s = prepare())) return again(s) ? "lost" : s;
    if ((s = compare("Checking everything after a reset"))) return s;
    return good == all() ? "written" : "lost";
  }
  const char *writePages() {
    const char *s;
    good &= ~1u;                                             // from here on the boot loader is taken as missing
    Page first = look(0);
    if (first == UNREAD) return "lost";
    if (first != BLANK && (s = erase(0))) return s;
    int todo = 0, done = 0;
    for (int p = 0; p < pages; p++) todo += !(good >> p & 1);
    for (int i = 1; i <= pages; i++) {
      int p = i % pages;                                     // 1, 2, ... and page 0 at the end
      if (good >> p & 1) continue;
      doing("Writing the program", done++ * 100 / todo);
      if (p == 0) for (int q = 1; q < pages; q++) if (!(good >> q & 1)) return "write-failed";
      if ((s = writePage(p))) return s;
      good |= 1u << p;
    }
    return nullptr;
  }
  const char *writePage(int p) {
    for (int t = 0; t < 3; t++) {
      Page now = look(p);
      if (now == SAME) return nullptr;
      if (now == UNREAD || !stillStopped()) return "lost";
      const char *s;
      if (now == OTHER && (s = erase(p))) return s;
      Err e = GOOD;
      for (int c = 7; c >= 0 && !e; c--) {                   // backwards, so that the start address at 0 comes last
        const uint32_t *w = at(p) + c * 256;
        uint32_t a = p * PAGE_BYTES + c * 1024;
        e = swd.program(a + (c ? 0 : 16), w + (c ? 0 : 4), c ? 256 : 252);
        if (!e) e = settle();
        if (!e && !c) { if (p == 0) for (int k = 7; k >= 0 && !e; k--) e = partSame(0, k, k ? 0 : 4) ? GOOD : BAD_ANSWER;
          if (!e && !(e = swd.program(a + 8, w + 2, 2)) && !(e = swd.program(a, w, 2))) e = settle(); }
      }
      r.written++;
      if (!e && look(p) == SAME) { log("page %d written and read back", p); return nullptr; }
      log("page %d: %s, again", p, e ? errText(e) : "not the same");
      if (attach() || !stillStopped()) return "lost";
    }
    return "write-failed";
  }
  bool partSame(int p, int c, int from) {
    static uint32_t b[256];
    return !swd.readMem(FLASH, p * PAGE_BYTES + c * 1024, b, 256) && !memcmp(b + from, at(p) + c * 256 + from, (256 - from) * 4);
  }
  const char *erase(int p) {
    Err e;
    if (!stillStopped()) return "lost";
    if ((e = swd.poke(MSC_ADDRB, p * PAGE_BYTES)) || (e = swd.poke(MSC_WRITECMD, MSC_ERASEPAGE))) { log("erase page %d: %s", p, errText(e)); return "lost"; }
    r.erased++;
    h.ms(15);
    if ((e = settle())) { log("erase page %d: %s", p, errText(e)); return e == REFUSED ? "write-failed" : "lost"; }
    Page now = look(p);
    return now == UNREAD ? "lost" : now == BLANK || now == SAME ? nullptr : "write-failed";
  }
  Err settle() {
    uint32_t v = 0;
    for (int i = 0; i < 100; i++) {
      Err e = swd.peek(MSC_STATUS, v);
      if (e) return e;
      if (v & 0x10006) { log("flash status %08lX", (unsigned long)v); return REFUSED; }     // page locked, wrong address, registers locked
      if (!(v & 0x21)) return GOOD;
      h.ms(2);
    }
    return TIMEOUT;
  }

  // Takes the debugger away completely (otherwise the deep sleep is not real) and gives the chip a clean start.
  const char *restart() {
    doing("Starting the label");
    Page p = look(0);
    if (p == UNREAD) return "lost";
    if (p != SAME) return "differs";                         // not our boot loader: leave it stopped
    if (swd.poke(DEMCR, 0) || swd.poke(DHCSR, 0xA05F0000) || swd.debugOff()) return "lost";
    swd.release();
    pulse(0);
    log("debugger off, chip restarted");
    return "started";
  }

  uint32_t secureBoot = 1;                                   // not known yet counts as on
#include "stop.inc"
};
