// SPDX-License-Identifier: GPL-3.0-or-later
// Five pictures in a row, a failed one and a white one, with the real panel driver: is every drawing counted once, and is a picture called "shown" only after it was drawn?
// -DOLD: the counting as it was until 2026-12-23 (upkeep() in app.c). It has to FAIL here the way the real label did: the number stays at 1, "shown" comes too early.
#define main panel_main
#include "panel_test.c"
#undef main
#include "drawn.h"
static uint8_t shown[4]; static int early;
#ifdef OLD
static uint8_t done_seen; static bool show_running;
static uint8_t want[4];
static void begin(bool picture, const uint8_t id[4]) { show_running = picture; memcpy(want, id, 4); }
static bool poll_(void)
{
  const panel_info_t *p = panel_info(); bool r = false;
  if (p->done != done_seen) {
    done_seen = p->done;
    if (show_running && p->error == PE_NONE) { memcpy(shown, want, 4); r = true; }
    show_running = false;
  }
  return r;
}
static uint8_t runs(void) { return done_seen; }
static bool busy(void) { return panel_busy(); }
#else
static drawn_t dr;
static void begin(bool picture, const uint8_t id[4]) { drawn_begin(&dr, picture, id); }
static bool poll_(void) { return drawn_poll(&dr, panel_busy(), panel_info()->error == PE_NONE, shown); }
static uint8_t runs(void) { return dr.runs; }
static bool busy(void) { return dr.running; }
#endif
int main(int argc, char **argv)
{
  FILE *f = fopen(argc > 1 ? argv[1] : "panel_memory.bin", "rb"); int bad = 0;
  if (!f || fread(mem, 1, sizeof mem, f) != sizeof mem) return 1;
  fclose(f); panel_init();
  static const int faults[] = { F_NONE, F_NONE, F_NONE, F_NO_REFRESH, F_NONE, F_STUCK, F_NONE, F_NONE };
  uint8_t last[4] = { 0 };
  for (int k = 0; k < 8; k++) {
    uint8_t id[4] = { (uint8_t)(k + 1), 7, 7, 7 }; bool white = k == 6;
    fault = faults[k]; seq[0] = 0; otp_turn = 0; busy_until = now;
    if (!panel_start(white, 21)) { printf("FAIL start\n"); return 1; }
    begin(!white, id); early = 0; int counted = 0; uint8_t was = runs();
    for (uint32_t g = 0; (panel_busy() || busy()) && g < 9000000u; g++, now += 100) {
      if ((int32_t)(now - busy_until) >= 0 && supply && (gpio.P[2].DOUT & 16u)) gpio.P[0].DIN |= 0x80u; else gpio.P[0].DIN &= ~0x80u;
      panel_poll();
      if (!panel_busy() && !busy() && runs() == was) counted--;                     // idle for whoever asks, but not counted
      bool r = poll_();
      if (r && panel_busy()) early = 1;
    }
    (void)poll_();
    bool good = faults[k] == F_NONE && !white; if (good) memcpy(last, id, 4);
    int no = runs() != k + 1 || early || counted || memcmp(shown, last, 4);
    printf("%s drawing %d%s: number %d, picture %d shown%s\n", no ? "FAIL" : "ok  ", k + 1, white ? " (white)" : good ? "" : " (fails)", runs(), shown[0], early ? " BEFORE it was drawn" : ""); bad |= no;
  }
  return bad;
}
