// SPDX-License-Identifier: GPL-3.0-or-later
// State log and boot decision, see esl.h. Licence: GPL-3.0-or-later.
#include <string.h>
#include "esl.h"
#include "sha256.h"

#define RECS (FPAGE / sizeof(state_t))

static uint32_t crc32(const uint8_t *p, uint32_t n)
{
  uint32_t c = 0xFFFFFFFFu;
  while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
  return ~c;
}

static const state_t *rec(uint32_t page, uint32_t i) { return (const state_t *)(const void *)if_ptr(STATE_BASE + page * FPAGE + i * sizeof(state_t)); }
static bool rec_ok(const state_t *r) { return r->crc == crc32((const uint8_t *)r, sizeof(state_t) - 4u) && r->confirmed <= 1u; }
static bool blank(const void *p, uint32_t n) { const uint8_t *b = p; while (n--) if (*b++ != 0xFFu) return false; return true; }

// the newest valid record; its place in *pg / *idx (idx = RECS: none)
static bool newest(state_t *s, uint32_t *pg, uint32_t *idx)
{
  bool have = false;
  *pg = 0; *idx = RECS;
  for (uint32_t p = 0; p < 2; p++) for (uint32_t i = 0; i < RECS; i++) {
    const state_t *r = rec(p, i);
    if (!rec_ok(r)) continue;
    if (!have || (int32_t)(r->seq - s->seq) > 0) { *s = *r; *pg = p; *idx = i; have = true; }
  }
  return have;
}

void state_load(state_t *s)
{
  uint32_t p, i;
  if (newest(s, &p, &i)) return;
  memset(s, 0, sizeof(*s));                       // first start: slot A
  s->trial = NO_SLOT;
}

bool state_save(state_t *s)
{
  state_t old;
  uint32_t p, i;
  bool have = newest(&old, &p, &i);
  s->seq = have ? old.seq + 1u : 1u;
  s->crc = crc32((const uint8_t *)s, sizeof(state_t) - 4u);
  for (int turn = 0; turn < 2; turn++) {
    if (have) for (i = i + 1u; i < RECS; i++) {    // the next blank place in the same page (a torn record is skipped)
      if (!blank(rec(p, i), sizeof(state_t))) continue;
      if (if_write(STATE_BASE + p * FPAGE + i * sizeof(state_t), (const uint8_t *)s, sizeof(state_t))) return true;
    }
    // page full, or nothing there yet: start the other page. The old page keeps the last good record until the new one is written.
    p = have ? p ^ 1u : 0u;
    if (!if_erase(STATE_BASE + p * FPAGE)) return false;
    if (if_write(STATE_BASE + p * FPAGE, (const uint8_t *)s, sizeof(state_t))) return true;
    have = true; i = 0;
  }
  return false;
}

bool img_ok(uint8_t slot)
{
  const uint8_t *b = if_ptr(SLOT_ADDR(slot));
  const img_hdr_t *h = (const img_hdr_t *)(const void *)b;
  if (h->magic != IMG_MAGIC || h->base != SLOT_ADDR(slot) || h->size <= IMG_HDR + 256u || h->size > SLOT_BYTES) return false;
  uint8_t d[32];
  sha256_t c;
  sha256_init(&c);
  sha256_add(&c, b + IMG_HDR, h->size - IMG_HDR);
  sha256_end(&c, d);
  return memcmp(d, h->sha, 32) == 0;
}

// One decision per start. The caller saves *s when it changed.
uint8_t boot_decide(state_t *s, bool crashed, bool ok_a, bool ok_b)
{
  bool ok[2] = { ok_a, ok_b };
  if (s->clean == 1u) crashed = false;                                                // asked for by the application. Good for one start only
  s->clean = 0;
  if (s->trial <= 1u) {
    if (ok[s->trial] && s->tries < TRIAL_BOOTS) { s->tries++; return s->trial; }     // a crash of the new image only uses up its starts
    s->trial = NO_SLOT; s->tries = 0; s->crashes = 0; s->patient = 0;                 // no confirmation came: back to the known good one
    crashed = false;
  } else s->trial = NO_SLOT;
  uint8_t other = s->confirmed ^ 1u;
  if (crashed && s->crashes < 255u) s->crashes++;
  if (!ok[s->confirmed]) {
    if (!ok[other]) return NO_SLOT;
    s->confirmed = other; s->crashes = 0;                                             // nothing to choose from
  } else if (ok[other] && s->crashes >= CRASH_LIMIT) {
    // Only on trial, with more time: the other image may be one that failed its own trial (its radio may not work), so it must not become the known good one by itself
    s->trial = other; s->tries = 1; s->crashes = 0; s->patient = 1;
    return other;
  }
  return s->confirmed;
}
