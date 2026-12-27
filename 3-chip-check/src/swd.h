// SPDX-License-Identifier: GPL-3.0-or-later
// SWD access to a blank, unlocked EFR32 series 2 label chip. Hardware independent: the same file runs on the ESP32 and in test/.
//
// WHAT MAY BE WRITTEN is decided in allowed() and pokeOk(). Flash cannot be written: no flash controller register is on the list.
//   DP: clear errors / abort a stuck transfer, debug power on, select access port 0 or 1 (never 2 or 3, see below)
//   AP1 (Debug Challenge Interface): only the command "get status". No other Secure Engine command exists in this version.
//   AP0 (memory): stop the core (DHCSR), catch it at reset (DEMCR), the GPIO clock, and the label's panel and BUSY pins.
//
// ACCESS PORT 3 IS NEVER TOUCHED: after an unlock pyOCD gets endless WAIT answers from it on this chip family. Versions 3 and 4 read
// it on every round, and nothing got through after that; the suspected cause of "contact lost".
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
static const uint32_t DHCSR = 0xE000EDF0, DEMCR = 0xE000EDFC, CLKEN0 = 0x40008064;
static const uint32_t PA_MODEL = 0x4003C004, PA_MODEH = 0x4003C00C, PA_DOUT = 0x4003C010, PA_DIN = 0x4003C014;
static const uint32_t PC_MODEL = 0x4003C064, PC_DOUT = 0x4003C070, PC_DIN = 0x4003C074;
static const uint32_t GPIO_CLK = 1u << 26, S_HALTED = 1u << 17, S_LOCKUP = 1u << 19, S_RESET = 1u << 25;

struct Status {
  uint32_t boot = 0, seVersion = 0, lock = 0;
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
    s.boot = p[0]; s.seVersion = p[1]; s.lock = p[3];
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
    uint32_t old = 0;
    Err e;
    if (a != DHCSR && a != DEMCR && (e = peek(a, old))) return e;
    return write(a, old, v);
  }
  Err change(uint32_t a, uint32_t clear, uint32_t set) {
    uint32_t old;
    Err e = peek(a, old);
    return e ? e : write(a, old, (old & ~clear) | set);
  }
  // Several values after each other to the panel pins.
  Err pins(const uint8_t *v, int n) {
    Err e;
    if ((e = setCsw(cswBase | 0x02)) || (e = apWrite(0, 0x04, PC_DOUT))) return e;
    for (int i = 0; i < n; i++) {
      uint32_t x = v[i];
      if (!pokeOk(PC_DOUT, 0, x)) return REFUSED;
      armed = true; armedValue = x;
      e = xfer(true, false, 0x0C, x);
      armed = false;
      if (e) return e;
    }
    uint32_t x;
    if ((e = dpRead(0x0C, x))) return e;
    return sticky();
  }

 private:
  Hal &h;
  int clk, dio;
  uint32_t sel = 0xFFFFFFFF, csw0 = 0xFFFFFFFF, tar0 = 0, armedValue = 0;
  bool armed = false;

  static bool in(const Region &r, uint32_t a) { return a >= r.base && a - r.base < r.size; }
  static bool listed(uint32_t a) {
    for (uint32_t x : {DHCSR, DEMCR, CLKEN0, PA_MODEL, PA_MODEH, PA_DOUT, PA_DIN, PC_MODEL, PC_DOUT, PC_DIN}) if (a == x) return true;
    return false;
  }
  static bool pinMode(uint32_t m) { return m == 0 || m == 1 || m == 2 || m == 4; }
  static bool pokeOk(uint32_t a, uint32_t old, uint32_t v) {
    uint32_t d = old ^ v;
    switch (a) {
      case DHCSR: return v == 0xA05F0001 || v == 0xA05F0003;
      case DEMCR: return v == 1;
      case CLKEN0: return v == (old | GPIO_CLK);
      case PC_DOUT: return !(v & ~0x5Fu);              // PC0-PC4 and PC6
      case PC_MODEL: {                                  // the same pins; PC5 and PC7 unchanged
        if (d & 0xF0F00000u) return false;
        for (int p : {0, 1, 2, 3, 4, 6}) if (!pinMode(v >> 4 * p & 15)) return false;
        return true;
      }
      case PA_MODEL: return !(d & 0x0FFFFFFFu) && (v >> 28) <= 2;  // only PA7, only as an input. PA1/PA2 are the debug wires!
      case PA_MODEH: return !(d & ~0xFu) && (v & 15) <= 2;         // only PA8, only as an input
      case PA_DOUT: return !(d & ~0x180u);                         // pull direction of PA7 and PA8
    }
    return false;
  }
  bool allowed(bool ap, int reg, uint32_t v) const {
    if (!ap) {
      if (reg == 0) return v == 0x1E || v == 0x1F;
      if (reg == 4) return v == 0x50000000;
      if (reg == 8) return (v & ~0x010000F0u) == 0;
      return false;
    }
    if (sel & 0xF0) return false;
    int n = sel >> 24;
    if (n == 0) {
      if (reg == 0) return (v & ~0x01000000u) == 0x22000012 || (v & ~0x01000000u) == 0x22000002;
      if (reg == 4) return !(v & 3) && (in(FLASH, v) || in(USER, v) || in(INFO, v) || listed(v));
      if (reg == 0x0C) return armed && v == armedValue && listed(tar0) && (csw0 & 0x30) == 0;
    }
    if (n == 1) {
      if (reg == 0) return v == 0x22000002;
      if (reg == 4) return v == 0x1000 || v == 0x1004 || v == 0x1008;
      if (reg == 0x0C) return v == 8 || v == CMD_GET_STATUS;
    }
    return false;
  }

  Err write(uint32_t a, uint32_t old, uint32_t v) {
    if (!pokeOk(a, old, v)) return REFUSED;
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
