// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 and HMAC-SHA-256. Licence: GPL-3.0-or-later.
#include <string.h>
#include "sha256.h"

static const uint32_t K[64] = {
  0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
  0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
  0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
  0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };

static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static void block(sha256_t *c, const uint8_t *p)
{
  uint32_t w[16], v[8];
  for (int i = 0; i < 16; i++, p += 4) w[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
  memcpy(v, c->h, 32);
  for (int i = 0; i < 64; i++) {
    if (i >= 16) {
      uint32_t x = w[(i + 1) & 15], y = w[(i + 14) & 15];
      w[i & 15] += (ror(x, 7) ^ ror(x, 18) ^ x >> 3) + w[(i + 9) & 15] + (ror(y, 17) ^ ror(y, 19) ^ y >> 10);
    }
    uint32_t t1 = v[7] + (ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i & 15];
    uint32_t t2 = (ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
    v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
  }
  for (int i = 0; i < 8; i++) c->h[i] += v[i];
}

void sha256_init(sha256_t *c)
{
  static const uint32_t h0[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
  memcpy(c->h, h0, 32); c->n = 0;
}

void sha256_add(sha256_t *c, const uint8_t *p, uint32_t n)
{
  while (n) {
    uint32_t at = c->n & 63u, k = 64u - at;
    if (k > n) k = n;
    if (k == 64u) block(c, p);
    else { memcpy(c->b + at, p, k); if (at + k == 64u) block(c, c->b); }
    c->n += k; p += k; n -= k;
  }
}

void sha256_end(sha256_t *c, uint8_t out[32])
{
  uint32_t bits = c->n * 8u;                       // messages below 512 MB
  uint8_t z[72] = { 0x80 };
  uint32_t pad = ((c->n & 63u) < 56u ? 56u : 120u) - (c->n & 63u);
  z[pad + 4] = (uint8_t)(bits >> 24); z[pad + 5] = (uint8_t)(bits >> 16); z[pad + 6] = (uint8_t)(bits >> 8); z[pad + 7] = (uint8_t)bits;
  sha256_add(c, z, pad + 8u);
  for (int i = 0; i < 32; i++) out[i] = (uint8_t)(c->h[i >> 2] >> (24 - 8 * (i & 3)));
}

void hmac256(const uint8_t key[32], const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb, uint8_t out[32])
{
  sha256_t c;
  uint8_t k[64];
  for (int i = 0; i < 64; i++) k[i] = (uint8_t)((i < 32 ? key[i] : 0u) ^ 0x36u);
  sha256_init(&c); sha256_add(&c, k, 64); sha256_add(&c, a, na); sha256_add(&c, b, nb); sha256_end(&c, out);
  for (int i = 0; i < 64; i++) k[i] ^= 0x36u ^ 0x5Cu;
  sha256_init(&c); sha256_add(&c, k, 64); sha256_add(&c, out, 32); sha256_end(&c, out);
}
