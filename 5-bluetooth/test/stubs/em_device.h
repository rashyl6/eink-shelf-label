// SPDX-License-Identifier: GPL-3.0-or-later
// Only what panel.c touches, for the PC test.
#ifndef STUB_EM_H
#define STUB_EM_H
#include <stdint.h>
#include <stdbool.h>
typedef struct { struct { uint32_t MODEL, MODEH, DOUT, DIN; } P[4]; } GPIO_T;
typedef struct { uint32_t CLKEN0_SET; } CMU_T;
extern GPIO_T gpio; extern CMU_T cmu;
#define GPIO (&gpio)
#define CMU (&cmu)
#define CMU_CLKEN0_GPIO 1u
void __NOP(void);
#endif
