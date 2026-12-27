// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Siarhei Besarab (steanlab), from SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff).
// Changed for this label, December 2026, see below.
// Label application: Bluetooth, sleep, confirmation of updates. Licence: GPL-3.0-or-later.
// Based on SESoid's app.c and main.c (Copyright (c) 2026 Siarhei Besarab, steanlab): RAIL event handling and the advertising loop.
// Changed: always connectable from deep sleep (how often: listen.h), battery voltage under load, own protocol, two firmware slots.
#include <string.h>
#include "em_device.h"
#include "sl_system_init.h"
#include "sl_system_process_action.h"
#include "sl_power_manager.h"
#include "sl_sleeptimer.h"
#include "sl_rail_util_init.h"
#include "rail.h"
#include "rail_ble.h"
#include "ble_diag.h"
#include "ble_ll.h"
#include "ble_att.h"
#include "ble_batt.h"
#include "ble_sys.h"
#include "ble_up.h"
#include "listen.h"
#include "panel.h"
#include "drawn.h"
#include "parts.h"
#include "proto.h"
#include "esl.h"
#include "sha256.h"
#include "esl_key.h"

#define TRIAL_MS      600000u              // a new image that nobody confirms goes back by itself
#define PATIENT_MS    93600000u            // 26 h for the spare after crashes: the sender has to find it at its daily contact
#define HEALTHY_MS    600000u
#define SILENT_MS     86400000u            // nobody with the key for a day: restart, in case the radio is stuck in a way nobody thought of
#define OLD_MS        1728000000u          // 20 days: restart anyway, long before the 32 bit clock turns over
#define CONN_MAX      900000u              // no connection lasts longer than 15 minutes, whatever it is doing
#define IDLE_NOAUTH   20000u               // a connection that never shows the key
#define IDLE_AUTH     180000u
#define TX_DDBM       60                   // 6.0 dBm

#define ADV_AA   0x8E89BED6u
#define ADV_CRC  0x555555u
#define MARK (*(volatile uint32_t *)MARK_ADDR)
#define NOTE (*(volatile uint32_t *)NOTE_ADDR)

const uint8_t esl_key[32] = ESL_KEY;
volatile ble_diag_t g_diag;

static RAIL_Handle_t h;
static state_t state;
static uint8_t pool[32], addr[6];
static char name[9];
static uint32_t next_adv, load_at, conn_since, last_key, reset_cause, nonces;
static bool loading, spare_ok, was_connected, reboot_due, roll_due;
static uint32_t reboot_at;
static drawn_t drawn;

static volatile uint8_t rx_ready, cal_needed;
static volatile uint32_t rx_len, rx_end;
static uint8_t rx_buf[64];

static sl_sleeptimer_timer_handle_t wake_timer;
static void wake_cb(sl_sleeptimer_timer_handle_t *t, void *d) { (void)t; (void)d; }

static uint32_t ms(void) { uint64_t v = 0; (void)sl_sleeptimer_tick64_to_ms(sl_sleeptimer_get_tick_count64(), &v); return (uint32_t)v; }
static uint8_t my_slot(void) { return SCB->VTOR >= SLOT_ADDR(1) ? 1u : 0u; }
static bool trial(void) { return state.trial == my_slot(); }

// ---- reset and faults -------------------------------------------------------------------------------------------------
static void restart(uint32_t mark) { MARK = mark; __DSB(); NVIC_SystemReset(); for (;;) { } }
// A restart we want ourselves. Also noted in the flash, because MARK may not outlive the reset; the fault handlers never come here, so a fault stays a crash.
static void restart_clean(void) { state.clean = 1; (void)state_save(&state); restart(MARK_CLEAN); }
void HardFault_Handler(void) { restart(MARK_FAULT); }
void MemManage_Handler(void) { restart(MARK_FAULT); }
void BusFault_Handler(void) { restart(MARK_FAULT); }
void UsageFault_Handler(void) { restart(MARK_FAULT); }

static void feed(void) { if (!(WDOG0->SYNCBUSY & WDOG_SYNCBUSY_CMD)) WDOG0->CMD = WDOG_CMD_CLEAR; }       // started by the boot loader, 16 s

int16_t sys_temp_dc(void)                                       // SESoid: EMU->TEMP in 0.25 K steps
{
  uint32_t v = EMU->TEMP & 0x7FFu;
  return v == 0u ? SYS_TEMP_NA : (int16_t)(((int32_t)v * 10 + 2) / 4 - 2731);
}
static int temperature(void) { int16_t t = sys_temp_dc(); return t == SYS_TEMP_NA ? 20 : (t + (t >= 0 ? 5 : -5)) / 10; }

// ---- what the protocol needs -------------------------------------------------------------------------------------------
bool port_notify(const uint8_t *d, uint8_t n) { return att_notify(d, n); }
uint32_t port_free_us(void) { return ll_free_us(); }
uint32_t port_now_ms(void) { return ms(); }
uint8_t port_slot(void) { return my_slot(); }
bool port_trial(void) { return trial(); }
bool port_panel_busy(void) { return panel_busy(); }
bool proto_picture(uint8_t id[4]) { return proto_pic_ok(id); }
void up_poll(void) { proto_poll(); }                            // called by the link layer between two connection events

void port_nonce(uint8_t out[16])
{
  uint32_t x[4] = { ++nonces, RAIL_GetTime(), ms(), state.seq };
  uint8_t d[32];
  hmac256(esl_key, pool, sizeof(pool), (const uint8_t *)x, sizeof(x), d);
  memcpy(pool, d + 16, 16);
  memcpy(out, d, 16);
}

bool port_new_image(uint8_t slot)
{
  state.trial = slot; state.tries = 0; state.patient = 0;
  spare_ok = true;                                              // proto.c has just checked it in the flash
  return state_save(&state);
}

uint8_t port_command(uint8_t cmd, uint32_t arg)
{
  switch (cmd) {
    case C_SHOW: case C_WHITE: {
      uint8_t id[4] = { 0 };
      if (panel_busy() || drawn.running) return P_BUSY;
      if (cmd == C_SHOW && !proto_pic_ok(id)) return P_CONTENT;
      batt_measure_now(ms() / 1000u);
      if (batt_level() == BATT_CRIT) return P_DENIED;
      if (!panel_start(cmd == C_WHITE, temperature())) return P_DENIED;
      drawn_begin(&drawn, cmd == C_SHOW, id);
      batt_load_begin(); loading = true;
      return P_OK;
    }
    case C_CONFIRM:
      if (state.trial == NO_SLOT) return P_OK;
      if (!trial()) return P_DENIED;
      state.confirmed = my_slot(); state.trial = NO_SLOT; state.tries = 0; state.crashes = 0; state.patient = 0;
      return state_save(&state) ? P_OK : P_STORE;
    case C_REBOOT:
      if (panel_busy()) return P_BUSY;
      reboot_due = true; reboot_at = ms() + 1500u;              // the answer has to get out first
      return P_OK;
    case C_ROLLBACK:                                            // leave a trial now, or try the other slot (it has to be confirmed like a new one)
      if (panel_busy()) return P_BUSY;
      if (!trial() && !img_ok(my_slot() ^ 1u)) return P_DENIED;
      roll_due = true; reboot_at = ms() + 1500u;
      return P_OK;
    case C_INTERVAL: {
      if (arg != 0u && !listen_valid(arg)) return P_BAD;
      uint16_t old = state.interval;
      if (arg != old) {
        state.interval = (uint16_t)arg;
        if (!state_save(&state)) { state.interval = old; return P_STORE; }
      }
      listen_set(arg);
      return P_OK;
    }
    case C_HANG:                                                // acceptance test of the watchdog
      if (arg != 0x474E4148u) return P_BAD;                      // "HANG"
      if (panel_busy()) return P_BUSY;
      for (;;) { }
    default:
      return P_BAD;
  }
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }
void port_status(uint8_t a[20], uint8_t b[20], uint8_t c[20])
{
  const panel_info_t *p = panel_info();
  const img_hdr_t *o = (const img_hdr_t *)(const void *)if_ptr(SLOT_ADDR(my_slot() ^ 1u));
  uint8_t id[4] = { 0 };
  bool pic = proto_pic_ok(id);
  put16(a + 1, FW_VERSION);
  a[3] = my_slot();
  a[4] = (uint8_t)((trial() ? 1u : 0u) | (pic ? 2u : 0u) | (panel_busy() || drawn.running ? 4u : 0u) | (parts_flash_id() ? 8u : 0u) | (parts_nfc() ? 16u : 0u) | (spare_ok ? 32u : 0u));
  put16(a + 5, batt_mv());
  a[7] = (uint8_t)(int8_t)temperature();
  a[8] = p->error; put16(a + 9, p->refresh_ms); a[11] = drawn.runs;
  put32(a + 12, ms() / 1000u);
  a[16] = (uint8_t)reset_cause; a[17] = state.crashes; a[18] = parts_taps(); a[19] = (uint8_t)g_diag.last_rssi;
  memcpy(b + 1, id, 4); put32(b + 5, state.shown);
  put16(b + 9, parts_flash_id()); b[11] = (uint8_t)(parts_flash_id() >> 16);
  put16(b + 12, p->id); put16(b + 14, p->setting);
  put16(b + 16, o->magic == IMG_MAGIC ? o->version : 0u);
  const batt_load_t *l = batt_load();
  put16(c + 1, listen_get()); c[3] = listen_phase();
  put16(c + 4, l->rest_mv); put16(c + 6, l->min_mv); put16(c + 8, l->mean_mv); put16(c + 10, l->samples);
  c[12] = p->temperature; put16(c + 13, listen_searches());
  memcpy(c + 15, p->flag, 5);
}

// ---- radio while not connected (SESoid) -----------------------------------------------------------------------------------
static uint32_t to_end(RAIL_PacketTimePosition_t pos, uint32_t t, uint32_t total)
{
  switch (pos) {
    case RAIL_PACKET_TIME_AT_PACKET_END: case RAIL_PACKET_TIME_AT_PACKET_END_USED_TOTAL: return t;
    case RAIL_PACKET_TIME_AT_SYNC_END: case RAIL_PACKET_TIME_AT_SYNC_END_USED_TOTAL: return t + total * 8u;
    default: return t + 40u + total * 8u;
  }
}

void sl_rail_util_on_event(RAIL_Handle_t rail, RAIL_Events_t ev)
{
  if (ev & RAIL_EVENT_CAL_NEEDED) cal_needed = 1;
  if (ll_connected()) { ll_on_event(rail, ev); return; }
  if (!(ev & RAIL_EVENT_RX_PACKET_RECEIVED)) return;
  RAIL_RxPacketInfo_t info;
  RAIL_RxPacketHandle_t ph = RAIL_GetRxPacketInfo(rail, RAIL_RX_PACKET_HANDLE_OLDEST_COMPLETE, &info);
  if (ph == RAIL_RX_PACKET_HANDLE_INVALID) return;
  if (info.packetStatus == RAIL_RX_PACKET_READY_SUCCESS && info.packetBytes <= sizeof(rx_buf) && !rx_ready) {
    RAIL_RxPacketDetails_t det;
    RAIL_CopyRxPacket(rx_buf, &info);
    rx_len = info.packetBytes;
    det.timeReceived.timePosition = RAIL_PACKET_TIME_AT_PACKET_END;
    det.timeReceived.totalPacketBytes = (uint16_t)(info.packetBytes + 3u);
    if (RAIL_GetRxPacketDetails(rail, ph, &det) == RAIL_STATUS_NO_ERROR) {
      rx_end = to_end(det.timeReceived.timePosition, det.timeReceived.packetTime, info.packetBytes + 3u);
      g_diag.last_rssi = (uint32_t)(int32_t)det.rssi;
    } else rx_end = RAIL_GetTime();
    rx_ready = 1;
  }
  RAIL_ReleaseRxPacket(rail, ph);
}

static void handle_rx(void)
{
  if (!rx_ready) return;
  if ((rx_buf[0] & 0x0Fu) == 5u && rx_len == 36u && memcmp(&rx_buf[8], addr, 6) == 0) (void)ll_start(rx_buf, rx_end);
  else if ((rx_buf[0] & 0x0Fu) == 3u && rx_len == 14u && memcmp(&rx_buf[8], addr, 6) == 0) (void)listen_searched(ms());      // SCAN_REQ: somebody searches
  rx_ready = 0;
}

static void advertise(void)
{
  static const uint8_t logical[3] = { 37, 38, 39 };
  static const uint16_t phys[3] = { 0, 12, 39 };
  uint8_t p[40], *q = p + 2;
  memcpy(q, addr, 6); q += 6;
  *q++ = 2; *q++ = 1; *q++ = 6;
  *q++ = 9; *q++ = 9; memcpy(q, name, 8); q += 8;                // complete name, 8 characters
  *q++ = 17; *q++ = 7; memcpy(q, att_service_uuid(), 16); q += 16;     // our service: together exactly 31 bytes
  p[0] = 0x40; p[1] = (uint8_t)(q - p - 2);
  uint16_t len = (uint16_t)(q - p);
  for (int i = 0; i < 3 && !ll_connected(); i++) {
    RAIL_Idle(h, RAIL_IDLE_ABORT, true);
    if (cal_needed) { cal_needed = 0; (void)RAIL_Calibrate(h, NULL, RAIL_CAL_ALL_PENDING); }
    (void)RAIL_BLE_ConfigChannelRadioParams(h, ADV_CRC, ADV_AA, logical[i], false);
    if (RAIL_WriteTxFifo(h, p, len, true) != len) return;
    (void)RAIL_StartTx(h, phys[i], RAIL_TX_OPTIONS_DEFAULT, NULL);
    // 376 us of our own packet, then a connection request may start after 150 us and takes 352 us; some margin for the radio's start
    uint32_t t0 = RAIL_GetTime();
    while ((uint32_t)(RAIL_GetTime() - t0) < 1150u && !ll_connected()) handle_rx();
  }
  if (!ll_connected()) RAIL_Idle(h, RAIL_IDLE_ABORT, true);
}

// ---- start --------------------------------------------------------------------------------------------------------------------
static void app_start(void)
{
  memset((void *)&g_diag, 0, sizeof(g_diag));
  reset_cause = EMU->RSTCAUSE;
  EMU->CMD = EMU_CMD_RSTCAUSECLR;
  feed();
  panel_init();
  state_load(&state);
  h = sl_rail_util_get_handle(SL_RAIL_UTIL_HANDLE_INST0);
  ll_init(h);
  (void)RAIL_GetRadioEntropy(h, pool, sizeof(pool));
  (void)RAIL_SetTxPowerDbm(h, TX_DDBM);

  uint32_t eui[2] = { DEVINFO->EUI64L, DEVINFO->EUI64H };
  uint8_t d[32];
  static const char hex[] = "0123456789ABCDEF";
  hmac256(esl_key, (const uint8_t *)"address", 7, (const uint8_t *)eui, 8, d);      // fixed for this label, tells nobody the chip's number
  memcpy(addr, d, 6); addr[5] |= 0xC0u;
  memcpy(name, "ESL-", 4);
  for (int i = 0; i < 4; i++) name[4 + i] = hex[(addr[1 - i / 2] >> (i & 1 ? 0 : 4)) & 15u];

  batt_set_thresholds(2700, 2450);
  if (state.crashes == 0) parts_probe();                         // after a crash: only the essentials
  batt_measure_now(1);
  listen_set(state.interval);
  spare_ok = img_ok(my_slot() ^ 1u);
  if (NOTE == NOTE_QUIET) listen_contact(ms()); else listen_start(ms());
  NOTE = 0;
  next_adv = last_key = ms();
}
const char *app_name(void) { return name; }

static void upkeep(uint32_t now)
{
  uint8_t shown[4];
  if (drawn_poll(&drawn, panel_busy(), panel_info()->error == PE_NONE, shown)) { memcpy(&state.shown, shown, 4); (void)state_save(&state); }
  if (loading) {
    if (!panel_busy()) { batt_load_end(); loading = false; }
    else if (panel_hv() && now - load_at >= 3u && (!ll_connected() || ll_free_us() > 1500u)) { load_at = now; batt_load_sample(); }
  }
  bool quiet = !ll_connected() && !panel_busy();
  if (reboot_due && (int32_t)(now - reboot_at) >= 0 && !panel_busy()) restart_clean();
  uint32_t patience = state.patient ? PATIENT_MS : TRIAL_MS;                      // the second limit also holds when something keeps us busy
  if (trial() && !roll_due && now > (quiet ? patience : 2u * patience)) { roll_due = true; reboot_at = now; }
  if (!trial() && quiet && !reboot_due && !roll_due && (now - last_key > SILENT_MS || now > OLD_MS)) { NOTE = NOTE_QUIET; restart_clean(); }
  if (roll_due && (int32_t)(now - reboot_at) >= 0 && !panel_busy()) {
    state.trial = trial() ? NO_SLOT : my_slot() ^ 1u;           // never confirmed without a contact: the spare may be one that failed
    state.tries = 0; state.patient = 0; state.crashes = 0;
    restart_clean();                                            // saves the state too
  }
  if (!trial() && state.crashes && quiet && now > HEALTHY_MS) { state.crashes = 0; (void)state_save(&state); }
  batt_poll(now / 1000u, quiet);
}

// returns how long the core may rest: 0 not at all, 1..2 light sleep, more: deep sleep for that many ms
static uint32_t app_step(void)
{
  uint32_t now = ms();
  g_diag.heartbeat++;
  feed();
  panel_poll();
  upkeep(now);
  if (ll_connected()) {
    if (!was_connected) { was_connected = true; conn_since = now; }
    ll_poll();
    if (proto_authed()) { (void)parts_authed_seen(true); last_key = now; }
    if (now - conn_since > CONN_MAX) ll_drop();
    else if (now - conn_since > (proto_authed() ? IDLE_AUTH : IDLE_NOAUTH) && proto_idle() && !panel_busy()) ll_drop();
    return 0;
  }
  if (was_connected) { was_connected = false; if (parts_authed_seen(false)) listen_contact(now); next_adv = now; }
  if (parts_tap_taken()) { listen_start(now); next_adv = now; }
  if ((int32_t)(now - next_adv) >= 0) {
    advertise();
    if (ll_connected()) return 0;
    next_adv = now + listen_period(now, trial()) + (RAIL_GetTime() & 7u);      // a few ms of jitter
  }
  if (panel_busy()) return panel_waiting() ? 2u : 0u;
  return listen_rest((int32_t)(next_adv - ms()));
}

int main(void)
{
  sl_system_init();
  sl_power_manager_add_em_requirement(SL_POWER_MANAGER_EM1);
  app_start();
  for (;;) {
    sl_system_process_action();
    uint32_t r = app_step();
    if (r == 0) continue;
    if (sl_sleeptimer_restart_timer_ms(&wake_timer, r, wake_cb, NULL, 0, 0) != SL_STATUS_OK) continue;
    if (r > 2u) sl_power_manager_remove_em_requirement(SL_POWER_MANAGER_EM1);
    sl_power_manager_sleep();
    if (r > 2u) sl_power_manager_add_em_requirement(SL_POWER_MANAGER_EM1);
  }
}
