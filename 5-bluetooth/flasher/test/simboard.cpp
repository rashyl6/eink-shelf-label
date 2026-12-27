// SPDX-License-Identifier: GPL-3.0-or-later
// The board's real USB side (usblink.h) and the real jobs (job.h) with the simulated chip of the writer's own test, on standard input and output.
// usage: simboard <file with the chip's flash> [secure boot word]. The flash is kept in the file, so killing this program = the board loses its power.
#define main writer_test
#include "test_job.cpp"
#undef main
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <random>
#include "../src/usblink.h"

static Sim *sim;
struct FilePort {
  int get() { struct pollfd p = {0, POLLIN, 0}; char c; if (poll(&p, 1, 0) != 1) return -1; if (read(0, &c, 1) != 1) _exit(0); return (unsigned char)c; }
  void put(const char *s) { if (write(1, s, strlen(s)) < 0) _exit(0); }
  uint32_t now() { return (uint32_t)(sim->c.now / 1000); }
} filePort;
static UsbLink<FilePort> *usb;
static const char *path;
static void keep() { FILE *f = fopen(path, "r+b"); if (!f) f = fopen(path, "wb"); fwrite(sim->c.flash.data(), 1, 0x40000, f); fclose(f); }

int main(int argc, char **argv) {
  srand(5); memset(IMG, 0xFF, sizeof IMG); for (int i = 0; i < 3 * 2048 + 1000; i++) IMG[i] = (uint32_t)rand() * 77777u ^ rand(); for (int i = 700; i < 2048; i++) IMG[i] = 0xFFFFFFFF;
  path = argv[1]; sim = new Sim;
  if (FILE *f = fopen(path, "rb")) { size_t n = fread(sim->c.flash.data(), 1, 0x40000, f); (void)n; fclose(f); }
  if (argc > 2) sim->c.sboot = strtoul(argv[2], nullptr, 0);
  sim->c.image = (const uint8_t *)IMG; sim->c.npages = N; sim->c.stopped = false; sim->c.dhcsr = 0; sim->c.coreReset();
  usb = new UsbLink<FilePort>(filePort, "img", 3, std::random_device{}() | 1u);
  for (;;) {
    usb->poll();
    if (usb->wanted) {
      usb->begin();
      Job<Sim> *j = new Job<Sim>(*sim, 5, 3, usb->res, [](const char *t) { usb->add(t); write(1, "noise @1234 x\n", 14); }, [] { keep(); usb->poll(); usleep(150000); }, IMG, N, 0x200003E0, 40);
      j->run(usb->kind); delete j; keep();
      for (auto &x : sim->c.illegal) { fprintf(stderr, "ILLEGAL %s\n", x.c_str()); return 9; }
      usb->finish();
    }
    usleep(2000);
  }
}
