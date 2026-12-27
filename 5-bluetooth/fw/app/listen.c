// SPDX-License-Identifier: GPL-3.0-or-later
// See listen.h. Licence: GPL-3.0-or-later.
#include "listen.h"
#define TOKENS   6u
#define REFILL   600000u
static uint16_t ds = LISTEN_DEFAULT_DS, searches;
static uint8_t phase, tokens = TOKENS;
static uint32_t since, refill_at;

bool listen_valid(uint32_t v) { return v >= LISTEN_MIN_DS && v <= LISTEN_MAX_DS; }
void listen_set(uint32_t v) { ds = listen_valid(v) ? (uint16_t)v : LISTEN_DEFAULT_DS; }
uint16_t listen_get(void) { return ds; }
uint8_t listen_phase(void) { return phase; }
uint16_t listen_searches(void) { return searches; }

static uint32_t length(void) { return phase == L_START ? 180000u : phase == L_CONTACT ? 120000u : 6000u; }
static void expire(uint32_t now) { if (phase != L_NORMAL && now - since >= length()) phase = L_NORMAL; }

void listen_start(uint32_t now) { phase = L_START; since = now; }
void listen_contact(uint32_t now)
{
  expire(now);
  if (phase == L_START) return;                  // already faster
  phase = L_CONTACT; since = now;
}
bool listen_searched(uint32_t now)
{
  expire(now);
  if (phase != L_NORMAL) return false;
  uint32_t more = (now - refill_at) / REFILL;
  if (tokens + more >= TOKENS) { tokens = TOKENS; refill_at = now; }
  else { tokens = (uint8_t)(tokens + more); refill_at += more * REFILL; }
  if (!tokens) return false;
  tokens--; searches++;
  phase = L_SEARCHED; since = now;
  return true;
}
uint32_t listen_period(uint32_t now, bool trial)
{
  expire(now);
  uint32_t ms = phase == L_START ? 100u : phase == L_CONTACT ? 500u : phase == L_SEARCHED ? 250u : ds * 100u;
  return trial && ms > 2000u ? 2000u : ms;
}
uint32_t listen_rest(int32_t until)
{
  if (until <= 8) return 1u;
  uint32_t r = (uint32_t)until - 3u;             // 3 ms: wake-up and crystal start
  return r > LISTEN_REST_MS ? LISTEN_REST_MS : r;
}
