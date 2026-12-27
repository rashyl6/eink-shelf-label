// SPDX-License-Identifier: GPL-3.0-or-later
// The one unlock job: reset, three equal fresh status reads, ONE device erase, reset, status again. Hardware independent.
// The factory program puts the chip to sleep seconds after a reset and a sleeping chip does not answer, so the job
// starts with a reset pulse. Resets and status reads may be repeated; the erase never.
#pragma once
#include "swd.h"

struct UnlockResult {
  const char *stage = "none";   // none, running, refused, no-stable-status, not-saved, not-sent, erase-error, still-locked, no-status-after, unlocked
  bool sent = false, haveAfter = false;
  int resets = 0, reads = 0, afterResets = 0;
  Err err = GOOD, afterErr = GOOD;
  uint32_t head = 0, waitedMs = 0;
  Status before, after;
};

// Hal also needs resetLow() / resetRelease() (open drain). burn() must store "used" for good and return true if stored.
template <class Hal, class Burn, class Log>
UnlockResult unlockOnce(Hal &h, int clk, int dio, Burn burn, Log log) {
  UnlockResult r;
  auto pulse = [&](int wait) { h.resetLow(); h.ms(100); h.resetRelease(); h.ms(wait); };
  static const int WAITS[] = {20, 50, 100, 200, 400, 800};
  bool finished = false;
  for (int round = 0; round < 6 && !finished; round++) {
    pulse(WAITS[round]); r.resets++;
    log("reset pulse before the reads", r.resets);
    int same = 0;
    for (int t = 0; t < 12 && !finished; t++) {
      SwdReader<Hal> swd(h, clk, dio);
      Status s;
      Err e = swd.open();
      if (!e) e = swd.getStatus(s);
      r.reads++; r.err = e;
      if (e) { same = 0; swd.close(); h.ms(20); continue; }
      log("status read, lock word", s.lock);
      if (!swd.isTarget(swd.dpidr, s)) { r.stage = "refused"; swd.close(); return r; }
      if (same && !s.same(r.before)) same = 0;
      r.before = s;
      if (++same < 3) { swd.close(); continue; }
      // third equal read: the erase goes out in this same connection
      if (!swd.arm(s)) { r.stage = "refused"; swd.close(); return r; }
      if (!burn()) { r.stage = "not-saved"; swd.close(); return r; }
      log("sending device erase, once", 1);
      r.err = swd.eraseUnlock(r.sent, r.head, r.waitedMs);
      log("answer word", r.head);
      log("result code", r.err);
      if (r.sent && r.err && r.err != SE_ERROR) h.ms(10000);  // no answer: let a possible erase finish before the reset
      swd.close();
      finished = true;
    }
  }
  if (!finished) { r.stage = "no-stable-status"; return r; }
  for (int round = 0; round < 4 && !r.haveAfter; round++) {
    pulse(200 + 300 * round); r.afterResets++;
    log("reset pulse after the erase", r.afterResets);
    for (int t = 0; t < 12 && !r.haveAfter; t++) {
      SwdReader<Hal> swd(h, clk, dio);
      Status a, b;
      Err e = swd.open();
      if (!e) e = swd.getStatus(a);
      if (!e) e = swd.getStatus(b);
      if (!e && !a.same(b)) e = BAD_ANSWER;
      r.afterErr = e;
      if (!e) { r.after = a; r.haveAfter = true; }
      swd.close();
      h.ms(20);
    }
  }
  if (r.haveAfter) log("lock word after", r.after.lock);
  if (r.haveAfter && !r.after.locked()) r.stage = "unlocked";
  else if (!r.sent) r.stage = "not-sent";
  else if (r.err == SE_ERROR) r.stage = "erase-error";
  else r.stage = r.haveAfter ? "still-locked" : "no-status-after";
  return r;
}
