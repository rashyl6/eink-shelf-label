// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-256 and HMAC-SHA-256 (FIPS 180-4, RFC 2104). Licence: GPL-3.0-or-later.
#ifndef SHA256_H
#define SHA256_H
#include <stdint.h>
typedef struct { uint32_t h[8]; uint8_t b[64]; uint32_t n; } sha256_t;
void sha256_init(sha256_t *c);
void sha256_add(sha256_t *c, const uint8_t *p, uint32_t n);
void sha256_end(sha256_t *c, uint8_t out[32]);
void hmac256(const uint8_t key[32], const uint8_t *a, uint32_t na, const uint8_t *b, uint32_t nb, uint8_t out[32]);   // over a || b
#endif
