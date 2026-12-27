// SPDX-License-Identifier: GPL-3.0-or-later
// Read-only SWD access to an EFR32 series 2 chip. Hardware independent: the same file runs on the ESP32 and in test/.
//
// Version 4: read-only, plus ONE exception: "device erase", which can be sent only from the eraseUnlock function, once per object,
// and only after arm() has seen the exact label chip, locked, with device erase allowed. See unlock.h. Every write to the chip's debug port passes allowed(), a fixed list:
//   DP: clear error flags, debug power on/off, select access port 0-3
//   AP0 (memory): access size and read address, and only inside flash, user data or device info. Never data.
//   AP1 (Debug Challenge Interface): its three register addresses, and the two words of ONE command, "get status".
// No memory write, no stopping of the processor and no other Secure Engine command exist in this version.
//
// Protocol: ARM ADIv5.2; Silicon Labs "EFR32 DCI and SWD programming" (AN1303), written anew from the documentation.
// Hal: drive(pin, level), release(pin), pullup(pin), read(pin), half() = half a clock, ms(n) = wait n milliseconds.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum Err { GOOD = 0, NO_CONTACT, NO_POWER, LINK, FAULT, TIMEOUT, NOT_SERIES2, SE_ERROR, BAD_ANSWER, REFUSED };
inline const char *errText(int e) {
  static const char *T[] = {"ok", "no contact", "debug port did not power up", "contact lost", "access refused by the chip",
                            "the chip did not answer in time", "not a Series 2 debug interface", "the Secure Engine returned an error",
                            "strange answer", "blocked by the read-only list"};
  return e >= 0 && e <= REFUSED ? T[e] : "?";
}

struct Region { const char *name; uint32_t base, size; };
static const Region FLASH = {"flash", 0x00000000, 0x80000};  // largest FG22; the real size comes from the chip
static const Region USER = {"user", 0x0FE00000, 0x400};
static const Region INFO = {"info", 0x0FE08000, 0x400};

static const uint32_t CMD_GET_STATUS = 0xFE010000;
static const uint32_t CMD_DEVICE_ERASE = 0x430F0000;  // erases main flash, removes the debug lock; user data survives
static const uint32_t DCI_IDR = 0x54770002;
static const uint32_t LABEL_DPIDR = 0x6BA02477, LABEL_SE = 0x0101020E;  // EFR32xG22, SE firmware 1.2.14

struct Status {
  uint32_t boot = 0, seVersion = 0, mcuVersion = 0, lock = 0, secureBoot = 0;
  int words = 0;
  bool locked() const { return lock & 0x21; }          // bit 0 configured, bit 5 in force
  bool eraseAllowed() const { return lock & 0x02; }
  bool keyUnlock() const { return lock & 0x04; }
  bool same(const Status &o) const { return boot == o.boot && seVersion == o.seVersion && lock == o.lock && secureBoot == o.secureBoot; }
};

template <class Hal>
class SwdReader {
 public:
  uint32_t dpidr = 0, seCode = 0;
  SwdReader(Hal &h, int clk, int dio) : h(h), clk(clk), dio(dio) {}
  ~SwdReader() { close(); }

  // Wake the port, read its ID twice, power up the debug side.
  Err open() {
    if (!contact()) { release(); return NO_CONTACT; }
    if (dpWrite(0, 0x1E) || dpWrite(8, 0) || dpWrite(4, 0x50000000)) { close(); return LINK; }
    for (int i = 0; i < 50; i++) {
      uint32_t v;
      if (dpRead(4, v)) { close(); return LINK; }
      if ((v >> 28) == 0xF) return GOOD;
      h.ms(1);
    }
    close();
    return NO_POWER;
  }

  bool contact() {
    for (int mode = 0; mode < 2; mode++) {
      h.drive(dio, true); h.drive(clk, true); h.half();
      if (mode == 0) { lineReset(); bits(0xE79E, 16); }
      else {  // dormant: selection alert, then the activation code for SW-DP
        bits(0xFFFF, 16);
        bits(0x6209F392u, 32); bits(0x86852D95u, 32); bits(0xE3DDAFE9u, 32); bits(0x19BC0EA2u, 32);
        bits(0, 4); bits(0x1A, 8);
      }
      lineReset(); bits(0, 8);
      uint32_t a, b;
      if (dpRead(0, a) == GOOD && dpRead(0, b) == GOOD && a == b && a && a != 0xFFFFFFFFu) { dpidr = a; live = true; return true; }
    }
    return false;
  }

  // Debug power off again (it would drain the label's battery), then let go of both wires.
  void close() {
    if (live) { dpWrite(0, 0x1E); dpWrite(4, 0); }
    release();
  }

  Err apId(int ap, uint32_t &v) { return apRead(ap, 0xFC, v); }

  Err getStatus(Status &s) {
    uint32_t v;
    seCode = 0;
    Err e = apId(1, v);
    if (e) return e;
    if (v != DCI_IDR) return NOT_SERIES2;
    if ((e = apWrite(1, 0x00, 0x22000002))) return e;
    for (int i = 0; i < 16; i++) {  // throw away what an interrupted earlier try left behind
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
    if (n != 5 && n != 9) return BAD_ANSWER;   // 20 bytes (xG22), or 36 with a 16 byte preamble
    const uint32_t *p = w + n - 5;
    s.boot = p[0]; s.seVersion = p[1]; s.mcuVersion = p[2]; s.lock = p[3]; s.secureBoot = p[4]; s.words = n;
    return GOOD;
  }

  // Up to 1 KB from one region; the range may not cross a 1 KB border (the address counter wraps there).
  Err readMem(const Region &r, uint32_t off, uint32_t *out, int words) {
    if ((off & 3) || words < 1 || (off & 0x3FF) + words * 4 > 0x400 || off + words * 4 > r.size) return REFUSED;
    Err e;
    if ((e = apWrite(0, 0x00, 0x22000012)) || (e = apWrite(0, 0x04, r.base + off))) return e;
    uint32_t v;
    if ((e = xfer(true, true, 0x0C, v))) return e;            // starts the first read
    for (int i = 0; i < words - 1; i++) if ((e = xfer(true, true, 0x0C, out[i]))) return e;
    if ((e = dpRead(0x0C, out[words - 1]))) return e;
    if ((e = dpRead(4, v))) return e;
    if (v & 0xB2) { dpWrite(0, 0x1E); return FAULT; }
    return GOOD;
  }

  static bool isTarget(uint32_t id, const Status &s) {
    return id == LABEL_DPIDR && s.seVersion == LABEL_SE && (s.lock & 0x21) == 0x21 && s.eraseAllowed();
  }
  bool arm(const Status &s) { return armed = live && !used && isTarget(dpidr, s); }

  // sent = the command word may have reached the chip. Never called twice for the same chip (see unlock.h).
  Err eraseUnlock(bool &sent, uint32_t &head, uint32_t &waitedMs) {
    sent = false; head = 0; waitedMs = 0;
    if (!armed || used) return REFUSED;
    used = true;
    Err e = dciWait(false);
    if (!e) e = apWrite(1, 0x04, 0x1000);
    if (!e) e = apWrite(1, 0x0C, 8);
    if (!e) e = dciWait(false);
    if (!e) e = apWrite(1, 0x04, 0x1000);
    if (e) { armed = false; return e; }
    sent = true;
    e = apWrite(1, 0x0C, CMD_DEVICE_ERASE);
    armed = false;
    if (e) return e;
    for (; waitedMs < 10000; waitedMs++) {
      uint32_t s;
      if ((e = dciReg(0x1008, s))) return e;
      if (s & 0x100) {
        if ((e = dciReg(0x1004, head))) return e;
        seCode = head >> 16;
        return seCode ? SE_ERROR : GOOD;
      }
      h.ms(1);
    }
    return TIMEOUT;
  }

 private:
  Hal &h;
  bool armed = false, used = false;
  int clk, dio;
  uint32_t sel = 0;
  bool live = false;

  static bool in(const Region &r, uint32_t a) { return a >= r.base && a - r.base < r.size; }
  bool allowed(bool ap, int reg, uint32_t v) const {
    if (!ap) {
      if (reg == 0) return v == 0x1E;
      if (reg == 4) return v == 0x50000000 || v == 0;
      if (reg == 8) return (v & ~0x030000F0u) == 0;
      return false;
    }
    if (sel & 0xF0) return false;  // identification registers: nothing to write there
    int n = sel >> 24;
    if (n == 0) {
      if (reg == 0) return v == 0x22000012;
      if (reg == 4) return !(v & 3) && (in(FLASH, v) || in(USER, v) || in(INFO, v));
      return false;                // never the data register: that would write memory
    }
    if (n == 1) {
      if (reg == 0) return v == 0x22000002;
      if (reg == 4) return v == 0x1000 || v == 0x1004 || v == 0x1008;
      if (reg == 0x0C) return v == 8 || v == CMD_GET_STATUS || (v == CMD_DEVICE_ERASE && armed);
    }
    return false;
  }

  void bitOut(bool b) { h.drive(dio, b); h.drive(clk, false); h.half(); h.drive(clk, true); h.half(); }
  bool bitIn() { h.drive(clk, false); h.half(); bool b = h.read(dio); h.drive(clk, true); h.half(); return b; }
  void bits(uint32_t v, int n) { for (int i = 0; i < n; i++) bitOut((v >> i) & 1); }
  void lineReset() { for (int i = 0; i < 56; i++) bitOut(true); }
  void release() { h.release(clk); h.release(dio); live = false; sel = 0; }

  Err xfer(bool ap, bool rd, int reg, uint32_t &v) {
    if (!rd && !allowed(ap, reg, v)) return REFUSED;
    int a = (reg >> 2) & 3;
    bool par = (ap ^ rd ^ (a & 1) ^ (a >> 1)) & 1;
    uint8_t req = 0x81 | ap << 1 | rd << 2 | a << 3 | par << 5;
    for (int attempt = 0; attempt < 200; attempt++) {
      bits(req, 8);
      h.pullup(dio);  // a silent line then reads as all ones
      bitIn();
      uint8_t ack = 0;
      for (int i = 0; i < 3; i++) ack |= (uint8_t)bitIn() << i;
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
        return GOOD;
      }
      if (ack == 2) { bits(0, 8); if (attempt > 20) h.ms(1); continue; }  // WAIT
      if (ack == 4) { bits(0, 8); if (ap || reg) dpWrite(0, 0x1E); return FAULT; }
      live = false;  // nobody there: do not drive against whatever is on the line
      return LINK;
    }
    return TIMEOUT;
  }
  Err dpRead(int reg, uint32_t &v) { return xfer(false, true, reg, v); }
  Err dpWrite(int reg, uint32_t v) { return xfer(false, false, reg, v); }
  Err select(int ap, int reg) {
    uint32_t s = (uint32_t)ap << 24 | (reg & 0xF0);
    if (s == sel) return GOOD;
    Err e = dpWrite(8, s);
    if (!e) sel = s;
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
    return dpRead(0x0C, x);  // waits until the write is through and shows an error here, not later
  }
  Err dciReg(uint32_t r, uint32_t &v) { Err e = apWrite(1, 0x04, r); return e ? e : apRead(1, 0x0C, v); }
  Err dciWait(bool answer) {
    for (int i = 0; i < 400; i++) {
      uint32_t s;
      Err e = dciReg(0x1008, s);
      if (e) return e;
      if (!answer && (s & 0x100)) return BAD_ANSWER;  // it answered before the command was complete
      if (answer ? (s & 0x100) != 0 : !(s & 1)) return GOOD;
      h.ms(1);
    }
    return TIMEOUT;
  }
  Err dciWord(uint32_t &v) { Err e = dciWait(true); return e ? e : dciReg(0x1004, v); }
};
