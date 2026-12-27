// SPDX-License-Identifier: GPL-3.0-or-later
// Parts Copyright (c) 2026 Siarhei Besarab (steanlab): pins and parts after SESoid, https://github.com/steanlab/gecko-slide (commit 84104ff). Changed December 2026.
// Parts that may or may not be fitted: external flash and NFC chip. Asked at every start, nothing is assumed. Licence: GPL-3.0-or-later.
// Pins from SESoid's docs/HARDWARE.md (5.9" GU510): flash CS PA5, CLK PA0, MOSI PB0, MISO PA4; NFC supply PC5, SDA PD2, SCL PD3, field detect PA8.
#include "em_device.h"
#include "rail.h"
#include "parts.h"
#include "proto.h"

static uint32_t flash_id;
static bool nfc_there, fd_on, auth_seen;
static volatile bool tap_irq;
static uint8_t taps, low_checks;

static void mode(int port, int pin, uint32_t m)
{
  volatile uint32_t *r = pin < 8 ? &GPIO->P[port].MODEL : &GPIO->P[port].MODEH;
  *r = (*r & ~(0xFu << ((pin & 7) * 4))) | (m << ((pin & 7) * 4));
}
static void put(int port, int pin, uint32_t v) { if (v) GPIO->P_SET[port].DOUT = 1u << pin; else GPIO->P_CLR[port].DOUT = 1u << pin; }
static uint32_t get(int port, int pin) { return (GPIO->P[port].DIN >> pin) & 1u; }
static void us(uint32_t n) { uint32_t t = RAIL_GetTime(); while ((uint32_t)(RAIL_GetTime() - t) < n) { } }

// ---- external flash: read its ID, then deep power-down (about 1 uA instead of 20)
static uint32_t spi(uint32_t b)
{
  uint32_t v = 0;
  for (int k = 7; k >= 0; k--) { put(1, 0, (b >> k) & 1u); us(1); put(0, 0, 1); v = v << 1 | get(0, 4); us(1); put(0, 0, 0); }
  return v;
}
static uint32_t read_id(void)
{
  uint32_t v = 0;
  put(0, 5, 0); (void)spi(0x9F);
  for (int i = 0; i < 3; i++) v = v << 8 | spi(0);
  put(0, 5, 1);
  return v;
}
static void flash_probe(void)
{
  put(0, 5, 1); put(0, 0, 0); put(1, 0, 0);
  mode(0, 5, 4); mode(0, 0, 4); mode(1, 0, 4);
  put(0, 4, 0); mode(0, 4, 2);                                  // MISO with pull-down: an empty footprint reads 000000
  us(50);
  put(0, 5, 0); (void)spi(0xAB); put(0, 5, 1); us(100);           // wake it
  uint32_t a = read_id(), b = read_id();
  flash_id = (a == b && a != 0u && a != 0xFFFFFFu) ? a : 0u;
  if (flash_id) { put(0, 5, 0); (void)spi(0xB9); put(0, 5, 1); }  // sleep; chip select stays high
  else { mode(0, 5, 0); mode(0, 0, 0); mode(1, 0, 0); mode(0, 4, 0); }
}

// ---- NFC chip: does anything answer at I2C address 0x55?
static void line(int pin, uint32_t v) { if (v) { put(3, pin, 1); mode(3, pin, 2); } else { put(3, pin, 0); mode(3, pin, 4); } us(10); }
static void nfc_probe(void)
{
  put(2, 5, 1); mode(2, 5, 4);
  line(2, 1); line(3, 1);
  us(8000);
  if (get(3, 2) && get(3, 3)) {
    line(2, 0); line(3, 0);
    for (int k = 7; k >= 0; k--) { line(2, (0xAAu >> k) & 1u); line(3, 1); line(3, 0); }
    line(2, 1); line(3, 1);
    nfc_there = get(3, 2) == 0;
    line(3, 0); line(2, 0); line(3, 1); line(2, 1);
  }
  mode(3, 2, 0); mode(3, 3, 0);
  put(2, 5, 0); mode(2, 5, 0);
  if (!nfc_there) return;
  // field detect: open drain, low while a phone is there. It also wakes the core from deep sleep (port A).
  put(0, 8, 1); mode(0, 8, 2); us(200);
  if (!get(0, 8)) { mode(0, 8, 0); return; }                      // stuck low: not usable
  GPIO->EXTIPSELH = GPIO->EXTIPSELH & ~0xFu;                       // interrupt 8 = port A, pin 8
  GPIO->EXTIPINSELH = GPIO->EXTIPINSELH & ~0xFu;
  GPIO->EXTIFALL_SET = 1u << 8;
  GPIO->IF_CLR = 1u << 8;
  GPIO->IEN_SET = 1u << 8;
  NVIC_ClearPendingIRQ(GPIO_EVEN_IRQn);
  NVIC_EnableIRQ(GPIO_EVEN_IRQn);
  fd_on = true;
}
void GPIO_EVEN_IRQHandler(void) { GPIO->IEN_CLR = 1u << 8; GPIO->IF_CLR = 1u << 8; tap_irq = true; }

void parts_probe(void) { flash_probe(); nfc_probe(); }

bool parts_tap_taken(void)                                      // called at every round of the main loop
{
  if (!fd_on) return false;
  if (tap_irq) { tap_irq = false; taps++; low_checks = 0; return true; }
  if (!(GPIO->IEN & (1u << 8))) {                               // wait until the phone is gone before the next tap counts
    if (get(0, 8)) { GPIO->IF_CLR = 1u << 8; GPIO->IEN_SET = 1u << 8; }
    else if (++low_checks == 255u) { mode(0, 8, 0); fd_on = false; }      // low for ever: give up instead of feeding the pull-up
  }
  return false;
}
uint32_t parts_flash_id(void) { return flash_id; }
bool parts_nfc(void) { return nfc_there; }
uint8_t parts_taps(void) { return taps; }
bool parts_authed_seen(bool now) { bool v = auth_seen; auth_seen = now; return v; }
