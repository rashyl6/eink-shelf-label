// SPDX-License-Identifier: GPL-3.0-or-later
// Panel driver, see panel.c. Licence: GPL-3.0-or-later.
#ifndef PANEL_H
#define PANEL_H
#include <stdint.h>
#include <stdbool.h>
enum { PE_NONE, PE_READY, PE_ID, PE_OTP, PE_SETTING, PE_SOFT, PE_PON, PE_NOREFRESH, PE_REFRESH, PE_POFF, PE_TEMP };
typedef struct { uint16_t id, setting, refresh_ms; uint8_t error, temperature, done, flag[5]; } panel_info_t;     // flag: the panel's status answers, only for the log
                                                                                                  // done counts finished runs since the last start
void panel_init(void);
bool panel_start(bool all_white, int celsius);        // the stored picture, or plain white
void panel_poll(void);
bool panel_busy(void);
bool panel_hv(void);                                 // the converter runs: the battery is under load
bool panel_waiting(void);                            // nothing to do for a few ms: the core may rest
const panel_info_t *panel_info(void);
bool proto_picture(uint8_t id[4]);                   // = proto_pic_ok
#endif
