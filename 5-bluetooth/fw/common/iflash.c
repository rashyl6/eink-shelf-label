// SPDX-License-Identifier: GPL-3.0-or-later
// The chip's own flash (EFR32FG22 MSC). Licence: GPL-3.0-or-later. Register sequence as in Silicon Labs' em_msc.c (Zlib).
// The code runs from the same flash: the core simply waits while a page is erased (about 13 ms) or a word is written.
#include <string.h>
#include "em_device.h"
#include "esl.h"

const uint8_t *if_ptr(uint32_t addr) { return (const uint8_t *)addr; }

static bool wait_done(void)
{
  for (int twice = 0; twice < 2; twice++) {
    uint32_t t = 4000000u, s;
    do { s = MSC->STATUS; if (s & MSC_STATUS_INVADDR) return false; } while ((s & (MSC_STATUS_BUSY | MSC_STATUS_PENDING)) && --t);
    if (!t || (s & (MSC_STATUS_LOCKED | MSC_STATUS_REGLOCK))) return false;
  }
  return true;
}

static void open_msc(void)
{
  CMU->CLKEN1_SET = CMU_CLKEN1_MSC;
  MSC->LOCK = MSC_LOCK_LOCKKEY_UNLOCK;
  MSC->WRITECTRL_SET = MSC_WRITECTRL_WREN;
}
static void close_msc(void)
{
  MSC->WRITECTRL_CLR = MSC_WRITECTRL_WREN;
  MSC->LOCK = MSC_LOCK_LOCKKEY_LOCK;
}

bool if_erase(uint32_t addr)
{
  if ((addr & (FPAGE - 1u)) || addr < STATE_BASE || addr >= FLASH_END) return false;       // never the boot loader
  open_msc();
  MSC->ADDRB = addr;
  MSC->WRITECMD = MSC_WRITECMD_ERASEPAGE;
  bool ok = wait_done();
  close_msc();
  for (uint32_t i = 0; ok && i < FPAGE; i += 4) if (*(const volatile uint32_t *)(addr + i) != 0xFFFFFFFFu) ok = false;
  return ok;
}

bool if_write(uint32_t addr, const uint8_t *data, uint32_t n)
{
  if ((addr & 3u) || (n & 3u) || addr < STATE_BASE || addr + n > FLASH_END) return false;
  bool ok = true;
  open_msc();
  for (uint32_t i = 0; ok && i < n; i += 4) {      // word by word: interrupts (the radio) get their turn in between
    uint32_t w;
    memcpy(&w, data + i, 4);
    MSC->ADDRB = addr + i;
    if (MSC->STATUS & MSC_STATUS_INVADDR) { ok = false; break; }
    MSC->WDATA = w;
    MSC->WRITECMD = MSC_WRITECMD_WRITEEND;
    ok = wait_done();
  }
  close_msc();
  return ok && memcmp((const void *)addr, data, n) == 0;
}

void if_lock(uint32_t addr, uint32_t len)
{
  CMU->CLKEN1_SET = CMU_CLKEN1_MSC;
  MSC->LOCK = MSC_LOCK_LOCKKEY_UNLOCK;
  for (uint32_t p = addr / FPAGE; p < (addr + len) / FPAGE; p++) MSC->PAGELOCK0_SET = 1u << p;
  MSC->LOCK = MSC_LOCK_LOCKKEY_LOCK;
}
