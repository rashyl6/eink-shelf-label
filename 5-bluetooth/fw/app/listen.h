// SPDX-License-Identifier: GPL-3.0-or-later
// How often the label can be reached. No hardware in here: tested on the PC. Licence: GPL-3.0-or-later.
//   after a start or a tap       every 0.1 s for 3 minutes
//   after a contact with the key every 0.5 s for 2 minutes
//   somebody searches for us     every 0.25 s for 6 s, so that the connection follows quickly; anybody can cause this: at most 6 times, then once per 10 minutes
//   otherwise                    the setting, 1 to 15 s, 10 s unless changed. Anything else counts as 10 s when it is read back, and is refused when it is set.
// Why 15 s at most: Linux gives up a connection when it hears nothing for 20 s, and the watchdog bites after 16 s.
#ifndef LISTEN_H
#define LISTEN_H
#include <stdint.h>
#include <stdbool.h>
#define LISTEN_DEFAULT_DS 100u           // in 0.1 s
#define LISTEN_MIN_DS     10u
#define LISTEN_MAX_DS     150u
#define LISTEN_REST_MS    8000u          // never sleep longer in one piece: the watchdog wants to be fed
enum { L_NORMAL, L_START, L_CONTACT, L_SEARCHED };
bool listen_valid(uint32_t ds);
void listen_set(uint32_t ds);
uint16_t listen_get(void);
void listen_start(uint32_t now);
void listen_contact(uint32_t now);
bool listen_searched(uint32_t now);                   // true: the faster rhythm has begun
uint32_t listen_period(uint32_t now, bool trial);     // ms until the next advertisement; a version on trial never waits longer than 2 s
uint8_t listen_phase(void);
uint16_t listen_searches(void);
uint32_t listen_rest(int32_t until_next);             // ms the core may sleep now
#endif
