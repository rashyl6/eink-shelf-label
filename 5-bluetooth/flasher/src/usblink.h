// SPDX-License-Identifier: GPL-3.0-or-later
// The writer's USB side: the computer asks, the board answers. Shared by the board (usb.cpp) and the simulated board (test/simboard.cpp).
//   ?                                state
//   log <n>                          at most 20 log lines from number n, then "E <total>"
//   go <job> <image> <token>         write | verify | enter | start. The image number has to be this one's. Token: a number the asker makes up, not 0; the same
//                                    token twice starts nothing twice, and the state shows it, so the asker can tell whether the board has restarted since.
// Every answer line: '@', CRC-32 of the text as 8 hex digits, a space, the text. Nothing starts by itself. The log never contains flash contents (job.h).
#pragma once
#include <stdlib.h>
#include <string>
#include <vector>
#include "job.h"

template <class Port>
class UsbLink {
 public:
  static const int VERSION = 60;
  JobResult res;
  JobKind kind = VERIFY;
  bool wanted = false, running = false;
  UsbLink(Port &p, const char *imageId, int imageVersion, uint32_t boot) : p(p), id(imageId), fw(imageVersion), boot(boot) {}

  void poll() {
    int c;
    while ((c = p.get()) >= 0) {
      if (c != '\n' && c != '\r') { if (in.size() < 100) in += (char)c; else over = true; continue; }
      std::string l;
      l.swap(in);
      if (!over && !l.empty()) handle(l);
      over = false;
    }
  }
  void begin() { running = true; wanted = false; res = JobResult(); lines.clear(); }
  void finish() { running = false; }
  void add(const char *t) { if (lines.size() < 900) lines.push_back(std::to_string(p.now()) + " ms  " + t); }

 private:
  Port &p;
  const char *id;
  int fw;
  uint32_t boot, token = 0;
  std::string in;
  bool over = false;
  std::vector<std::string> lines;

  void say(const std::string &t) {
    uint32_t c = 0xFFFFFFFFu;
    for (unsigned char x : t) { c ^= x; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
    char h[12];
    snprintf(h, sizeof h, "@%08lX ", (unsigned long)(uint32_t)~c);
    p.put((h + t + "\n").c_str());
  }
  void state(const char *note) {
    static const char *const NAME[] = {"write", "verify", "enter", "start"};
    char b[420];
    snprintf(b, sizeof b, "{\"version\":%d,\"image\":\"%s\",\"firmware\":%d,\"boot\":%lu,\"up\":%lu,\"note\":\"%s\",\"token\":%lu,\"job\":\"%s\",\"stage\":\"%s\",\"doing\":\"%s\",\"percent\":%d,"
             "\"round\":%d,\"erased\":%d,\"written\":%d,\"wrong\":%d,\"awake\":%s,\"secureBoot\":%lu}",
             VERSION, id, fw, (unsigned long)boot, (unsigned long)(p.now() / 1000), note, (unsigned long)token, NAME[kind], wanted || running ? "running" : res.stage, res.doing, res.percent,
             res.rounds, res.erased, res.written, res.wrong, res.awakeSeen ? "true" : "false", (unsigned long)res.secureBoot);
    say(b);
  }
  void handle(const std::string &l) {
    if (l == "?") return state("");
    if (l.compare(0, 4, "log ") == 0) {
      size_t n = strtoul(l.c_str() + 4, nullptr, 10);
      for (size_t i = n; i < lines.size() && i < n + 20; i++) say("L " + std::to_string(i) + " " + lines[i]);
      return say("E " + std::to_string(lines.size()));
    }
    if (l.compare(0, 3, "go ") == 0) {
      char job[12] = "", image[24] = "", more = 0;
      unsigned long t = 0;
      if (sscanf(l.c_str() + 3, "%11s %23s %lu %c", job, image, &t, &more) != 3 || !t || t > 0xFFFFFFFFul) return state("not understood");
      if (t == token) return state("already");
      if (wanted || running) return state("busy");
      if (strcmp(image, id)) return state("other image");
      JobKind k;
      if (!strcmp(job, "write")) k = WRITE; else if (!strcmp(job, "verify")) k = VERIFY; else if (!strcmp(job, "enter")) k = ENTER; else if (!strcmp(job, "start")) k = START;
      else return state("not understood");
      kind = k; token = t; wanted = true;
      return state("accepted");
    }
    state("not understood");
  }
};
