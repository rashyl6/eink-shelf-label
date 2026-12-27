// SPDX-License-Identifier: GPL-3.0-or-later
// The label's real protocol, state and boot code on the PC, with a simulated flash that behaves like the chip's:
// erase whole pages, bits only go from 1 to 0, locked pages refuse, and the power can fail in the middle of any write or erase.
#include <string.h>
#include <setjmp.h>
#include "esl.h"
#include "proto.h"
#include "listen.h"
#include "ble_batt.h"

extern uint16_t batt_host_mv;
uint8_t esl_key_buf[32];
const uint8_t esl_key[32] = { 0 };                 // the test uses the all-zero key
static uint8_t flash[FLASH_END] __attribute__((aligned(16)));
static uint32_t locks, clock_ms, runs;
static int32_t cut = -1;                           // operations until the power fails; -1 never
static jmp_buf dead;
static uint8_t q[64][21], qh, qt, slot, busy;
static state_t st;
static uint32_t free_us = 25000, violations;
int reboot_wanted, shown_runs;

const uint8_t *if_ptr(uint32_t a) { return flash + a; }
static void op(void) { if (cut >= 0 && cut-- == 0) longjmp(dead, 1); }
bool if_erase(uint32_t a)
{
  if (a < STATE_BASE || a >= FLASH_END || (a & (FPAGE - 1u))) { violations++; return false; }
  if (locks >> (a / FPAGE) & 1u) { violations++; return false; }
  if (cut == 0) memset(flash + a, 0xFF, FPAGE / 2);              // half erased
  op();
  memset(flash + a, 0xFF, FPAGE);
  return true;
}
bool if_write(uint32_t a, const uint8_t *d, uint32_t n)
{
  if ((a & 3u) || (n & 3u) || a < STATE_BASE || a + n > FLASH_END || (locks >> (a / FPAGE) & 1u)) { violations++; return false; }
  for (uint32_t i = 0; i < n; i += 4) { op(); for (int k = 0; k < 4; k++) flash[a + i + (uint32_t)k] &= d[i + (uint32_t)k]; }
  return memcmp(flash + a, d, n) == 0;
}
void if_lock(uint32_t a, uint32_t len) { for (uint32_t p = a / FPAGE; p < (a + len) / FPAGE; p++) locks |= 1u << p; }

bool port_notify(const uint8_t *d, uint8_t n)
{
  if ((uint8_t)(qt - qh) >= 7u) return false;                   // the link layer's queue holds 7
  memcpy(q[qt & 63], d, n); q[qt & 63][20] = n; qt++;
  return true;
}
uint32_t port_free_us(void) { return free_us; }
uint32_t port_now_ms(void) { return clock_ms; }
void port_nonce(uint8_t o[16]) { static uint8_t k; for (int i = 0; i < 16; i++) o[i] = (uint8_t)(++k * 37u); }
uint8_t port_slot(void) { return slot; }
bool port_trial(void) { return st.trial == slot; }
bool port_panel_busy(void) { return busy != 0; }
bool port_new_image(uint8_t s) { st.trial = s; st.tries = 0; st.patient = 0; return state_save(&st); }
void sim_give_up(void);
void sim_give_up(void) { st.trial = st.trial == slot ? NO_SLOT : slot ^ 1u; st.tries = 0; st.patient = 0; st.crashes = 0; (void)state_save(&st); }      // as app.c does when a trial ends or a rollback is due
uint8_t port_command(uint8_t c, uint32_t arg)                   // the same decisions as app.c
{
  if (busy) return P_BUSY;
  uint8_t id[4];
  switch (c) {
    case C_SHOW: if (!proto_pic_ok(id)) return P_CONTENT; memcpy(&st.shown, id, 4); busy = 3; batt_host_mv = 3030; batt_measure_now(1); batt_load_begin(); return state_save(&st) ? P_OK : P_STORE;
    case C_CONFIRM: if (st.trial == NO_SLOT) return P_OK; if (st.trial != slot) return P_DENIED;
      st.confirmed = slot; st.trial = NO_SLOT; st.tries = st.crashes = 0; st.patient = 0; return state_save(&st) ? P_OK : P_STORE;
    case C_REBOOT: reboot_wanted = 1; return P_OK;
    case C_ROLLBACK: if (st.trial != slot && !img_ok(slot ^ 1u)) return P_DENIED;
      sim_give_up(); reboot_wanted = 1; return P_OK;
    case C_INTERVAL: {
      if (arg != 0u && !listen_valid(arg)) return P_BAD;
      uint16_t old = st.interval;
      if (arg != old) { st.interval = (uint16_t)arg; if (!state_save(&st)) { st.interval = old; return P_STORE; } }
      listen_set(arg);
      return P_OK;
    }
    default: return P_BAD;
  }
}
void port_status(uint8_t a[20], uint8_t b[20], uint8_t c[20])
{
  const img_hdr_t *h = (const void *)if_ptr(SLOT_ADDR(slot));
  uint8_t id[4] = { 0 };
  bool pic = proto_pic_ok(id);
  if (busy) { batt_host_mv = busy == 2 ? 2790 : 2900; batt_load_sample(); batt_load_sample(); }      // 3030 at rest, 2790 at worst
  if (busy && --busy == 0) { runs++; batt_load_end(); }
  a[1] = (uint8_t)h->version; a[3] = slot; a[4] = (uint8_t)((port_trial() ? 1 : 0) | (pic ? 2 : 0) | (busy ? 4 : 0) | (img_ok(slot ^ 1u) ? 32 : 0)); a[11] = (uint8_t)runs;
  memcpy(b + 1, id, 4); memcpy(b + 5, &st.shown, 4);
  const batt_load_t *l = batt_load();
  uint16_t iv = listen_get();
  memcpy(c + 1, &iv, 2); c[3] = listen_phase(); memcpy(c + 4, l, 8); c[12] = 21;
}

// ---- for the test
uint8_t *sim_flash(void) { return flash; }
void sim_clear(void) { memset(flash, 0xFF, sizeof(flash)); locks = 0; cut = -1; violations = 0; runs = 0; busy = 0; proto_reset(); qh = qt = 0; }
void sim_cut(int32_t n) { cut = n; }
void sim_free(uint32_t us) { free_us = us; }
uint32_t sim_violations(void) { return violations; }
void sim_state(uint8_t *o) { memcpy(o, &st, sizeof(st)); }
int sim_boot(int crashed)                                       // as boot.c; -1 nothing usable, -2 the power failed
{
  state_t old;
  locks = 0; busy = 0; reboot_wanted = 0; proto_reset(); qh = qt = 0;
  if (setjmp(dead)) { cut = -1; return -2; }
  state_load(&st); old = st;
  uint8_t s = boot_decide(&st, crashed != 0, img_ok(0), img_ok(1));
  if (memcmp(&old, &st, sizeof(st)) != 0) (void)state_save(&st);
  if (s == NO_SLOT) return -1;
  if_lock(0, STATE_BASE); if_lock(SLOT_ADDR(s), SLOT_BYTES);
  slot = s;
  state_load(&st);
  listen_set(st.interval);
  return s;
}
int sim_rx(const uint8_t *d, int n) { if (setjmp(dead)) { cut = -1; return -2; } proto_rx(d, (uint8_t)n); return 0; }
int sim_poll(void) { if (setjmp(dead)) { cut = -1; return -2; } clock_ms += 1; proto_poll(); return 0; }
int sim_take(uint8_t *o) { if (qh == qt) return 0; int n = q[qh & 63][20]; memcpy(o, q[qh & 63], (size_t)n); qh++; return n; }
void sim_disconnect(void) { proto_reset(); qh = qt = 0; }
