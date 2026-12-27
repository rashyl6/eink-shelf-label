// SPDX-License-Identifier: GPL-3.0-or-later
// Runs from RAM on the label (EFR32FG22, flash stays blank). Shows ONE picture and always switches the panel off again,
// also if nobody is connected any more. It never repeats a refresh.
//
// Command sequence: Pervasive Displays' own drivers. PDLS_EXT3 (4.37" black/white/red, type 08) and Pervasive_Wide_Small (4.37"
// black/white, type 0C) use the same one: 00:0E soft reset, E5:temperature, E0:02, 00:<panel setting>, 10:<black>, 13:<red>, 04 power on,
// 12 refresh, 02 power off. NO voltage, booster or timing value is sent: the panel takes those from its own memory (OTP).
// Our type (JS, 0C) is in neither list. The panel setting is therefore read from the panel (place used by the maker for 4.37" 0C) and
// sent back unchanged, as the maker's driver does. Our panel has CF 0D there. The controller is a UC8253 (revision answer 09, status 13,
// memory layout), and its datasheet lists bits 7-5 of the second byte as "don't care"; so 0D = 8D: three colours, waveform from the
// panel's memory, scan up, shift right, automatic temperature, VGL to ground after power off, VCOM floating after the refresh.
// Only exactly CF 0D is accepted, read four times (twice slowly), and the whole memory must be the one we know (OTP_SUM).
// Anything else: the program stops BEFORE any high voltage.
#include <stdint.h>
#define REG(a) (*(volatile uint32_t *)(a))
#define CLKEN0_SET REG(0x40009064)
#define PA_MODEL REG(0x4003C004)
#define PA_DIN REG(0x4003C014)
#define PC_MODEL REG(0x4003C064)
#define PC_DOUT REG(0x4003C070)
#define PC_DIN REG(0x4003C074)
#define SYST_CSR REG(0xE000E010)
#define SYST_RVR REG(0xE000E014)
#define SYST_CVR REG(0xE000E018)
#define SCR REG(0xE000ED10)

enum { SDA = 1, SCK = 2, CS = 4, DC = 8, RST = 16, OFF = 64 };
#define PLANE 10560u
#define IMAGE ((const uint8_t *)0x20001000)
#define OTP ((uint8_t *)0x20006280)
#define OTP_LEN 0x0FB6u
#define OTP_SUM 0xF564E67Fu   // of what our panel's memory holds. Another panel may differ: see BUILDING.md before you change it

typedef struct {
  uint32_t magic, stage, error, hv, psr, id, ponMs, refreshMs, poffMs, finished, sleepOk, ms, temperature, imageSum, psrAgain, sawBusy;
  uint32_t otpSum[4], flag[6], resetMs, softMs, dataMs, fellMs, ponFell, idAll;   // only for the log
} Box;
#define box ((volatile Box *)0x20000040)
enum { E_NONE, E_START, E_IMAGE, E_NOT_READY, E_ID, E_OTP, E_SETTING, E_SOFT, E_PON, E_NO_REFRESH, E_REFRESH, E_POFF, E_FAULT };
// hv: 0 never on, 1 on, 2 off (confirmed by BUSY), 3 off command sent but BUSY did not confirm, then the panel was held in reset

static void ms(uint32_t n) { while (n) if (SYST_CSR & 0x10000) { n--; box->ms++; } }
static uint32_t pace;                                         // 1 normal, 8 slow reading
static void nop(void) { for (uint32_t i = 0; i < 4 * pace; i++) __asm volatile("nop"); }
static void out(uint32_t v) { PC_DOUT = v; nop(); }
static int busyHigh(void) { return PA_DIN >> 7 & 1; }
static int waitHigh(uint32_t limit, volatile uint32_t *took) {
  uint32_t t = 0;
  while (!busyHigh()) { if (t++ >= limit) { *took = t; return 0; } ms(1); }
  *took = t;
  return 1;
}
static void byteOut(uint32_t b, uint32_t base) {
  for (int i = 7; i >= 0; i--) { uint32_t d = base | (b >> i & 1); out(d); out(d | SCK); out(d); }
}
static void send(uint32_t cmd, const uint8_t *d, uint32_t n) {
  ms(1);
  out(RST | DC); out(RST);
  byteOut(cmd, RST);
  out(RST | DC);
  for (uint32_t i = 0; i < n; i++) byteOut(d[i], RST | DC);
  out(RST | DC);
  out(RST | CS | DC);
}
static void send1(uint32_t cmd, uint32_t v) { uint8_t b = (uint8_t)v; send(cmd, &b, 1); }
static void sdaIn(void) { PC_MODEL = (PC_MODEL & ~0xFu) | 1; }
static void sdaOut(void) { PC_MODEL = (PC_MODEL & ~0xFu) | 4; }
static uint32_t byteIn(void) {   // CS low per byte, as the maker does
  uint32_t v = 0;
  out(RST | DC);
  for (int i = 0; i < 8; i++) { out(RST | DC | SCK); v = v << 1 | (PC_DIN & 1); out(RST | DC); }
  out(RST | CS | DC);
  return v;
}
static void ask(uint32_t cmd) { send(cmd, 0, 0); sdaIn(); ms(10); }
static int panelReset(void) {
  out(RST | CS | DC); ms(5); out(CS | DC); ms(10); out(RST | CS | DC); ms(20);
  return waitHigh(1000, &box->resetMs);
}
static void flag(int i) { ask(0x71); box->flag[i] = byteIn() | 0x100; sdaOut(); }   // status answer, only for the log

static void stage(uint32_t s) { box->stage = s; }
static void fail(uint32_t e) { if (!box->error) box->error = e; }

static void allOff(void) {
  if (box->hv == 1) {
    stage(90);
    uint32_t t;
    if (!busyHigh()) (void)waitHigh(5000, &t);          // a panel that is busy may ignore the command
    out(RST | CS | DC);
    sdaOut();
    send(0x02, 0, 0);
    ms(5);
    if (waitHigh(10000, &box->poffMs)) { box->hv = 2; flag(5); }
    else { fail(E_POFF); box->hv = 3; }
  }
  stage(91);
  out(box->hv == 2 ? (RST | CS | DC) : (CS | DC)); ms(10);   // not confirmed: reset stops the panel's converter
  if (box->hv == 3) ms(1000);
  sdaOut();
  out(0); ms(200);
  out(OFF); ms(120);
  stage(99);
  box->finished = 0xD00E;
}

static void show(void) {
  stage(1);                                                   // supply off, everything low
  CLKEN0_SET = 1u << 26;
  PA_MODEL = (PA_MODEL & 0x0FFFFFFFu) | 0x10000000u;          // only PA7; PA1/PA2 are the debug wires
  PC_DOUT = OFF;
  PC_MODEL = (PC_MODEL & 0xF0F00000u) | 0x04044444u;
  uint32_t sum = 0;
  for (uint32_t i = 0; i < 2 * PLANE; i++) sum = (sum << 5 | sum >> 27) + IMAGE[i];
  if (box->magic != 0x484A3036) { fail(E_START); return; }
  if (sum != box->imageSum || box->temperature > 40) { fail(E_IMAGE); return; }

  stage(2);
  ms(200);
  out(0); ms(20);
  if (!panelReset()) { fail(E_NOT_READY); return; }

  stage(3);                                                   // who are you
  ask(0x70);
  uint32_t id = byteIn(); id = id << 8 | byteIn();
  box->id = id;
  box->idAll = id << 8 | byteIn();
  sdaOut();
  if (id != 0x0009) { fail(E_ID); return; }
  flag(0);

  stage(4);                                                   // the panel's own memory: twice at normal speed, twice slowly
  for (int turn = 0; turn < 4; turn++) {
    if (!panelReset()) { fail(E_NOT_READY); return; }
    pace = turn < 2 ? 1 : 8;
    ask(0xA2);
    (void)byteIn();                                           // dummy
    uint32_t same = 1, sum = 0;
    for (uint32_t i = 0; i < OTP_LEN; i++) {
      uint32_t b = byteIn();
      sum = (sum << 5 | sum >> 27) + b;
      if (turn && OTP[i] != b) same = 0;
      if (!turn) OTP[i] = (uint8_t)b;
    }
    sdaOut();
    pace = 1;
    box->otpSum[turn] = sum;
    // first bank in use, with the panel's own start values switched on; and every reading the same
    if (OTP[0] != 0xA5 || OTP[1] != 0xA5 || !same) { fail(E_OTP); return; }
  }
  uint32_t p0 = OTP[0x0FB4], p1 = OTP[0x0FB5];
  box->psr = p0 << 8 | p1;
  if (p0 != 0xCF || p1 != 0x0D) { fail(E_SETTING); return; }
  if (box->otpSum[0] != OTP_SUM) { fail(E_OTP); return; }     // not the memory we know

  stage(5);
  uint32_t t;
  if (!panelReset()) { fail(E_NOT_READY); return; }
  send1(0x00, 0x0E); ms(5);
  if (!waitHigh(2000, &box->softMs)) { fail(E_SOFT); return; }
  send1(0xE5, box->temperature);
  send1(0xE0, 0x02);
  uint8_t psr[2] = {(uint8_t)p0, (uint8_t)p1};
  send(0x00, psr, 2);

  stage(6);
  send(0x10, IMAGE, PLANE);
  send(0x13, IMAGE + PLANE, PLANE);
  if (!waitHigh(2000, &box->dataMs)) { fail(E_SOFT); return; }
  flag(1);

  stage(7);                                                   // high voltage from here
  box->hv = 1;
  send(0x04, 0, 0); box->ponFell = !busyHigh(); ms(5);
  if (!waitHigh(2000, &box->ponMs)) { fail(E_PON); return; }
  flag(2);
  stage(8);
  send(0x12, 0, 0);
  for (t = 0; t < 500 && busyHigh(); t++) ms(1);
  if (busyHigh()) { fail(E_NO_REFRESH); return; }
  box->sawBusy = 1; box->fellMs = t;
  if (!waitHigh(60000, &box->refreshMs)) { fail(E_REFRESH); return; }
  flag(3);
  stage(9);
}

static void rest(void) {                                      // EM2: pins keep their state, only the reset wire wakes the chip
  for (uint32_t t = 0; t < 60000 && box->sleepOk != 0x51EE; t++) ms(1);
  ms(300);
  SYST_CSR = 0;
  stage(100);
  SCR |= 4;
  for (;;) __asm volatile("cpsid i\n dsb\n wfi\n isb");
}

__attribute__((used, noreturn)) void start(void) {
  SYST_RVR = 19000 - 1; SYST_CVR = 0; SYST_CSR = 5;           // 19 MHz after reset: about 1 ms
  pace = 1;
  show();
  allOff();
  rest();
  for (;;) {}
}
__attribute__((used, noreturn)) void fault(void) {            // any crash: still switch off
  SYST_RVR = 19000 - 1; SYST_CVR = 0; SYST_CSR = 5;
  pace = 1;
  if (!(box->error & 0x100)) {
    fail(E_FAULT);
    box->error |= 0x100;
    if (box->stage >= 2 && box->stage < 99) allOff();
  }
  rest();
  for (;;) {}
}
__attribute__((section(".vectors"), used)) void *const vectors[16] = {
  (void *)0x20008000, start, fault, fault, fault, fault, fault, fault, fault, fault, fault, fault, fault, fault, fault, fault};
