// SPDX-License-Identifier: GPL-3.0-or-later
// fw/app/panel.c on the PC against a model of the panel that listens to the pins. Checks the order of the commands and that the
// converter and the supply are switched off after every kind of failure.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "em_device.h"
#include "panel.h"
#include "esl.h"

GPIO_T gpio; CMU_T cmu;
static uint32_t now;
static uint8_t pic[PIC_BYTES], mem[0x0FB6];         // mem: made by tools/make_test_memory.py
static bool linked;
static int fault;                                   // which failure the model plays
enum { F_NONE, F_ID, F_OTP_BAD, F_OTP_CHANGES, F_SETTING, F_NEVER_READY, F_PON, F_NO_REFRESH, F_STUCK, F_NO_STOP, F_N };

uint32_t RAIL_GetTime(void) { return now; }
bool ll_connected(void) { return linked; }
uint32_t ll_free_us(void) { return linked ? 0 : 0xFFFFFFFFu; }
const uint8_t *if_ptr(uint32_t a) { return pic + (a - PIC_BASE); }
bool proto_picture(uint8_t id[4]) { memset(id, 1, 4); return true; }

static char seq[400];
static uint32_t last, sh, bits, cmd, n, plane_bad, rdpos, rdbits, busy_until; static uint8_t rdbyte; static int hv, supply, hv_ever, otp_turn;
static uint8_t otp(uint32_t i)                       // what reading A2 gives after the dummy byte
{
  if (i == 0) return fault == F_OTP_BAD ? 0xFF : 0xA5;
  if (i == 0x0FB5 && fault == F_SETTING) return 0x8D;
  return (uint8_t)((i < sizeof mem ? mem[i] : 0xFF) ^ (fault == F_OTP_CHANGES && i == 700 && otp_turn == 4 ? 4 : 0));      // only the last, slow reading
}
static void byte(uint32_t dc, uint8_t b)
{
  char t[24];
  if (!dc) {
    cmd = b; n = 0; rdpos = 0; rdbits = 0;
    sprintf(t, "%02X ", b); strcat(seq, t);
    if (b == 0xA2) otp_turn++;
    if (b == 0x04) { hv = 1; hv_ever = 1; busy_until = now + (fault == F_PON ? 0x70000000u : 60000u); }
    if (b == 0x12 && fault != F_NO_REFRESH) busy_until = now + (fault == F_STUCK ? 0x70000000u : 18000000u);
    if (b == 0x02) { hv = 0; busy_until = now + (fault == F_NO_STOP ? 0x70000000u : 30000u); }
    return;
  }
  if (cmd == 0x10 || cmd == 0x13) { if (n < 10560u && pic[n + (cmd == 0x13 ? 10560u : 0)] != b) plane_bad++; if (++n == 10560u) strcat(seq, "[plane] "); }
  else { sprintf(t, "%02X ", b); strcat(seq, t); }
}
static void look(void)                               // called at every delay the driver makes: sees each pin change
{
  uint32_t v = gpio.P[2].DOUT & 0x7Fu, sdain = (gpio.P[2].MODEL & 15u) == 1u;
  supply = !(v & 64u);
  if (!(v & 16u)) { hv = 0; if (fault != F_NEVER_READY) busy_until = now; }
  if (!supply && hv) { printf("FAIL supply off while the converter runs\n"); exit(1); }
  if (v & 4u) { bits = 0; }
  else if ((v & 2u) && !(last & 2u)) {               // rising clock with CS low
    if (!sdain) { sh = sh << 1 | (v & 1u); if (++bits == 8u) { byte(v & 8u, (uint8_t)sh); bits = 0; } }
    else {
      if (rdbits == 0) { uint32_t i = rdpos++; rdbyte = cmd == 0x70 ? (i == 1 ? (fault == F_ID ? 0x0D : 9) : 0) : cmd == 0x71 ? (uint8_t)(0x10 | (hv ? 4 : 2) | (gpio.P[0].DIN >> 7 & 1)) : i == 0 ? 0x01 : otp(i - 1u); }
      gpio.P[2].DIN = (gpio.P[2].DIN & ~1u) | ((uint32_t)rdbyte >> (7u - rdbits) & 1u);
      rdbits = (rdbits + 1u) & 7u;
    }
  }
  last = v;
}
void __NOP(void) { look(); }

int main(int argc, char **argv)
{
  static const uint8_t want_err[F_N] = { PE_NONE, PE_ID, PE_OTP, PE_OTP, PE_SETTING, PE_READY, PE_PON, PE_NOREFRESH, PE_REFRESH, PE_POFF };
  static const uint8_t want_hv[F_N] = { 1, 0, 0, 0, 0, 0, 1, 1, 1, 1 };
  FILE *f = fopen(argc > 1 ? argv[1] : "panel_memory.bin", "rb");
  if (!f || fread(mem, 1, sizeof mem, f) != sizeof mem) { printf("FAIL panel_memory.bin\n"); return 1; }
  fclose(f);
  for (uint32_t i = 0; i < PIC_BYTES; i++) pic[i] = (uint8_t)(rand() >> 7);
  // the wrong answers first: a good setting is remembered by the driver
  static const int order[F_N] = { F_ID, F_OTP_BAD, F_OTP_CHANGES, F_SETTING, F_NEVER_READY, F_NONE, F_PON, F_NO_REFRESH, F_STUCK, F_NO_STOP };
  panel_init();
  if (panel_start(false, 41) || panel_info()->error != PE_TEMP) { printf("FAIL temperature\n"); return 1; }
  for (int k = 0; k < F_N; k++) {
    fault = order[k]; seq[0] = 0; plane_bad = 0; hv_ever = 0; otp_turn = 0;
    busy_until = fault == F_NEVER_READY ? now + 0x70000000u : now;
    if (!panel_start(false, 21)) { printf("FAIL start\n"); return 1; }
    uint32_t t0 = now, guard = 0;
    while (panel_busy() && guard++ < 3000000u) {
      if ((int32_t)(now - busy_until) >= 0 && supply && (gpio.P[2].DOUT & 16u)) gpio.P[0].DIN |= 0x80u; else gpio.P[0].DIN &= ~0x80u;
      panel_poll();
      now += 100;
    }
    const panel_info_t *p = panel_info();
    int bad = panel_busy() || p->error != want_err[fault] || hv_ever != want_hv[fault] || hv || supply || plane_bad;
    printf("%s fault %d: error %d, high voltage %s, off again: %s, %.1f s\n   %s\n", bad ? "FAIL" : "ok  ", fault, p->error, hv_ever ? "used" : "never", !hv && !supply ? "yes" : "NO", (now - t0) / 1e6, seq);
    if (bad) return 1;
    if (fault == F_NONE && strcmp(seq, "70 71 A2 A2 A2 A2 00 0E E5 15 E0 02 00 CF 0D 10 [plane] 13 [plane] 71 04 71 12 71 02 71 ") != 0) { printf("FAIL order\n"); return 1; }
  }
  // a connection that never leaves room (events every 7.5 ms): slower, but it finishes and switches off
  fault = F_NONE; linked = true; seq[0] = 0; plane_bad = 0; busy_until = now;
  if (!panel_start(false, 21)) { printf("FAIL start\n"); return 1; }
  uint32_t t0 = now;
  for (uint32_t g = 0; panel_busy() && g++ < 9000000u; now += 100) {
    if ((int32_t)(now - busy_until) >= 0 && supply && (gpio.P[2].DOUT & 16u)) gpio.P[0].DIN |= 0x80u; else gpio.P[0].DIN &= ~0x80u;
    panel_poll();
  }
  if (panel_busy() || panel_info()->error || hv || supply || plane_bad) { printf("FAIL no room in the connection\n"); return 1; }
  printf("ok   connection without room: finished after %.1f s\n", (now - t0) / 1e6);
  return 0;
}
