// SPDX-License-Identifier: GPL-3.0-or-later
// SWD access for writing the label's own firmware into its flash. From 4-first-picture/src/swd.h; the wire part is unchanged.
//
// WHAT MAY BE WRITTEN is decided in allowed() and pokeOk():
//   DP and AP1 as in 4-first-picture: the only Secure Engine command is "get status". No lock, no unlock, no device erase, no secure boot command exists here.
//   Flash controller: erase ONE page or write ONE word, both only below 0x40000 (program memory). Mass erase, page locks, the user data page and
//   the "misc lock word" are not on the list, so the debug port cannot be closed from here.
//   Core control: stop, go on, forget a crash.  Access port 3 is never touched.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum Err { GOOD = 0, NO_CONTACT, NO_POWER, LINK, FAULT, TIMEOUT, NOT_SERIES2, SE_ERROR, BAD_ANSWER, REFUSED };
inline const char *errText(int e) {
  static const char *T[] = {"ok", "no contact", "debug port did not power up", "contact lost", "access refused by the chip",
                            "the chip did not answer in time", "not a Series 2 debug interface", "the Secure Engine returned an error",
                            "strange answer", "blocked by the allowed list"};
  return e >= 0 && e <= REFUSED ? T[e] : "?";
}

struct Region { const char *name; uint32_t base, size; };
static const Region FLASH = {"flash", 0x00000000, 0x80000};
static const Region USER = {"user", 0x0FE00000, 0x400};
static const Region INFO = {"info", 0x0FE08000, 0x400};

static const uint32_t CMD_GET_STATUS = 0xFE010000, DCI_IDR = 0x54770002;
static const Region RAM = {"ram", 0x20000000, 0x8000};
static const uint32_t DHCSR = 0xE000EDF0, DEMCR = 0xE000EDFC, DCRSR = 0xE000EDF4, DCRDR = 0xE000EDF8, AIRCR = 0xE000ED0C, VTOR = 0xE000ED08, SHCSR = 0xE000ED24;
static const uint32_t CLKEN0_SET = 0x40009064, CLKEN0_CLR = 0x4000A064, WDOG_CLK = 1u << 13, WDOG_EN = 0x4A018004, WDOG_CFG = 0x4A018008;
static const uint32_t CLKEN1_SET = 0x40009068, MSC_CLK = 1u << 17;
static const uint32_t MSC_WRITECTRL = 0x4003000C, MSC_WRITECMD = 0x40030010, MSC_ADDRB = 0x40030014, MSC_WDATA = 0x40030018, MSC_STATUS = 0x4003001C,
                      MSC_LOCK = 0x4003003C, MSC_PAGELOCK0 = 0x40030120;
static const uint32_t MSC_ERASEPAGE = 2, MSC_WRITEEND = 4, MSC_UNLOCK = 0x1B71, FLASH_END = 0x40000, PAGE_BYTES = 0x2000;
static const uint32_t S_REGRDY = 1u << 16, S_HALTED = 1u << 17, S_LOCKUP = 1u << 19, S_RESET = 1u << 25;

struct Status {
  uint32_t boot = 0, seVersion = 0, lock = 0, secureBoot = 0;
  bool locked() const { return lock & 0x21; }
};

template <class Hal>
class Swd {
 public:
  uint32_t dpidr = 0, seCode = 0, cswBase = 0x22000000;
  int lastAck = 0;
  Swd(Hal &h, int clk, int dio) : h(h), clk(clk), dio(dio) {}
  ~Swd() { release(); }
  void release() { h.release(clk); h.release(dio); }  // debug power stays on: the core stays stopped and the pins keep their state

  // Line reset and ID, twice the same.
  Err connect() {
    sel = csw0 = 0xFFFFFFFF;
    for (int mode = 0; mode < 2; mode++) {
      h.drive(dio, true); h.drive(clk, true); h.half();
      if (mode == 0) { lineReset(); bits(0xE79E, 16); }
      else {
        bits(0xFFFF, 16);
        bits(0x6209F392u, 32); bits(0x86852D95u, 32); bits(0xE3DDAFE9u, 32); bits(0x19BC0EA2u, 32);
        bits(0, 4); bits(0x1A, 8);
      }
      lineReset(); bits(0, 8);
      uint32_t a, b;
      if (dpRead(0, a) == GOOD && dpRead(0, b) == GOOD && a == b && a && a != 0xFFFFFFFFu) { dpidr = a; return GOOD; }
    }
    return NO_CONTACT;
  }
  // Abort whatever is stuck, clear errors, debug power on.
  Err power() {
    Err e;
    uint32_t v;
    if ((e = dpWrite(0, 0x1F)) || (e = select(0, 0)) || (e = dpWrite(4, 0x50000000))) return e;
    for (int i = 0; i < 50; i++) {
      if ((e = dpRead(4, v))) return e;
      if ((v >> 28) == 0xF) return GOOD;
      h.ms(1);
    }
    return NO_POWER;
  }
  Err ctrlStat(uint32_t &v) { return dpRead(4, v); }
  Err apId(int ap, uint32_t &v) { return apRead(ap, 0xFC, v); }
  Err readCsw(uint32_t &v) { return apRead(0, 0x00, v); }

  Err getStatus(Status &s) {
    uint32_t v;
    seCode = 0;
    Err e = apId(1, v);
    if (e) return e;
    if (v != DCI_IDR) return NOT_SERIES2;
    if ((e = apWrite(1, 0x00, 0x22000002))) return e;
    for (int i = 0; i < 16; i++) {
      if ((e = dciReg(0x1008, v))) return e;
      if (!(v & 0x100)) break;
      if ((e = dciReg(0x1004, v))) return e;
    }
    const uint32_t cmd[2] = {8, CMD_GET_STATUS};
    for (uint32_t w : cmd) {
      if ((e = dciWait(false))) return e;
      if ((e = apWrite(1, 0x04, 0x1000)) || (e = apWrite(1, 0x0C, w))) return e;
    }
    if ((e = dciWord(v))) return e;
    int n = (int)(v & 0xFFFF) / 4 - 1;
    seCode = v >> 16;
    if (n < 0 || n > 15) return BAD_ANSWER;
    uint32_t w[15] = {};
    for (int i = 0; i < n; i++) if ((e = dciWord(w[i]))) return e;
    if (seCode) return SE_ERROR;
    if (n != 5 && n != 9) return BAD_ANSWER;
    const uint32_t *p = w + n - 5;
    s.boot = p[0]; s.seVersion = p[1]; s.lock = p[3]; s.secureBoot = p[4];
    return GOOD;
  }

  // Up to 1 KB from one region, not across a 1 KB border.
  Err readMem(const Region &r, uint32_t off, uint32_t *out, int words) {
    if ((off & 3) || words < 1 || (off & 0x3FF) + words * 4 > 0x400 || off + words * 4 > r.size) return REFUSED;
    Err e;
    uint32_t v;
    if ((e = setCsw(cswBase | 0x12)) || (e = apWrite(0, 0x04, r.base + off)) || (e = xfer(true, true, 0x0C, v))) return e;
    for (int i = 0; i < words - 1; i++) if ((e = xfer(true, true, 0x0C, out[i]))) return e;
    if ((e = dpRead(0x0C, out[words - 1]))) return e;
    return sticky();
  }
  // One register from the list.
  Err peek(uint32_t a, uint32_t &v) {
    Err e;
    if ((e = setCsw(cswBase | 0x02)) || (e = apWrite(0, 0x04, a)) || (e = apRead(0, 0x0C, v))) return e;
    return sticky();
  }
  Err poke(uint32_t a, uint32_t v) {
    return write(a, v);
  }
  // Words into erased flash, one at a time like the label's own iflash.c: address, word, end. The wire is much slower than the flash (0.6 ms per
  // transfer, a word takes under 0.1 ms), so nothing has to be waited for in between; the caller checks the status and reads everything back.
  Err program(uint32_t a, const uint32_t *v, int words) {
    if ((a & 3) || words < 1 || a >= FLASH_END || a + words * 4 > FLASH_END) return REFUSED;
    Err e;
    if ((e = setCsw(cswBase | 0x02))) return e;
    for (int i = 0; i < words; i++) {
      if (v[i] == 0xFFFFFFFF) continue;
      const uint32_t step[3][2] = {{MSC_ADDRB, a + i * 4}, {MSC_WDATA, v[i]}, {MSC_WRITECMD, MSC_WRITEEND}};
      for (auto &s : step) {
        uint32_t reg = s[0], x = s[1];
        if ((e = xfer(true, false, 0x04, reg))) return e;
        armed = true; armedValue = x;
        e = xfer(true, false, 0x0C, x);
        armed = false;
        if (e) return e;
      }
    }
    uint32_t x;
    if ((e = dpRead(0x0C, x))) return e;
    return sticky();
  }
  Err coreReg(int n, bool put, uint32_t &v) {
    Err e;
    uint32_t s;
    if (put && (e = poke(DCRDR, v))) return e;
    if ((e = poke(DCRSR, (put ? 0x10000u : 0) | n))) return e;
    for (int i = 0; i < 20; i++) {
      if ((e = peek(DHCSR, s))) return e;
      if (s & S_REGRDY) return put ? GOOD : peek(DCRDR, v);
      h.ms(1);
    }
    return TIMEOUT;
  }
  Err debugOff() { sel = 0xFFFFFFFF; Err e = select(0, 0); return e ? e : dpWrite(4, 0); }

 private:
  Hal &h;
  int clk, dio;
  uint32_t sel = 0xFFFFFFFF, csw0 = 0xFFFFFFFF, tar0 = 0, armedValue = 0;
  bool armed = false;

  static bool in(const Region &r, uint32_t a) { return a >= r.base && a - r.base < r.size; }
  static bool listed(uint32_t a) {
    for (uint32_t x : {DHCSR, DEMCR, DCRSR, DCRDR, AIRCR, VTOR, SHCSR, CLKEN0_SET, CLKEN1_SET, WDOG_EN, WDOG_CFG, MSC_WRITECTRL, MSC_WRITECMD, MSC_ADDRB, MSC_WDATA, MSC_STATUS, MSC_LOCK, MSC_PAGELOCK0}) if (a == x) return true;
    return false;
  }
  bool pokeOk(uint32_t a, uint32_t v) const {
    switch (a) {
      case DHCSR: return v == 0xA05F0001 || v == 0xA05F0003 || v == 0xA05F0000;
      case DEMCR: return v == 1 || v == 0;
      case AIRCR: return v == 0x05FA0002;                       // forget the crash state (core stopped); not a reset
      case SHCSR: return v == 0;
      case CLKEN0_SET: return v == WDOG_CLK;
      case CLKEN1_SET: return v == MSC_CLK;
      case MSC_LOCK: return v == MSC_UNLOCK || v == 0;
      case MSC_WRITECTRL: return v == 1 || v == 0;
      case MSC_ADDRB: return v < FLASH_END && !(v & 3);
      case MSC_WRITECMD: return v == MSC_ERASEPAGE || v == MSC_WRITEEND;
      case MSC_WDATA: return true;                              // goes where ADDRB points
      case DCRDR: return true;                                  // only a holding register
      case DCRSR: { uint32_t n = v & 0xFFFF; return !(v & ~0x1007Fu) && (n <= 17 || n == 20); }
    }
    return false;
  }
  bool allowed(bool ap, int reg, uint32_t v) const {
    if (!ap) {
      if (reg == 0) return v == 0x1E || v == 0x1F;
      if (reg == 4) return v == 0x50000000 || v == 0;
      if (reg == 8) return (v & ~0x010000F0u) == 0;
      return false;
    }
    if (sel & 0xF0) return false;
    int n = sel >> 24;
    if (n == 0) {
      if (reg == 0) return (v & ~0x01000000u) == 0x22000012 || (v & ~0x01000000u) == 0x22000002;
      if (reg == 4) return !(v & 3) && (in(FLASH, v) || in(USER, v) || in(INFO, v) || in(RAM, v) || listed(v));
      if (reg == 0x0C) return armed && v == armedValue && listed(tar0) && pokeOk(tar0, v) && (csw0 & 0x30) == 0;
    }
    if (n == 1) {
      if (reg == 0) return v == 0x22000002;
      if (reg == 4) return v == 0x1000 || v == 0x1004 || v == 0x1008;
      if (reg == 0x0C) return v == 8 || v == CMD_GET_STATUS;
    }
    return false;
  }

  Err write(uint32_t a, uint32_t v) {
    if (!pokeOk(a, v)) return REFUSED;
    Err e;
    if ((e = setCsw(cswBase | 0x02)) || (e = apWrite(0, 0x04, a))) return e;
    armed = true; armedValue = v;
    e = apWrite(0, 0x0C, v);
    armed = false;
    return e ? e : sticky();
  }
  Err setCsw(uint32_t v) {
    if (csw0 == v) return GOOD;
    Err e = apWrite(0, 0x00, v);
    csw0 = e ? 0xFFFFFFFF : v;
    return e;
  }
  Err sticky() {
    uint32_t v;
    Err e = dpRead(4, v);
    if (e) return e;
    if ((v >> 28) != 0xF) return NO_POWER;   // debug power is gone: the chip was reset
    if (v & 0xB2) { dpWrite(0, 0x1E); return FAULT; }
    return GOOD;
  }

  void bitOut(bool b) { h.drive(dio, b); h.drive(clk, false); h.half(); h.drive(clk, true); h.half(); }
  bool bitIn() { h.drive(clk, false); h.half(); bool b = h.read(dio); h.drive(clk, true); h.half(); return b; }
  void bits(uint32_t v, int n) { for (int i = 0; i < n; i++) bitOut((v >> i) & 1); }
  void lineReset() { for (int i = 0; i < 56; i++) bitOut(true); }

  Err xfer(bool ap, bool rd, int reg, uint32_t &v) {
    if (!rd && !allowed(ap, reg, v)) return REFUSED;
    int a = (reg >> 2) & 3;
    bool par = (ap ^ rd ^ (a & 1) ^ (a >> 1)) & 1;
    uint8_t req = 0x81 | ap << 1 | rd << 2 | a << 3 | par << 5;
    for (int attempt = 0; attempt < 60; attempt++) {
      bits(req, 8);
      h.pullup(dio);
      bitIn();
      uint8_t ack = 0;
      for (int i = 0; i < 3; i++) ack |= (uint8_t)bitIn() << i;
      lastAck = ack;
      if (ack == 1 && rd) {
        uint32_t d = 0; bool p = false;
        for (int i = 0; i < 32; i++) { bool b = bitIn(); d |= (uint32_t)b << i; p ^= b; }
        bool good = bitIn() == p;
        bitIn();
        bits(0, 8);
        if (!good) return LINK;
        v = d;
        return GOOD;
      }
      bitIn();
      if (ack == 1) {
        bool p = false;
        for (int i = 0; i < 32; i++) { bool b = (v >> i) & 1; bitOut(b); p ^= b; }
        bitOut(p);
        bits(0, 8);
        if (ap && reg == 4 && (sel >> 24) == 0) tar0 = v;
        return GOOD;
      }
      if (ack == 2) { bits(0, 8); if (attempt > 20) h.ms(1); continue; }
      if (ack == 4) { bits(0, 8); if (ap || reg) { dpWrite(0, 0x1E); lastAck = 4; } return FAULT; }
      return LINK;
    }
    if (ap || reg) { dpWrite(0, 0x1F); lastAck = 2; }  // still WAIT: abort the stuck transfer
    return TIMEOUT;
  }
  Err dpRead(int reg, uint32_t &v) { return xfer(false, true, reg, v); }
  Err dpWrite(int reg, uint32_t v) { return xfer(false, false, reg, v); }
  Err select(int ap, int reg) {
    if (ap != 0 && ap != 1) return REFUSED;
    uint32_t s = (uint32_t)ap << 24 | (reg & 0xF0);
    if (s == sel) return GOOD;
    Err e = dpWrite(8, s);
    sel = e ? 0xFFFFFFFF : s;
    return e;
  }
  Err apRead(int ap, int reg, uint32_t &v) {
    Err e = select(ap, reg);
    if (e || (e = xfer(true, true, reg & 0xC, v))) return e;
    return dpRead(0x0C, v);
  }
  Err apWrite(int ap, int reg, uint32_t v) {
    Err e = select(ap, reg);
    if (e || (e = xfer(true, false, reg & 0xC, v))) return e;
    uint32_t x;
    return dpRead(0x0C, x);
  }
  Err dciReg(uint32_t r, uint32_t &v) { Err e = apWrite(1, 0x04, r); return e ? e : apRead(1, 0x0C, v); }
  Err dciWait(bool answer) {
    for (int i = 0; i < 400; i++) {
      uint32_t s;
      Err e = dciReg(0x1008, s);
      if (e) return e;
      if (!answer && (s & 0x100)) return BAD_ANSWER;
      if (answer ? (s & 0x100) != 0 : !(s & 1)) return GOOD;
      h.ms(1);
    }
    return TIMEOUT;
  }
  Err dciWord(uint32_t &v) { Err e = dciWait(true); return e ? e : dciReg(0x1004, v); }
};
