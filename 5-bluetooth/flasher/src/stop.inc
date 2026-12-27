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
    secureBoot = r.secureBoot = st.secureBoot;               // the only added lines in this part
    log("secure boot word %08lX", (unsigned long)st.secureBoot);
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
