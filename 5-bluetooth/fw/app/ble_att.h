// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Siarhei Besarab (steanlab), from SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff).
// Changed for this label, December 2026, see below.
// L2CAP/ATT server: device name and one private service, from SESoid (steanlab), GPL-3.0-or-later. OpenDisplay and the test commands are removed.
//   service 53455300-0400-4f45-5000-534c49444500, RX ...01 (write), TX ...02 (notify)
#ifndef BLE_ATT_H
#define BLE_ATT_H
#include <stdint.h>
#include <stdbool.h>
void att_reset(void);
void att_rx(const uint8_t *att, uint8_t len);
bool att_notify(const uint8_t *data, uint8_t len);
const uint8_t *att_service_uuid(void);          // 16 bytes, little endian
#endif
