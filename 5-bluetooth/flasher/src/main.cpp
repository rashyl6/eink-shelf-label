// SPDX-License-Identifier: GPL-3.0-or-later
// Writes the label's own Bluetooth firmware into the label over the wires. Runs on a XIAO ESP32-C3. Board part as in 4-first-picture.
// D3=GPIO5 SWCLK (yellow), D1=GPIO3 SWDIO (red), D2=GPIO4 (dot 7) only an input, D4=GPIO6 RESET (brown), open drain.
// The chip is touched only while the job runs. What may be sent is decided in swd.h, the job is in job.h.
// Port 80: / (phone page), /s (JSON). Port 81, with password: /update, /log, POST /start?job=write&image=<first 16 of its sha256> | verify | enter | start.
// Nothing starts by itself. The image contains the label's key: there is no way to read it, or the label's memory, out over the network.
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
#include "job.h"
#include "page.h"
#include "../gen/image.h"

#ifndef OTA_PASS
#error "OTA_PASS not set (use ./build.sh)"
#endif
#ifndef BOARD_MAC
#define BOARD_MAC ""
#endif
// "" = any board. Set BOARD_MAC in config.env when you have several boards and only one may touch the label.
static bool rightBoard() { return !BOARD_MAC[0] || WiFi.macAddress().equalsIgnoreCase(BOARD_MAC); }

static const int PIN_CLK = 5, PIN_DIO = 3, PIN_RST = 6;

// Keep a new firmware only once it is on the Wi-Fi; otherwise the board goes back to the previous one.
extern "C" bool verifyRollbackLater() { return true; }

struct EspHal {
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

WebServer server(81);
httpd_handle_t httpd = nullptr;
SemaphoreHandle_t stateLock;
String stateJson = "{\"version\":50,\"stage\":\"none\"}";
HTTPUpdateServer updater;
JobResult res;
bool startWanted = false;
JobKind kind = VERIFY;
String logText;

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

String yes(bool b) { return b ? "true" : "false"; }
void updateState() {
  static const char *const NAME[] = {"write", "verify", "enter", "start"};
  String s = "{\"version\":50,\"stage\":\"" + String(res.stage) + "\",\"job\":\"" + NAME[kind] + "\",\"doing\":\"" + res.doing + "\",\"percent\":" + res.percent;
  s += ",\"round\":" + String(res.rounds) + ",\"erased\":" + String(res.erased) + ",\"written\":" + String(res.written) + ",\"wrong\":" + String(res.wrong);
  s += ",\"answersWithoutReset\":" + yes(res.awakeSeen) + ",\"firmware\":" + String(IMAGE_VERSION) + ",\"image\":\"" IMAGE_ID "\"";
  s += ",\"rssi\":" + String(wasUp ? WiFi.RSSI() : 0) + ",\"up\":" + String(millis() / 1000) + ",\"reset\":" + String((int)esp_reset_reason()) + "}";
  xSemaphoreTake(stateLock, portMAX_DELAY);
  stateJson = s;
  xSemaphoreGive(stateLock);
}
void logLine(const char *t) {
  if (logText.length() < 40000) logText += String(millis()) + " ms  " + t + "\n";
  Serial.println(t);
}

bool auth() {
  if (server.authenticate("swdfinder", OTA_PASS)) return true;
  server.requestAuthentication();
  return false;
}
void onStart() {
  if (!auth()) return;
  if (!rightBoard()) return server.send(403, "text/plain", "wrong board");
  if (startWanted) return server.send(409, "text/plain", "busy");
  String j = server.arg("job");
  if (j == "write" && server.arg("image") != IMAGE_ID) return server.send(400, "text/plain", "name the image");   // nobody writes by accident, or an old image
  if (j == "write") kind = WRITE; else if (j == "verify") kind = VERIFY; else if (j == "enter") kind = ENTER; else if (j == "start") kind = START;
  else return server.send(400, "text/plain", "which job?");
  startWanted = true;
  server.send(202, "text/plain", "started");
}
void onLog() { if (auth()) server.send(200, "text/plain", "stage " + String(startWanted ? "running" : res.stage) + "\n" + logText); }
void setup() {
  gpio_config_t c = {};
  c.pin_bit_mask = (1ULL << 3) | (1ULL << 4) | (1ULL << 5) | (1ULL << 6);
  c.mode = GPIO_MODE_INPUT;  // no pulls: high impedance
  gpio_config(&c);
  gpio_set_drive_capability((gpio_num_t)PIN_CLK, GPIO_DRIVE_CAP_0);
  gpio_set_drive_capability((gpio_num_t)PIN_DIO, GPIO_DRIVE_CAP_0);
  stateLock = xSemaphoreCreateMutex();
  Serial.begin(115200);
  Serial.setTxTimeoutMs(0);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname("swdfinder");
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(false);
  loadNets();
  updater.setup(&server, "/update", "swdfinder", OTA_PASS);
  server.on("/start", HTTP_POST, onStart);
  server.on("/log", HTTP_GET, onLog);
}

void loop() {
  static uint32_t next = 0;
  if (webUp) server.handleClient();
  wifiTick();
  serialTick();
  if (!webUp && millis() > 300000) {
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
      esp_ota_mark_app_invalid_rollback_and_reboot();
  }
  if (startWanted) {
    delay(300);  // let the web answer leave first
    static JobResult blank;
    res = blank;
    logText = "";
    Job<EspHal> *job = new Job<EspHal>(hal, PIN_CLK, PIN_DIO, res, logLine, updateState, IMAGE, 32, DIAG_ADDR, DIAG_WORDS);
    job->run(kind);
    delete job;
    startWanted = false;
    next = 0;
  }
  if ((int32_t)(millis() - next) >= 0) { updateState(); next = millis() + 2000; }
  delay(2);
}
