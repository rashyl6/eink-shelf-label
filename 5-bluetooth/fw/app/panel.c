// SPDX-License-Identifier: GPL-3.0-or-later
// Parts Copyright (c) 2026 Siarhei Besarab (steanlab): state machine after SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff). Changed December 2026.
// 4.37" black/white/red panel (E2437JS0C2, 480x176), non-blocking. Licence: GPL-3.0-or-later.
// Same commands, order, waiting times and checks as 4-first-picture/panel/panel.c, which drew the first picture on the label (22.4 s, no error).
// It takes the commands from Pervasive Displays' own drivers. No voltage, booster or timing value is sent. The panel's memory is read four times (twice slowly) and
// has to be the one of THIS panel, setting CF 0D; anything else, or another ID, and nothing is switched on: another label needs its own values here. The converter is always switched off again. A refresh is never repeated by itself.
// State machine style after SESoid's ble_panel.c (steanlab).
#include <string.h>
#include "em_device.h"
#include "rail.h"
#include "panel.h"
#include "esl.h"
#include "ble_ll.h"

enum { SDA = 1, SCK = 2, CS = 4, DC = 8, RST = 16, OFF = 64 };
#define PINS   (SDA | SCK | CS | DC | RST | OFF)
#define PLANE  10560u
#define OTP_PSR 0x0FB4u
#define OTP_N  (OTP_PSR + 2u)
#define OTP_SUM 0xF564E67Fu                            // the whole memory of our panel; the same value as in 4-first-picture/panel/panel.c
#define SETTING 0xCF0Du

typedef enum {
  S_IDLE, S_ON1, S_ON2, S_RST1, S_RST2, S_RST3, S_RST4,
  S_ID, S_ID2, S_OTP, S_OTP2, S_OTP3, S_SET, S_SET2, S_SET3, S_IMG, S_IMG2,
  S_SET4, S_SET5, S_FLAG, S_FLAG2, S_PON, S_PON2, S_REFRESH, S_SAWBUSY, S_REFRESH2, S_DONE,
  S_STOP, S_STOP2, S_STOP3, S_HIGH, S_HOLD, S_LOW, S_OFF, S_END
} st_t;

static st_t st = S_IDLE, after_reset, after_flag;
static panel_info_t inf;
static uint8_t hv;                                    // 0 never on, 1 on, 2 off confirmed, 3 off not confirmed
static uint32_t t_go, t_limit, t_mark, at, sum, psr, pace = 1, blocked_at;
static bool wait_high, white, checked, blocked;
static uint8_t turn, wait_err, temp, flag_no;

static void out(uint32_t v) { GPIO->P[2].DOUT = (GPIO->P[2].DOUT & ~PINS) | v; for (uint32_t i = 10u * pace; i; i--) __NOP(); }      // about 1 us, as slow as in version 8
static bool busy_high(void) { return (GPIO->P[0].DIN >> 7) & 1u; }
static void sda_in(void) { GPIO->P[2].MODEL = (GPIO->P[2].MODEL & ~0xFu) | 1u; }
static void sda_out(void) { GPIO->P[2].MODEL = (GPIO->P[2].MODEL & ~0xFu) | 4u; }

static void byte_out(uint32_t b, uint32_t base)
{
  for (int i = 7; i >= 0; i--) { uint32_t d = base | ((b >> i) & 1u); out(d); out(d | SCK); out(d); }
}
static void open_cmd(uint32_t cmd) { out(RST | DC); out(RST); byte_out(cmd, RST); out(RST | DC); }
static void close_cmd(void) { out(RST | DC); out(RST | CS | DC); }
static void send(uint32_t cmd, const uint8_t *d, uint32_t n) { open_cmd(cmd); for (uint32_t i = 0; i < n; i++) byte_out(d[i], RST | DC); close_cmd(); }
static void send1(uint32_t cmd, uint32_t v) { uint8_t b = (uint8_t)v; send(cmd, &b, 1); }
static uint32_t byte_in(void)                         // CS low per byte, as the maker does
{
  uint32_t v = 0;
  out(RST | DC);
  for (int i = 0; i < 8; i++) { out(RST | DC | SCK); v = v << 1 | (GPIO->P[2].DIN & 1u); out(RST | DC); }
  out(RST | CS | DC);
  return v;
}

static void later(uint32_t ms, st_t next) { t_go = RAIL_GetTime() + ms * 1000u; wait_high = false; st = next; }
static void until_ready(uint32_t ms, uint8_t err, st_t next) { t_go = RAIL_GetTime(); t_limit = t_go + ms * 1000u; wait_err = err; wait_high = true; st = next; }
static void flag(uint8_t no, st_t next) { flag_no = no; after_flag = next; later(1, S_FLAG); }
static void reset_then(st_t next) { after_reset = next; st = S_RST1; wait_high = false; }

static void leave(uint8_t err)                        // every way out goes through here
{
  if (err && !inf.error) inf.error = err;
  wait_high = false;
  t_go = RAIL_GetTime();
  if (hv == 1) { if (busy_high()) st = S_STOP; else { t_limit = t_go + 5000000u; wait_high = true; wait_err = 0; st = S_STOP; } }
  else st = S_LOW;
}

void panel_init(void)                                 // pins in the resting state: supply off, everything low
{
  CMU->CLKEN0_SET = CMU_CLKEN0_GPIO;
  out(OFF);
  GPIO->P[2].MODEL = (GPIO->P[2].MODEL & 0xF0F00000u) | 0x04044444u;
  GPIO->P[0].MODEL = (GPIO->P[0].MODEL & 0x0FFFFFFFu) | 0x10000000u;
}

static void rest_pins(void) { GPIO->P[0].MODEL = GPIO->P[0].MODEL & 0x0FFFFFFFu; }       // BUSY pin off: no floating input while asleep

bool panel_start(bool all_white, int celsius)
{
  uint8_t id[4];
  if (st != S_IDLE) return false;
  if (!all_white && !proto_picture(id)) return false;
  white = all_white;
  temp = (uint8_t)(celsius < 0 ? 0 : celsius > 60 ? 60 : celsius);
  memset(&inf, 0, sizeof(inf));
  inf.temperature = temp;
  if (celsius < 0 || celsius > 40) { inf.error = PE_TEMP; inf.done++; return false; }     // e-paper outside its range: leave it alone
  hv = 0; turn = 0; pace = 1; blocked = false;
  t_mark = RAIL_GetTime();
  panel_init();
  later(200, S_ON1);
  return true;
}

bool panel_busy(void) { return st != S_IDLE; }
bool panel_hv(void) { return st != S_IDLE && hv == 1; }
bool panel_waiting(void) { return st != S_IDLE && (wait_high || (int32_t)(t_go - RAIL_GetTime()) > 3000); }
const panel_info_t *panel_info(void) { return &inf; }

static void step(void)
{
  switch (st) {
    case S_ON1: out(0); later(20, S_ON2); break;
    case S_ON2: reset_then(S_ID); break;

    case S_RST1: sda_out(); out(RST | CS | DC); later(5, S_RST2); break;
    case S_RST2: out(CS | DC); later(10, S_RST3); break;
    case S_RST3: out(RST | CS | DC); later(20, S_RST4); break;
    case S_RST4: until_ready(1000, PE_READY, after_reset); break;

    case S_ID: send(0x70, 0, 0); sda_in(); later(10, S_ID2); break;
    case S_ID2:
      inf.id = (uint16_t)(byte_in() << 8); inf.id |= (uint16_t)byte_in();
      sda_out();
      if (inf.id != 0x0009u) { leave(PE_ID); break; }
      flag(0, S_RST1);
      after_reset = checked ? S_SET : S_OTP;                       // the memory is read once per start of the program
      break;
    case S_FLAG: send(0x71, 0, 0); sda_in(); later(10, S_FLAG2); break;
    case S_FLAG2: inf.flag[flag_no] = (uint8_t)byte_in(); sda_out(); later(1, after_flag); break;

    case S_OTP: send(0xA2, 0, 0); sda_in(); at = 0; sum = 0; psr = 0; later(10, S_OTP2); break;
    case S_OTP2: pace = turn < 2 ? 1 : 8; (void)byte_in(); pace = 1; st = S_OTP3; break;              // dummy byte
    case S_OTP3:
      pace = turn < 2 ? 1 : 8;                                    // twice at normal speed, twice slowly
      for (int k = turn < 2 ? 64 : 8; k && at < OTP_N; k--, at++) {
        uint32_t b = byte_in();
        sum = (sum << 5 | sum >> 27) + b;
        if (at < 2 && b != 0xA5u) { pace = 1; leave(PE_OTP); return; }
        if (at >= OTP_PSR) psr = psr << 8 | b;
      }
      pace = 1;
      if (at < OTP_N) break;
      sda_out();
      inf.setting = (uint16_t)psr;
      if (psr != SETTING) { leave(PE_SETTING); break; }
      if (sum != OTP_SUM) { leave(PE_OTP); break; }
      if (++turn < 4) { reset_then(S_OTP); break; }
      checked = true;
      reset_then(S_SET);
      break;

    case S_SET: inf.setting = SETTING; send1(0x00, 0x0E); later(5, S_SET2); break;
    case S_SET2: until_ready(2000, PE_SOFT, S_SET3); break;
    case S_SET3: send1(0xE5, temp); later(1, S_SET4); break;
    case S_SET4: send1(0xE0, 0x02); later(1, S_SET5); break;
    case S_SET5: {
      static const uint8_t p[2] = { SETTING >> 8, SETTING & 0xFFu };
      send(0x00, p, 2);
      turn = 0; at = 0;
      later(1, S_IMG);
      break;
    }
    case S_IMG: open_cmd(turn ? 0x13 : 0x10); st = S_IMG2; break;    // CS stays low over the whole plane
    case S_IMG2: {
      const uint8_t *p = if_ptr(PIC_BASE + (turn ? PLANE : 0));
      for (int k = 0; k < 44 && at < PLANE; k++, at++) byte_out(white ? 0 : p[at], RST | DC);
      if (at < PLANE) break;
      close_cmd();
      at = 0;
      if (turn == 0) { turn = 1; later(1, S_IMG); break; }
      until_ready(2000, PE_SOFT, S_FLAG);
      flag_no = 1; after_flag = S_PON;
      break;
    }

    case S_PON: hv = 1; send(0x04, 0, 0); later(5, S_PON2); break;   // high voltage from here
    case S_PON2: until_ready(2000, PE_PON, S_FLAG); flag_no = 2; after_flag = S_REFRESH; break;
    case S_REFRESH: send(0x12, 0, 0); at = 0; t_limit = RAIL_GetTime() + 500000u; t_mark = RAIL_GetTime(); st = S_SAWBUSY; break;
    case S_SAWBUSY:
      if (!busy_high()) until_ready(60000, PE_REFRESH, S_REFRESH2);
      else if ((int32_t)(RAIL_GetTime() - t_limit) >= 0) leave(PE_NOREFRESH);
      break;
    case S_REFRESH2: inf.refresh_ms = (uint16_t)((RAIL_GetTime() - t_mark) / 1000u); flag(3, S_DONE); break;
    case S_DONE: leave(0); break;

    case S_STOP: out(RST | CS | DC); sda_out(); send(0x02, 0, 0); later(5, S_STOP2); break;
    case S_STOP2: t_limit = RAIL_GetTime() + 10000000u; st = S_STOP3; break;
    case S_STOP3:
      if (busy_high()) { hv = 2; flag(4, S_HIGH); }
      else if ((int32_t)(RAIL_GetTime() - t_limit) >= 0) { hv = 3; if (!inf.error) inf.error = PE_POFF; out(CS | DC); later(1000, S_HOLD); }   // reset stops the converter
      break;
    case S_HIGH: out(RST | CS | DC); later(10, S_LOW); break;
    case S_HOLD: st = S_LOW; break;
    case S_LOW: sda_out(); out(0); later(200, S_OFF); break;
    case S_OFF: out(OFF); later(120, S_END); break;
    case S_END: rest_pins(); inf.done++; st = S_IDLE; break;
    case S_IDLE: default: break;
  }
}

void panel_poll(void)
{
  if (st == S_IDLE) return;
  uint32_t now = RAIL_GetTime();
  if ((int32_t)(now - t_go) < 0) return;
  if (wait_high && !busy_high()) {
    if ((int32_t)(now - t_limit) < 0) return;
    if (st != S_STOP) { leave(wait_err); return; }      // already leaving: go on and switch off
  }
  wait_high = false;
  if (ll_connected() && ll_free_us() < 3000u) {         // every step takes less than about 2 ms
    // A phone may choose connection events so close together that there is never enough room. The panel must not wait for ever, least of all
    // with its converter on: after 200 ms go ahead, one lost connection event does no harm.
    if (!blocked) { blocked = true; blocked_at = now; }
    if (now - blocked_at < 200000u) return;
  } else blocked = false;
  step();
}
