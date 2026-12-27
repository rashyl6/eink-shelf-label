// SPDX-License-Identifier: GPL-3.0-or-later
// Parts Copyright (c) 2026 Siarhei Besarab (steanlab): upload scheme after SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff). Changed December 2026.
// Command and upload protocol of the label. Licence: GPL-3.0-or-later. The chunk/page scheme follows SESoid's ble_up.c.
//
// Everything that changes something carries a code made with the label's 32 byte key (HMAC-SHA-256). The nonce is new for every
// connection and ctr has to rise, so nothing that was overheard can be used again.
//   mac8  = first 8 bytes of HMAC(key, nonce || the message without the code)
//   mac16 = first 16 bytes of HMAC(key, nonce || "END" || type || size(4) || SHA256(content))
//
// Sender -> label (little endian)
//   01                                HELLO    answer 81 protocol nonce(16)
//   02                                STATUS   answers 82 ..., 83 ..., 84 ... (see port_status)
//   10 type size(4) ctr mac8          BEGIN    type 1 picture, 2 firmware; erases, then answer 90 status slot
//   11 idx(2) data(16)                CHUNK    may be repeated
//   12 page(2)                        PAGE     answer 92 page(2) status, or 93 page(2) mask(2): chunks that arrived
//   13 mac16                          END      checks the content as it is in the flash, then answer 94 status
//   20 cmd arg(4) ctr mac8            COMMAND  answer A0 cmd status
//                                              cmd 7: listening interval, arg in 0.1 s, 10..150, 0 = default; anything else is refused
// status: 0 ok, 1 bad request, 2 wrong code, 3 busy, 4 storage error, 5 not allowed now, 6 pages missing, 7 content wrong
#ifndef PROTO_H
#define PROTO_H
#include <stdint.h>
#include <stdbool.h>

#define PROTO_VERSION 1u
enum { T_PICTURE = 1, T_FIRMWARE = 2 };
enum { P_OK, P_BAD, P_MAC, P_BUSY, P_STORE, P_DENIED, P_MISSING, P_CONTENT };
enum { C_SHOW = 1, C_CONFIRM = 2, C_REBOOT = 3, C_ROLLBACK = 4, C_WHITE = 5, C_HANG = 6, C_INTERVAL = 7 };

void proto_reset(void);                              // new connection / connection ended
void proto_rx(const uint8_t *v, uint8_t n);          // a write from the sender
void proto_poll(void);
bool proto_idle(void);
bool proto_authed(void);                             // a message with a correct code came in on this connection
bool proto_pic_ok(uint8_t id[4]);                    // a complete picture is stored; id = start of its hash

// ---- provided by the application (or the host test)
extern const uint8_t esl_key[32];
bool port_notify(const uint8_t *d, uint8_t n);
uint32_t port_free_us(void);                         // radio-free time left
uint32_t port_now_ms(void);
void port_nonce(uint8_t out[16]);
uint8_t port_slot(void);                             // the slot we run from
bool port_trial(void);                               // we are not confirmed yet
bool port_panel_busy(void);
uint8_t port_command(uint8_t cmd, uint32_t arg);     // status
bool port_new_image(uint8_t slot);                   // mark as trial
void port_status(uint8_t a[20], uint8_t b[20], uint8_t c[20]);      // from byte 1 on
#endif
