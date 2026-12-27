// SPDX-License-Identifier: GPL-3.0-or-later
// Parts Copyright (c) 2026 Siarhei Besarab (steanlab): upload scheme after SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff). Changed December 2026.
// Command and upload protocol, see proto.h. Licence: GPL-3.0-or-later. Ring buffer of pages after SESoid's ble_up.c (steanlab).
#include <string.h>
#include "proto.h"
#include "esl.h"
#include "sha256.h"

#define PAGE  256u
#define CHUNK 16u
#define WIN   8u

typedef enum { U_NONE, U_ERASE, U_DATA, U_HASH, U_DONE, U_ERR } ustate_t;
static struct {
  ustate_t st;
  uint8_t  type, slot, req;
  uint32_t base, size, room, next_page, erase_at, hash_at;
  uint16_t mask[WIN];
  uint8_t  buf[WIN][PAGE];
  uint8_t  head[PAGE];                               // firmware: the first page is written last, so half an image can never be started
  uint8_t  mac[16];
  sha256_t sha;
} u;
static uint8_t nonce[16];
static bool have_nonce, authed, status_due;
static uint8_t last_ctr;
static uint32_t wait_since;
static bool waiting;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { wr16(p, v); wr16(p + 2, v >> 16); }
static bool same(const uint8_t *a, const uint8_t *b, uint32_t n) { uint8_t d = 0; while (n--) d |= (uint8_t)(*a++ ^ *b++); return d == 0; }

void proto_reset(void)
{
  memset(&u, 0, sizeof(u));                          // a broken upload is simply forgotten: nothing valid has been replaced
  have_nonce = authed = status_due = waiting = false;
  last_ctr = 0;
}

bool proto_idle(void) { return u.st == U_NONE || u.st == U_DONE || u.st == U_ERR; }
bool proto_authed(void) { return authed; }

// n = length including ctr and mac8
static bool mac8_ok(const uint8_t *v, uint8_t n)
{
  uint8_t h[32];
  if (!have_nonce) return false;
  hmac256(esl_key, nonce, 16, v, n - 8u, h);
  if (!same(h, v + n - 8u, 8) || v[n - 9u] <= last_ctr) return false;
  last_ctr = v[n - 9u];
  authed = true;
  return true;
}

static void answer3(uint8_t op, uint8_t a, uint8_t b) { uint8_t r[3] = { op, a, b }; (void)port_notify(r, 3); }

// Erasing stops the core for about 13 ms. Wait for a gap between two connection events; when the sender chose an interval too short for that,
// go ahead after a while anyway (one missed event does no harm).
static bool gap(uint32_t us)
{
  if (port_free_us() >= us) { waiting = false; return true; }
  uint32_t now = port_now_ms();
  if (!waiting) { waiting = true; wait_since = now; return false; }
  if (now - wait_since < 300u) return false;
  waiting = false;
  return true;
}

static uint16_t need(uint32_t page)
{
  uint32_t left = u.size - page * PAGE;
  return left >= PAGE ? 0xFFFFu : (uint16_t)((1u << ((left + CHUNK - 1u) / CHUNK)) - 1u);
}

static void page_answer(uint32_t page, uint8_t st) { uint8_t r[4] = { 0x92 }; wr16(r + 1, page); r[3] = st; (void)port_notify(r, 4); }

static void begin(const uint8_t *v)
{
  uint8_t type = v[1];
  uint32_t size = rd32(v + 2);
  if (!proto_idle() || port_panel_busy()) { answer3(0x90, P_BUSY, 0); return; }
  if (type == T_PICTURE) {
    if (size != PIC_BYTES) { answer3(0x90, P_BAD, 0); return; }
  } else if (type == T_FIRMWARE) {
    if (size <= IMG_HDR + PAGE || size > SLOT_BYTES || (size & (PAGE - 1u))) { answer3(0x90, P_BAD, 0); return; }
    if (port_trial()) { answer3(0x90, P_DENIED, 0); return; }        // the other slot is our way back: confirm first
  } else { answer3(0x90, P_BAD, 0); return; }
  memset(&u, 0, sizeof(u));
  u.type = type; u.size = size;
  u.slot = type == T_FIRMWARE ? port_slot() ^ 1u : 0;
  u.base = type == T_FIRMWARE ? SLOT_ADDR(u.slot) : PIC_BASE;
  u.room = type == T_FIRMWARE ? SLOT_BYTES : FLASH_END - PIC_BASE;
  u.st = U_ERASE;
  u.erase_at = 0;
}

static void end(void)
{
  uint8_t d[32], m[8], h[32];
  sha256_end(&u.sha, d);
  // nonce || "END" || type || size || digest
  uint8_t msg[8 + 32];
  memcpy(m, "END", 3); m[3] = u.type; wr32(m + 4, u.size);
  memcpy(msg, m, 8); memcpy(msg + 8, d, 32);
  hmac256(esl_key, nonce, 16, msg, sizeof(msg), h);
  uint8_t st = P_OK;
  if (!same(h, u.mac, 16)) st = P_CONTENT;
  else if (u.type == T_FIRMWARE) {
    const img_hdr_t *ih = (const img_hdr_t *)(const void *)u.head;
    if (ih->magic != IMG_MAGIC || ih->base != u.base || ih->size != u.size) st = P_BAD;
    else if (!if_write(u.base, u.head, PAGE) || !port_new_image(u.slot)) st = P_STORE;
  } else {
    uint8_t rec[16];
    wr32(rec, PIC_MAGIC); wr32(rec + 4, PIC_BYTES); memcpy(rec + 8, d, 8);
    if (!if_write(PIC_REC, rec, sizeof(rec))) st = P_STORE;
  }
  u.st = st == P_OK ? U_DONE : U_ERR;
  answer3(0x94, st, u.slot);
}

bool proto_pic_ok(uint8_t id[4])
{
  const uint8_t *r = if_ptr(PIC_REC);
  if (rd32(r) != PIC_MAGIC || rd32(r + 4) != PIC_BYTES) return false;
  memcpy(id, r + 8, 4);
  return true;
}

void proto_rx(const uint8_t *v, uint8_t n)
{
  if (!n) return;
  switch (v[0]) {
    case 0x01: {
      uint8_t r[18] = { 0x81, PROTO_VERSION };
      if (!have_nonce) { port_nonce(nonce); have_nonce = true; }      // one per connection: asking again does not reset the counter
      memcpy(r + 2, nonce, 16);
      (void)port_notify(r, 18);
      break;
    }
    case 0x02:
      status_due = true;
      break;
    case 0x10:
      if (n != 15u) answer3(0x90, P_BAD, 0);
      else if (!mac8_ok(v, n)) answer3(0x90, P_MAC, 0);
      else begin(v);
      break;
    case 0x11: {
      if (u.st != U_DATA || n != 3u + CHUNK) break;
      uint32_t idx = rd16(v + 1), page = idx / 16u;
      if (page < u.next_page || page >= u.next_page + WIN || page * PAGE >= u.size) break;
      memcpy(&u.buf[page % WIN][(idx & 15u) * CHUNK], v + 3, CHUNK);
      u.mask[page % WIN] |= (uint16_t)(1u << (idx & 15u));
      break;
    }
    case 0x12: {
      if (n != 3u) break;
      uint32_t page = rd16(v + 1);
      if (u.st != U_DATA) { if (u.st != U_ERASE) page_answer(page, u.st == U_ERR ? P_STORE : P_BAD); break; }
      if (page < u.next_page) page_answer(page, P_OK);                 // the answer got lost: say it again
      else if (page < u.next_page + WIN && page * PAGE < u.size) u.req |= (uint8_t)(1u << (page % WIN));
      break;
    }
    case 0x13:
      if (n != 17u) { answer3(0x94, P_BAD, 0); break; }
      if (u.st == U_HASH) break;
      if (u.st != U_DATA) { answer3(0x94, u.st == U_DONE ? P_OK : P_BAD, u.slot); break; }
      if (u.next_page * PAGE < u.size) { answer3(0x94, P_MISSING, 0); break; }
      memcpy(u.mac, v + 1, 16);
      sha256_init(&u.sha);
      u.hash_at = 0;
      u.st = U_HASH;
      break;
    case 0x20:
      if (n != 15u) answer3(0xA0, 0, P_BAD);
      else if (!mac8_ok(v, n)) answer3(0xA0, v[1], P_MAC);
      else if (!proto_idle()) answer3(0xA0, v[1], P_BUSY);
      else answer3(0xA0, v[1], port_command(v[1], rd32(v + 2)));
      break;
    default:
      break;
  }
}

void proto_poll(void)
{
  if (status_due) {
    uint8_t a[20] = { 0x82 }, b[20] = { 0x83 }, c[20] = { 0x84 };
    port_status(a, b, c);
    if (port_notify(a, 20)) { (void)port_notify(b, 20); (void)port_notify(c, 20); }
    status_due = false;
  }
  if (u.st == U_ERASE) {
    if (!gap(17000u)) return;
    if (!if_erase(u.base + u.erase_at)) { u.st = U_ERR; answer3(0x90, P_STORE, 0); return; }
    u.erase_at += FPAGE;
    if (u.erase_at >= u.room) { u.st = U_DATA; answer3(0x90, P_OK, u.slot); }
    return;
  }
  if (u.st == U_DATA) {
    uint32_t page = u.next_page, s = page % WIN;
    if (page * PAGE >= u.size || !(u.req & (1u << s))) return;
    if ((u.mask[s] & need(page)) != need(page)) {
      uint8_t r[5] = { 0x93 };
      wr16(r + 1, page); wr16(r + 3, u.mask[s]);
      u.req &= (uint8_t)~(1u << s);
      (void)port_notify(r, 5);
      return;
    }
    if (!gap(2500u)) return;
    uint32_t left = u.size - page * PAGE;
    if (left < PAGE) memset(&u.buf[s][left], 0xFF, PAGE - left);
    if (u.type == T_FIRMWARE && page == 0) memcpy(u.head, u.buf[s], PAGE);
    else if (!if_write(u.base + page * PAGE, u.buf[s], PAGE)) { u.st = U_ERR; page_answer(page, P_STORE); return; }
    u.mask[s] = 0;
    u.req &= (uint8_t)~(1u << s);
    u.next_page++;
    page_answer(page, P_OK);
    return;
  }
  if (u.st == U_HASH) {                              // the content as it really is in the flash, 1 KB at a time (about 2 ms)
    if (!gap(3500u)) return;
    uint32_t n = u.size - u.hash_at;
    if (n > 1024u) n = 1024u;
    if (u.type == T_FIRMWARE && u.hash_at == 0) { sha256_add(&u.sha, u.head, PAGE); sha256_add(&u.sha, if_ptr(u.base + PAGE), n - PAGE); }
    else sha256_add(&u.sha, if_ptr(u.base + u.hash_at), n);
    u.hash_at += n;
    if (u.hash_at >= u.size) end();
  }
}
