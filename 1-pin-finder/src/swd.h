// SPDX-License-Identifier: GPL-3.0-or-later
// SWD pin finder logic, hardware independent (same file runs on the ESP32 and in test/test_swd.cpp).
//
// READ-ONLY BY DESIGN: the only SWD request that exists in this file is "read DPIDR" (0xA5).
// There is no code for writes, power-up, unlock, erase or reset.
//
// Hal must provide:
//   void drive(int pin, bool level)  set level, then make the pin an output (minimum drive strength)
//   void release(int pin)            input, no pulls
//   void pullup(int pin)             input with the weak internal pull-up
//   bool read(int pin)
//   void half()                      half a clock period
#pragma once
#include <stdint.h>
#include <stddef.h>

static const uint8_t REQ_READ_DPIDR = 0xA5;  // start 1, DP 0, read 1, A2 0, A3 0, parity 1, stop 0, park 1 (LSB first)

struct ReadResult {
  uint8_t ack = 7;      // first bit received = bit 0, so OK is 1 ("001")
  uint32_t id = 0;
  bool parityOk = false;
  bool valid() const { return ack == 1 && parityOk && id != 0 && id != 0xFFFFFFFFu; }
};

template <class Hal>
class Swd {
 public:
  Swd(Hal &h, int clk, int dio) : h(h), clk(clk), dio(dio) {}

  void begin() { h.drive(dio, true); h.drive(clk, true); h.half(); }
  void end() { h.release(clk); h.release(dio); }

  // From JTAG or from an unknown SWD state.
  ReadResult tryJtagToSwd() {
    begin();
    lineReset();
    bits(0xE79E, 16);
    lineReset();
    idle(8);
    ReadResult r = readDpidr();
    end();
    return r;
  }

  // From the dormant state (ADIv5.2): selection alert, activation code for SW-DP.
  ReadResult tryDormant() {
    begin();
    bits(0xFFFF, 16);  // at least 8 clocks high
    // 128-bit alert 0x19BC0EA2_E3DDAFE9_86852D95_6209F392, least significant bit first
    bits(0x6209F392u, 32); bits(0x86852D95u, 32); bits(0xE3DDAFE9u, 32); bits(0x19BC0EA2u, 32);
    bits(0, 4);
    bits(0x1A, 8);
    lineReset();
    idle(8);
    ReadResult r = readDpidr();
    end();
    return r;
  }

 private:
  Hal &h;
  int clk, dio;

  // The host changes data right before the falling edge; the target samples on the rising edge.
  void bitOut(bool b) { h.drive(dio, b); h.drive(clk, false); h.half(); h.drive(clk, true); h.half(); }
  // The target changes data after the rising edge; we sample at the end of the low half.
  bool bitIn() { h.drive(clk, false); h.half(); bool b = h.read(dio); h.drive(clk, true); h.half(); return b; }
  void bits(uint32_t v, int n) { for (int i = 0; i < n; i++) bitOut((v >> i) & 1); }
  void lineReset() { for (int i = 0; i < 56; i++) bitOut(true); }
  void idle(int n) { bits(0, n); }

  ReadResult readDpidr() {
    ReadResult r;
    bits(REQ_READ_DPIDR, 8);
    h.pullup(dio);  // ours to listen now; a silent line then reads as all ones
    bitIn();        // turnaround
    r.ack = 0;
    for (int i = 0; i < 3; i++) r.ack |= (uint8_t)bitIn() << i;
    bool p = false;
    for (int i = 0; i < 32; i++) { bool b = bitIn(); r.id |= (uint32_t)b << i; p ^= b; }
    r.parityOk = (bitIn() == p);
    bitIn();        // turnaround back
    if (r.ack == 1) idle(8);  // finish the transfer; otherwise do not fight whatever is on the line
    return r;
  }
};

struct Hit { int clk = -1, dio = -1; uint32_t id = 0; bool dormant = false; };

static const int NEED_IN_A_ROW = 3;

// One pair, both ways of waking the port. A hit needs the same good answer NEED_IN_A_ROW times.
template <class Hal>
bool probePair(Hal &h, int clk, int dio, Hit &out) {
  for (int mode = 0; mode < 2; mode++) {
    uint32_t first = 0;
    int n = 0;
    for (; n < NEED_IN_A_ROW; n++) {
      Swd<Hal> s(h, clk, dio);
      // Repeats after a dormant wake-up use the normal way in as well: the port is awake by then.
      ReadResult r = (mode == 1 && n == 0) ? s.tryDormant() : s.tryJtagToSwd();
      if (!r.valid() || (n && r.id != first)) break;
      first = r.id;
    }
    if (n == NEED_IN_A_ROW) { out.clk = clk; out.dio = dio; out.id = first; out.dormant = mode == 1; return true; }
  }
  return false;
}

inline const char *idName(uint32_t id) {
  switch (id) {
    case 0x6BA02477: return "Cortex-M33 debug port, fits EFR32 series 2 (FG22)";
    case 0x2BA01477: return "Cortex-M3/M4 debug port";
    case 0x0BB11477: return "Cortex-M0 debug port";
    case 0x0BC11477: return "Cortex-M0+ debug port";
    default: return (id & 0xFFF) == 0x477 ? "ARM debug port" : "unknown type";
  }
}
