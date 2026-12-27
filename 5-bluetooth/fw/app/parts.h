// SPDX-License-Identifier: GPL-3.0-or-later
// External flash and NFC chip, see parts.c. Licence: GPL-3.0-or-later.
#ifndef PARTS_H
#define PARTS_H
#include <stdint.h>
#include <stdbool.h>
void parts_probe(void);
uint32_t parts_flash_id(void);            // JEDEC number, 0 = no chip
bool parts_nfc(void);
bool parts_tap_taken(void);
uint8_t parts_taps(void);
bool parts_authed_seen(bool now);         // remembers that the connection had a valid code; returns the old value
#endif
