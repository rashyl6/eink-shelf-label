// SPDX-License-Identifier: GPL-3.0-or-later
// Parts Copyright (c) 2026 Siarhei Besarab (steanlab): cut down from SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff). Changed December 2026.
// Chip temperature in tenths of a degree (app.c).
#ifndef BLE_SYS_H
#define BLE_SYS_H
#include <stdint.h>
#define SYS_TEMP_NA ((int16_t)-32768)
int16_t sys_temp_dc(void);
#endif
