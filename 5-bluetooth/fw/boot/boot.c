// SPDX-License-Identifier: GPL-3.0-or-later
// Boot loader: chooses the firmware slot and starts it. No radio, no external flash, nothing to configure. Licence: GPL-3.0-or-later.
//  1. panel supply off, watchdog on (16 s): from here on every hang ends in a reset and a new decision
//     then 2 s awake with everything unlocked, so that the wires always get in (door)
//  2. count crashes and trial starts in the state log, choose the slot (common/state.c)
//  3. lock this boot loader and the chosen slot against erase and write until the next reset
//  4. start the image
// Uses the secure register addresses: the chip starts in the secure state; the application's SystemInit() opens the rest.
#include <string.h>
#include "em_device.h"
#include "esl.h"

extern uint32_t _sbss, _ebss, _sdata, _edata, _ldata;
#define MARK (*(volatile uint32_t *)MARK_ADDR)

static void panel_supply_off(void)                 // PC6 high = off; the converter must not stay on after a crash
{
  CMU->CLKEN0_SET = CMU_CLKEN0_GPIO;
  GPIO->P_SET[2].DOUT = 1u << 6;
  GPIO->P[2].MODEL = (GPIO->P[2].MODEL & ~(0xFu << 24)) | (4u << 24);
}

static void watchdog(void)
{
  CMU->CLKEN0_SET = CMU_CLKEN0_WDOG0;
  CMU->WDOG0CLKCTRL = CMU_WDOG0CLKCTRL_CLKSEL_ULFRCO;               // the 1 kHz oscillator: needs no crystal
  WDOG0->CFG = (11u << _WDOG_CFG_PERSEL_SHIFT) | WDOG_CFG_EM2RUN;   // 16 s, also while the label sleeps
  WDOG0->EN = WDOG_EN_EN;
}

// The door for the wires: 2 s awake after EVERY reset, before anything is locked or started. Whatever the program does later (deep sleep, debug pins used
// for something else, a crash loop), a reset pulse followed by a stop request within 2 s always gets in, and all of the flash can be written again.
static void door(void)
{
  SysTick->LOAD = 19000u - 1u;                      // 19 MHz after every reset: 1 ms
  SysTick->VAL = 0;
  SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
  for (uint32_t ms = 0, guard = 0; ms < DOOR_MS && guard < 12000000u; guard++) if (SysTick->CTRL & SysTick_CTRL_COUNTFLAG_Msk) ms++;
  SysTick->CTRL = 0;
}

static void start(uint8_t slot)
{
  const uint32_t *v = (const uint32_t *)(SLOT_ADDR(slot) + IMG_HDR);
  SCB->VTOR = (uint32_t)v;
  __DSB(); __ISB();
  __enable_irq();                                  // boot_reset() switched them off; nothing is enabled in the NVIC yet
  __set_MSP(v[0]);
  ((void (*)(void))v[1])();
}

__attribute__((noreturn, used)) void boot_main(void)
{
  memcpy(&_sdata, &_ldata, (size_t)((uint8_t *)&_edata - (uint8_t *)&_sdata));
  memset(&_sbss, 0, (size_t)((uint8_t *)&_ebss - (uint8_t *)&_sbss));
  panel_supply_off();
  watchdog();
  door();

  uint32_t cause = EMU->RSTCAUSE, mark = MARK;     // the application reads and clears the cause itself
  MARK = 0;
  bool power = (cause & (EMU_RSTCAUSE_POR | EMU_RSTCAUSE_PIN)) != 0;
  bool crashed = !power && ((cause & (EMU_RSTCAUSE_WDOG0 | EMU_RSTCAUSE_LOCKUP)) || mark == MARK_FAULT || ((cause & EMU_RSTCAUSE_SYSREQ) && mark != MARK_CLEAN));

  state_t s, old;
  state_load(&s);
  old = s;
  uint8_t slot = boot_decide(&s, crashed, img_ok(0), img_ok(1));
  if (memcmp(&s, &old, sizeof(s)) != 0) (void)state_save(&s);
  if (slot != NO_SLOT) {
    if_lock(0, STATE_BASE);
    if_lock(SLOT_ADDR(slot), SLOT_BYTES);
    WDOG0->CMD = WDOG_CMD_CLEAR;
    start(slot);
  }
  for (;;) __WFI();                                // no usable image: the watchdog restarts us every 16 s and the wires always work
}

__attribute__((naked, used)) void boot_reset(void) { __asm volatile("cpsid i\n b boot_main"); }
__attribute__((used)) void boot_fault(void) { for (;;) { } }        // the watchdog resets

__attribute__((section(".vectors"), used)) void *const boot_vectors[16] = {
  (void *)0x20007FE0, boot_reset, boot_fault, boot_fault, boot_fault, boot_fault, boot_fault, boot_fault,
  boot_fault, boot_fault, boot_fault, boot_fault, boot_fault, boot_fault, boot_fault, boot_fault };
