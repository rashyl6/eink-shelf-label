// SPDX-License-Identifier: GPL-3.0-or-later
// The same writer as main.cpp, controlled over the USB cable instead of Wi-Fi (board version 60). The radio is never switched on, so the image,
// which contains the label's key, never travels through the air. Used by usb_job.py. Only built in the environment "usb"; that one leaves main.cpp out.
// D3=GPIO5 SWCLK (yellow), D1=GPIO3 SWDIO (red), D2=GPIO4 (dot 7) only an input, D4=GPIO6 RESET (brown), open drain.
#ifdef USB_ONLY
#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_mac.h>
#include <esp_ota_ops.h>
#include <esp_random.h>
#include "usblink.h"
#include "../gen/image.h"

#ifndef BOARD_MAC
#define BOARD_MAC ""
#endif

static const int PIN_CLK = 5, PIN_DIO = 3, PIN_RST = 6;

struct EspHal {                          // unchanged from main.cpp
  int halfUs = 5;
  void drive(int p, bool l) { gpio_set_level((gpio_num_t)p, l); gpio_set_direction((gpio_num_t)p, GPIO_MODE_OUTPUT); }
  void release(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_FLOATING); }
  void pullup(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLUP_ONLY); }
  bool read(int p) { return gpio_get_level((gpio_num_t)p); }
  void half() { delayMicroseconds(halfUs); }
  void setHalf(int us) { halfUs = us; }
  void ms(int n) { delay(n); }
  void resetLow() { gpio_set_level((gpio_num_t)PIN_RST, 0); gpio_set_direction((gpio_num_t)PIN_RST, GPIO_MODE_OUTPUT_OD); }
  void resetRelease() { gpio_set_level((gpio_num_t)PIN_RST, 1); gpio_set_direction((gpio_num_t)PIN_RST, GPIO_MODE_INPUT); }
} hal;

struct UsbPort {
  int get() { return Serial.available() ? Serial.read() : -1; }
  void put(const char *s) { Serial.write((const uint8_t *)s, strlen(s)); }     // waits at most 100 ms when nobody reads
  uint32_t now() { return millis(); }
} port;
UsbLink<UsbPort> *usb = nullptr;
static bool rightBoard = false;

void setup() {
  gpio_config_t c = {};
  c.pin_bit_mask = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6);
  c.mode = GPIO_MODE_INPUT;  // no pulls: high impedance
  gpio_config(&c);
  gpio_set_drive_capability((gpio_num_t)PIN_CLK, GPIO_DRIVE_CAP_0);
  gpio_set_drive_capability((gpio_num_t)PIN_DIO, GPIO_DRIVE_CAP_0);
  Serial.setTxBufferSize(4096);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(100);
  uint8_t m[6] = {};
  char t[18] = "";
  if (esp_read_mac(m, ESP_MAC_WIFI_STA) == ESP_OK) snprintf(t, sizeof t, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  rightBoard = !BOARD_MAC[0] || !strcasecmp(t, BOARD_MAC);   // "" = any board
  esp_ota_mark_app_valid_cancel_rollback();
  usb = new UsbLink<UsbPort>(port, IMAGE_ID, IMAGE_VERSION, esp_random() | 1u);
}

void loop() {
  usb->poll();
  if (usb->wanted && rightBoard) {
    usb->begin();
    Job<EspHal> *job = new Job<EspHal>(hal, PIN_CLK, PIN_DIO, usb->res, [](const char *t) { usb->add(t); }, [] { usb->poll(); }, IMAGE, 32, DIAG_ADDR, DIAG_WORDS);
    job->run(usb->kind);
    delete job;
    usb->finish();
  }
  delay(2);
}
#endif
