// SPDX-License-Identifier: GPL-3.0-or-later
// Which drawings have finished since the last start, and which picture is on the panel. Used by app.c, tested on the PC by test/drawn_test.c.
// The panel driver wipes its own record (panel_info) at every start of a drawing, so its number can never be used for counting. Licence: GPL-3.0-or-later.
#ifndef DRAWN_H
#define DRAWN_H
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
typedef struct { bool running, picture; uint8_t runs, id[4]; } drawn_t;      // running: started and not yet counted

static inline void drawn_begin(drawn_t *d, bool picture, const uint8_t id[4])      // only after the driver has accepted the order
{
  d->running = true; d->picture = picture;
  memcpy(d->id, id, 4);
}
// Call often. A drawing counts once, when the driver has finished it. true: a stored picture is now really on the panel, its number is in shown.
static inline bool drawn_poll(drawn_t *d, bool busy, bool good, uint8_t shown[4])
{
  if (!d->running || busy) return false;
  d->running = false; d->runs++;
  if (!d->picture || !good) return false;
  memcpy(shown, d->id, 4);
  return true;
}
#endif
