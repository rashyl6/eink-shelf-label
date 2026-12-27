// SPDX-License-Identifier: GPL-3.0-or-later
// Label firmware (4.37" black/white/red, EFR32FG22, 256 KB flash). Licence: GPL-3.0-or-later.
// Memory map, image header, state log and boot decision, shared by the boot loader, the application and the host tests.
//
//   0x00000  8 KB   boot loader        written over the wires only, locked by itself at every start
//   0x02000 16 KB   state log          two pages used in turn
//   0x06000 104 KB  firmware slot A
//   0x20000 104 KB  firmware slot B    an update always goes to the slot that is NOT running
//   0x3A000 24 KB   picture            black plane, red plane, then a record that is written last
#ifndef ESL_H
#define ESL_H
#include <stdint.h>
#include <stdbool.h>

#define FPAGE        0x2000u
#define STATE_BASE   0x02000u
#define SLOT_BYTES   0x1A000u
#define SLOT_ADDR(s) ((s) ? 0x20000u : 0x06000u)
#define PIC_BASE     0x3A000u
#define PIC_BYTES    21120u              // 2 planes x 480 lines x 22 bytes
#define PIC_REC      (PIC_BASE + 0x5400u)
#define FLASH_END    0x40000u
#define IMG_HDR      0x200u              // the vector table follows, aligned to 512 bytes
#define IMG_MAGIC    0x314C5345u         // "ESL1"
#define PIC_MAGIC    0x31434950u         // "PIC1"
#define NO_SLOT      0xFFu

typedef struct { uint32_t magic, size, version, base; uint8_t sha[32]; } img_hdr_t;   // size includes the header; sha covers [IMG_HDR, size)

#define TRIAL_BOOTS  3u                  // starts an unconfirmed image gets
#define CRASH_LIMIT  5u                  // crashes in a row before the other slot is used

typedef struct {
  uint32_t seq;
  uint8_t  confirmed;                    // slot that is known to be good
  uint8_t  trial;                        // new image waiting for its confirmation over Bluetooth, NO_SLOT = none
  uint8_t  tries;                        // starts it has had
  uint8_t  crashes;                      // crashes in a row of the confirmed image
  uint32_t shown;                        // first 4 bytes of the hash of the picture on the panel
  uint16_t interval;                     // listening interval in 0.1 s, 0 = default (listen.h); the boot loader does not look at it
  uint16_t patient;                      // 1: the trial began after crashes, nobody is waiting to confirm it: it gets a day instead of 10 minutes
  uint32_t clean;                        // 1: written by the application right before a restart it wants itself; boot_decide() takes it back at the next start.
                                         // MARK alone is not enough: on the label a wanted restart was counted as a crash (2026-12-23)
  uint32_t spare[2];                     // 0. For later settings: the boot loader cannot be updated by radio, so the size has to stay 32
  uint32_t crc;
} state_t;
_Static_assert(sizeof(state_t) == 32, "the boot loader on the label fixes this size");

// ---- the word that survives a reset (top of the RAM, not used by the linker scripts)
#define MARK_ADDR    0x20007FF0u
#define MARK_CLEAN   0x434C4E21u         // the application asked for this reset
#define MARK_FAULT   0x464C5421u         // written by the fault handler
#define NOTE_ADDR    0x20007FF4u         // the application's own note to itself
#define NOTE_QUIET   0x51554954u         // a precautionary restart: no need for the fastest rhythm
#define DOOR_MS      2000u               // awake after every reset, see boot.c

// ---- iflash.c (or the host test)
const uint8_t *if_ptr(uint32_t addr);
bool if_erase(uint32_t addr);                                            // one 8 KB page
bool if_write(uint32_t addr, const uint8_t *data, uint32_t n);          // multiples of 4 bytes, read back
void if_lock(uint32_t addr, uint32_t len);                               // no erase or write there until the next reset

// ---- state.c
void state_load(state_t *s);
bool state_save(state_t *s);                                             // gives it the next number
bool img_ok(uint8_t slot);                                              // header and hash
uint8_t boot_decide(state_t *s, bool crashed, bool ok_a, bool ok_b);     // slot to start, NO_SLOT = nothing usable

#endif
