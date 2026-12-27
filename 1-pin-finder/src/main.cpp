// SPDX-License-Identifier: GPL-3.0-or-later
// SWD pin finder for an old e-ink shelf label. Runs on a XIAO ESP32-C3.
// D1=GPIO3 dot 5, D2=GPIO4 dot 7, D3=GPIO5 loose probe wire, D4=GPIO6 label RESET (only ever an input here).
// Pages: /  (phone page)  /s (JSON), served by their own task with several connections at once, so neither the
// search nor a browser's spare idle connections can hold them up. Port 81: /update (firmware over Wi-Fi, password)
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_http_server.h>
#include <esp_system.h>
#include <HTTPUpdateServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <driver/gpio.h>
#include <vector>
#include "swd.h"
#include "page.h"

#ifndef OTA_PASS
#error "OTA_PASS not set (use ./build.sh)"
#endif

static const int PIN_RESET = 6;
struct Wire { int gpio; const char *name; };
static const Wire WIRES[3] = {{3, "D1 (dot 5)"}, {4, "D2 (dot 7)"}, {5, "D3 (loose wire)"}};
static const char *wireName(int g) { for (auto &w : WIRES) if (w.gpio == g) return w.name; return "?"; }

// 7 us per half plus call overhead: about 60-70 kHz
struct EspHal {
  void drive(int p, bool l) { gpio_set_level((gpio_num_t)p, l); gpio_set_direction((gpio_num_t)p, GPIO_MODE_OUTPUT); }
  void release(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_FLOATING); }
  void pullup(int p) { gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLUP_ONLY); }
  bool read(int p) { return gpio_get_level((gpio_num_t)p); }
  void half() { delayMicroseconds(7); }
} hal;

WebServer server(81);  // firmware updates only: this one takes a single connection at a time
httpd_handle_t httpd = nullptr;
SemaphoreHandle_t stateLock;
String stateJson = "{\"found\":false,\"hits\":0,\"sweeps\":0,\"wires\":[]}";
HTTPUpdateServer updater;
Hit last;                 // stays until power-off
bool have = false;
uint32_t lastMs = 0, hits = 0, sweeps = 0, pairUs = 0;
String wireState[3];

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
  }
  if (!up && wasUp) { Serial.println("WIFI lost, retrying (search goes on)"); netTry = millis(); }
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

// What a released dot does on its own: follows our weak pulls = nothing connected (or a floating dot).
String sense(int g) {
  gpio_num_t p = (gpio_num_t)g;
  gpio_set_direction(p, GPIO_MODE_INPUT);
  gpio_set_pull_mode(p, GPIO_PULLUP_ONLY); delayMicroseconds(200); bool a = gpio_get_level(p);
  gpio_set_pull_mode(p, GPIO_PULLDOWN_ONLY); delayMicroseconds(200); bool b = gpio_get_level(p);
  gpio_set_pull_mode(p, GPIO_FLOATING);
  return a && b ? "high" : !a && !b ? "low" : a ? "open" : "changing";
}

String hex32(uint32_t v) { char b[11]; snprintf(b, sizeof b, "0x%08lX", (unsigned long)v); return b; }

void updateState() {
  uint32_t age = millis() - lastMs;
  String s = "{\"found\":" + String(have ? "true" : "false");
  if (have) {
    s += ",\"live\":" + String(age < 1500 ? "true" : "false") + ",\"age\":" + String(age / 1000);
    s += ",\"clk\":\"" + String(wireName(last.clk)) + "\",\"dio\":\"" + wireName(last.dio) + "\",\"id\":\"" + hex32(last.id);
    s += "\",\"what\":\"" + String(idName(last.id)) + "\",\"dormant\":" + (last.dormant ? "true" : "false");
  }
  s += ",\"hits\":" + String(hits) + ",\"sweeps\":" + String(sweeps) + ",\"wires\":[";
  for (int i = 0; i < 3; i++) s += String(i ? "," : "") + "\"" + WIRES[i].name + ": " + wireState[i] + "\"";
  s += "],\"rssi\":" + String(wasUp ? WiFi.RSSI() : 0) + ",\"up\":" + String(millis() / 1000);
  s += ",\"reset\":" + String((int)esp_reset_reason()) + "}";
  xSemaphoreTake(stateLock, portMAX_DELAY);
  stateJson = s;
  xSemaphoreGive(stateLock);
}

void service() { if (webUp) server.handleClient(); wifiTick(); serialTick(); }

void setup() {
  gpio_config_t c = {};
  c.pin_bit_mask = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << PIN_RESET);
  c.mode = GPIO_MODE_INPUT;  // no pulls: high impedance
  gpio_config(&c);
  for (auto &w : WIRES) gpio_set_drive_capability((gpio_num_t)w.gpio, GPIO_DRIVE_CAP_0);
  stateLock = xSemaphoreCreateMutex();
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);  // never wait for a computer that is not there
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("swdfinder");
  WiFi.setSleep(false);  // quicker answers; it runs on USB power
  WiFi.setAutoReconnect(false);
  loadNets();
  Serial.printf("swdfinder: boot, %u saved Wi-Fi network(s)\n", (unsigned)nets.size());
  updater.setup(&server, "/update", "swdfinder", OTA_PASS);
}

void loop() {
  static uint32_t lastPrint = 0;
  for (auto &a : WIRES) for (auto &b : WIRES) {
    if (a.gpio == b.gpio) continue;
    Hit h;
    uint32_t t = micros();
    bool ok = probePair(hal, a.gpio, b.gpio, h);
    if (!ok) pairUs = micros() - t;
    if (ok) {
      bool fresh = !have || h.clk != last.clk || h.dio != last.dio || h.id != last.id || millis() - lastMs > 1500;
      last = h; have = true; lastMs = millis(); hits++;
      if (fresh) Serial.printf("FOUND: SWCLK = %s, SWDIO = %s, ID = %s (%s)%s\n", wireName(h.clk), wireName(h.dio),
                               hex32(h.id).c_str(), idName(h.id), h.dormant ? " [was dormant]" : "");
    }
    service();
  }
  for (int i = 0; i < 3; i++) wireState[i] = sense(WIRES[i].gpio);
  sweeps++;
  updateState();
  if (millis() - lastPrint > 3000) {
    lastPrint = millis();
    bool live = have && millis() - lastMs < 1500;
    Serial.printf("%s  %s=%s %s=%s %s=%s  sweeps=%lu pair=%luus wifi=%s %ddBm reset=%d\n", live ? "FOUND (still there)" : "Searching",
                  WIRES[0].name, wireState[0].c_str(), WIRES[1].name, wireState[1].c_str(), WIRES[2].name, wireState[2].c_str(),
                  (unsigned long)sweeps, (unsigned long)pairUs, wasUp ? WiFi.localIP().toString().c_str() : "no",
                  wasUp ? (int)WiFi.RSSI() : 0, (int)esp_reset_reason());
  }
  delay(5);
}
