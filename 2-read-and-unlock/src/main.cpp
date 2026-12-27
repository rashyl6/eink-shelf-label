// SPDX-License-Identifier: GPL-3.0-or-later
// SWD reader with one guarded unlock for an old e-ink shelf label. Runs on a XIAO ESP32-C3. Version 4.
// D3=GPIO5 SWCLK (label dot 4, yellow), D1=GPIO3 SWDIO (dot 5, red). D2=GPIO4 (dot 7, green) is only an input.
// D4=GPIO6 (RESET, brown) is open drain: pulled low only during the unlock job, never driven high.
// What may be sent to the chip is decided in swd.h; the unlock job is in unlock.h.
// Port 80: / (phone page), /s (JSON), several connections at once. Port 81, with password: /update (new firmware),
// /dump?r=flash|user|info (only works if the chip is open), POST /unlock with the one-time token, /log.
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_http_server.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <HTTPUpdateServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <vector>
#include <mbedtls/sha256.h>
#include "swd.h"
#include "unlock.h"
#include "page.h"

#ifndef OTA_PASS
#error "OTA_PASS not set (use ./build.sh)"
#endif
#ifndef BOARD_MAC
#define BOARD_MAC ""
#endif
// "" = any board. Set BOARD_MAC in config.env when you have several boards and only one may touch the label.
static bool rightBoard() { return !BOARD_MAC[0] || WiFi.macAddress().equalsIgnoreCase(BOARD_MAC); }

#ifndef TOKEN_SHA
#error "TOKEN_SHA not set (use ./build.sh)"
#endif

static const int PIN_CLK = 5, PIN_DIO = 3, PIN_RST = 6;

// Keep a new firmware only once it is on the Wi-Fi; otherwise the board goes back to the previous one.
extern "C" bool verifyRollbackLater() { return true; }

// 5 us per half plus call overhead: below 100 kHz, suits loose wires
struct EspHal {
  void drive(int p, bool l) { gpio_set_level((gpio_num_t)p, l); gpio_set_direction((gpio_num_t)p, GPIO_MODE_OUTPUT); }
  void release(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_FLOATING); }
  void pullup(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLUP_ONLY); }
  bool read(int p) { return gpio_get_level((gpio_num_t)p); }
  void half() { delayMicroseconds(5); }
  void ms(int n) { delay(n); }
  void resetLow() { gpio_set_level((gpio_num_t)PIN_RST, 0); gpio_set_direction((gpio_num_t)PIN_RST, GPIO_MODE_OUTPUT_OD); }
  void resetRelease() { gpio_set_level((gpio_num_t)PIN_RST, 1); gpio_set_direction((gpio_num_t)PIN_RST, GPIO_MODE_INPUT); }
} hal;

WebServer server(81);
httpd_handle_t httpd = nullptr;
SemaphoreHandle_t stateLock;
String stateJson = "{\"version\":4,\"contact\":false}";
HTTPUpdateServer updater;

// What we know about the chip. Kept until contact is made with it again after being lost.
struct Result {
  bool contact = false, done = false;
  uint32_t dpidr = 0, ap[4] = {}, seCode = 0;
  int apN = 0;
  Err err = NO_CONTACT;
  Status st;
  bool info = false;
  uint32_t part = 0, msize = 0;
} res;
uint32_t readAt = 0, seenAt = 0, tries = 0;
String dumping;
int dumpPct = 0;
UnlockResult unl;
bool unlockWanted = false;
String logText;
void logLine(const char *what, uint32_t v) {
  char b[120];
  snprintf(b, sizeof b, "%lu ms  %s: 0x%lX\n", (unsigned long)millis(), what, (unsigned long)v);
  logText += b;
  Serial.print(b);
}

esp_err_t onPage(httpd_req_t *r) {
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, PAGE, HTTPD_RESP_USE_STRLEN);
}
esp_err_t onState(httpd_req_t *r) {
  xSemaphoreTake(stateLock, portMAX_DELAY);
  String s = stateJson;
  xSemaphoreGive(stateLock);
  httpd_resp_set_type(r, "application/json");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, s.c_str(), s.length());
}
esp_err_t onIcon(httpd_req_t *r) { httpd_resp_set_status(r, "204 No Content"); return httpd_resp_send(r, nullptr, 0); }

void startPages() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  c.lru_purge_enable = true;  // a new visitor pushes out the longest idle connection
  c.stack_size = 6144;
  if (httpd_start(&httpd, &c) != ESP_OK) { Serial.println("web page failed to start"); return; }
  static const httpd_uri_t U[] = {{"/", HTTP_GET, onPage, nullptr}, {"/s", HTTP_GET, onState, nullptr},
                                  {"/favicon.ico", HTTP_GET, onIcon, nullptr}};
  for (auto &u : U) httpd_register_uri_handler(httpd, &u);
}

// ---- Wi-Fi: the network that was stored over USB, see serialTick()
struct Net { String ssid, pass; };
std::vector<Net> nets;
size_t netIdx = 0;
uint32_t netTry = 0;
bool wasUp = false, webUp = false;

void loadNets() {
  nets.clear();
  Preferences p;
  if (p.begin("swdf", true)) {
    String s = p.getString("ssid", "");
    if (s.length()) nets.push_back({s, p.getString("pass", "")});
    p.end();
  }
}

void wifiTick() {
  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wasUp) {
    Serial.println("WIFI OK: http://" + WiFi.localIP().toString() + "/");
    if (!webUp) { startPages(); server.begin(); MDNS.begin("swdfinder"); MDNS.addService("http", "tcp", 80); webUp = true; }
    esp_ota_mark_app_valid_cancel_rollback();  // on the Wi-Fi and serving pages: keep this version
  }
  if (!up && wasUp) { Serial.println("WIFI lost, retrying"); netTry = millis(); }
  wasUp = up;
  if (up || nets.empty() || (netTry && millis() - netTry < 20000)) return;
  netTry = millis();
  Net &n = nets[netIdx++ % nets.size()];
  WiFi.disconnect();
  WiFi.begin(n.ssid.c_str(), n.pass.c_str());
}

// Over USB only: "wifi <name>|<password>" stores a network. The password is never printed.
void serialTick() {
  static String in;
  while (Serial.available()) {
    char c = Serial.read();
    if (c != '\n' && c != '\r') { if (in.length() < 120) in += c; continue; }
    int bar = in.indexOf('|');
    if (in.startsWith("wifi ") && bar > 5) {
      Preferences p;
      p.begin("swdf", false);
      p.putString("ssid", in.substring(5, bar));
      p.putString("pass", in.substring(bar + 1));
      p.end();
      Serial.println("wifi saved, connecting");
      loadNets(); netIdx = 0; netTry = 0;
      if (WiFi.status() == WL_CONNECTED) WiFi.disconnect();
    }
    in = "";
  }
}

String hex32(uint32_t v) { char b[11]; snprintf(b, sizeof b, "0x%08lX", (unsigned long)v); return b; }
String yes(bool b) { return b ? "true" : "false"; }
String partName(uint32_t p) {
  static const char *F[] = {"FG", "MG", "BG", "?", "?", "PG"};
  unsigned f = p >> 24 & 0x3F, n = p >> 16 & 0x3F, d = p & 0xFFFF;
  char b[48];
  snprintf(b, sizeof b, "EFR32%s%u, device number %u", f < 6 ? F[f] : "?", n, d);
  return b;
}
uint32_t flashSize() { uint32_t kb = res.msize & 0xFFFF; return res.info && kb && kb <= 512 ? kb * 1024 : 0; }

void updateState() {
  String s = "{\"version\":4,\"unlockStage\":\"" + String(unl.stage) + "\",\"contact\":" + yes(res.contact) + ",\"done\":" + yes(res.done);
  s += ",\"message\":\"" + String(errText(res.err)) + "\",\"tries\":" + tries;
  if (seenAt) s += ",\"seenAgo\":" + String((millis() - seenAt) / 1000);
  if (res.dpidr) {
    s += ",\"dpidr\":\"" + hex32(res.dpidr) + "\",\"accessPorts\":[";
    for (int i = 0; i < res.apN; i++) s += String(i ? "," : "") + "\"" + hex32(res.ap[i]) + "\"";
    s += "],\"seError\":" + String(res.seCode);
  }
  if (res.done) {
    const Status &t = res.st;
    unsigned fam = t.seVersion >> 24;
    s += ",\"locked\":" + yes(t.locked()) + ",\"eraseUnlockAllowed\":" + yes(t.eraseAllowed()) + ",\"keyUnlockAllowed\":" + yes(t.keyUnlock());
    s += ",\"deviceStatus\":\"" + hex32(t.boot) + "\",\"family\":\"EFR32xG2" + String(fam + 1) + "\"";
    s += ",\"seFirmware\":\"" + String(t.seVersion >> 16 & 255) + "." + String(t.seVersion >> 8 & 255) + "." + String(t.seVersion & 255) + "\"";
    s += ",\"lockWord\":\"" + hex32(t.lock) + "\",\"mcuVersion\":\"" + hex32(t.mcuVersion) + "\",\"secureBoot\":\"" + hex32(t.secureBoot) + "\"";
    s += ",\"readAgo\":" + String((millis() - readAt) / 1000);
  }
  if (res.info) s += ",\"part\":\"" + partName(res.part) + "\",\"flashKB\":" + String(res.msize & 0xFFFF) + ",\"ramKB\":" + String(res.msize >> 16 & 0x7FF);
  s += ",\"dumping\":\"" + dumping + "\",\"dumpPercent\":" + dumpPct;
  s += ",\"rssi\":" + String(wasUp ? WiFi.RSSI() : 0) + ",\"up\":" + String(millis() / 1000) + ",\"reset\":" + String((int)esp_reset_reason()) + "}";
  xSemaphoreTake(stateLock, portMAX_DELAY);
  stateJson = s;
  xSemaphoreGive(stateLock);
}

// The whole read-only identification. The lock status must come back the same twice.
void identify() {
  Result n;
  SwdReader<EspHal> swd(hal, PIN_CLK, PIN_DIO);
  tries++;
  n.err = swd.open();
  n.dpidr = swd.dpidr;
  n.contact = n.dpidr != 0;
  if (!n.err) {
    for (; n.apN < 4 && !(n.err = swd.apId(n.apN, n.ap[n.apN])); n.apN++) {}
    Status again;
    if (!n.err) n.err = swd.getStatus(n.st);
    if (!n.err) n.err = swd.getStatus(again);
    n.seCode = swd.seCode;
    if (!n.err && !again.same(n.st)) n.err = BAD_ANSWER;
    n.done = !n.err;
    if (n.done && !n.st.locked()) {
      uint32_t w[4];
      if (!(n.err = swd.readMem(INFO, 0, w, 4))) { n.info = true; n.part = w[1]; n.msize = w[3]; }
    }
  }
  swd.close();
  if (n.contact) seenAt = millis();
  if (!n.done && res.done) { res.contact = n.contact; res.err = n.err; return; }  // keep the last good answer
  if (n.done) readAt = millis();
  res = n;
}

// Streams one region to the server; the length is announced, so a broken read shows up there as a short file.
void onDump() {
  if (!server.authenticate("swdfinder", OTA_PASS)) return server.requestAuthentication();
  String want = server.arg("r");
  Region r = want == "flash" ? FLASH : want == "user" ? USER : INFO;
  if (want != r.name) return server.send(400, "text/plain", "r=flash, user or info");
  if (!res.done || res.st.locked()) return server.send(409, "text/plain", "the chip is locked or not identified yet");
  if (want == "flash") r.size = flashSize();
  if (!r.size) return server.send(409, "text/plain", "flash size unknown");
  SwdReader<EspHal> swd(hal, PIN_CLK, PIN_DIO);
  if (swd.open()) return server.send(503, "text/plain", "no contact");
  server.setContentLength(r.size);
  server.send(200, "application/octet-stream", "");
  static uint32_t buf[256];
  dumping = want;
  for (uint32_t off = 0; off < r.size; off += sizeof buf) {
    Err e = GOOD;
    for (int t = 0; t < 5; t++) {
      if (!(e = swd.readMem(r, off, buf, 256))) break;
      swd.close(); delay(20); swd.open();
    }
    if (e || server.client().write((const uint8_t *)buf, sizeof buf) != sizeof buf) { server.client().stop(); break; }
    seenAt = millis();
    dumpPct = (off + sizeof buf) * 100 / r.size;
    if (!(off & 0xFFF)) updateState();
    delay(1);
  }
  dumping = ""; dumpPct = 0;
  updateState();
}

// "used" is stored in the board's own memory before the erase is sent and is never cleared by this firmware.
bool isBurned() { Preferences p; if (!p.begin("unlock4", true)) return false; bool b = p.getBool("used", false); p.end(); return b; }
bool burn() {
  Preferences p;
  if (!p.begin("unlock4", false)) return false;
  if (p.getBool("used", false)) { p.end(); return false; }
  bool ok = p.putBool("used", true) == 1;
  p.end();
  return ok && isBurned();
}
bool tokenOk(const String &t) {
  if (t.length() != 64) return false;
  uint8_t d[32]; char hex[65];
  mbedtls_sha256((const uint8_t *)t.c_str(), t.length(), d, 0);
  for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
  uint8_t diff = 0;
  for (int i = 0; i < 64; i++) diff |= hex[i] ^ TOKEN_SHA[i];
  return !diff;
}
void onUnlock() {
  if (!server.authenticate("swdfinder", OTA_PASS)) return server.requestAuthentication();
  if (!tokenOk(server.arg("token"))) return server.send(403, "text/plain", "wrong token");
  if (!rightBoard()) return server.send(403, "text/plain", "wrong board");
  if (unlockWanted || strcmp(unl.stage, "none")) return server.send(409, "text/plain", "already asked");
  if (isBurned()) return server.send(409, "text/plain", "the one-time token is used");
  unlockWanted = true;
  server.send(202, "text/plain", "started");
}
void onLog() {
  if (!server.authenticate("swdfinder", OTA_PASS)) return server.requestAuthentication();
  String s = "stage " + String(unl.stage) + "\ntoken used " + yes(isBurned()) + "\nerase sent " + yes(unl.sent);
  s += "\nresult: " + String(errText(unl.err)) + "\nanswer word " + hex32(unl.head) + " after " + unl.waitedMs + " ms\nresets before " + unl.resets + ", after " + unl.afterResets;
  s += "\nlock word before " + hex32(unl.before.lock) + "\nstatus after: " + (unl.haveAfter ? hex32(unl.after.lock) : String(errText(unl.afterErr)));
  server.send(200, "text/plain", s + "\n\n" + logText);
}

void setup() {
  gpio_config_t c = {};
  c.pin_bit_mask = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6);
  c.mode = GPIO_MODE_INPUT;  // no pulls: high impedance
  gpio_config(&c);
  gpio_set_drive_capability((gpio_num_t)PIN_CLK, GPIO_DRIVE_CAP_0);
  gpio_set_drive_capability((gpio_num_t)PIN_DIO, GPIO_DRIVE_CAP_0);
  stateLock = xSemaphoreCreateMutex();
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never wait for a computer that is not there
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("swdfinder");
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);
  loadNets();
  Serial.printf("swd reader v4: boot, %u saved Wi-Fi network(s)\n", (unsigned)nets.size());
  updater.setup(&server, "/update", "swdfinder", OTA_PASS);
  server.on("/dump", HTTP_GET, onDump);
  server.on("/unlock", HTTP_POST, onUnlock);
  server.on("/log", HTTP_GET, onLog);
}

void loop() {
  static uint32_t next = 0;
  if (webUp) server.handleClient();
  wifiTick();
  serialTick();
  if (!webUp && millis() > 300000) {  // five minutes without Wi-Fi after an update: back to the previous version
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
      esp_ota_mark_app_invalid_rollback_and_reboot();
  }
  if (unlockWanted && !strcmp(unl.stage, "none")) {
    unl.stage = "running";
    updateState();
    delay(300);  // let the web answer leave first
    unl = unlockOnce(hal, PIN_CLK, PIN_DIO, burn, logLine);
    res = Result();
    next = millis();
  }
  if ((int32_t)(millis() - next) >= 0) {
    identify();
    updateState();
    next = millis() + (res.done && res.contact ? 10000 : 1000);  // rarely once we know: spares the label's battery
    Serial.println(stateJson);
  }
  delay(2);
}
