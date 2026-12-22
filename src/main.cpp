// TCGLense card display firmware - the Arduino glue.
//
// Everything that decides anything (pairing, polling, the raster download,
// when to refresh, when to sleep) lives in lib/tcge_core as pure, host-tested
// C++. This file wires it to Wi-Fi, one HTTPS connection, NVS, the panel, the
// buttons and deep sleep.
//
// A wake is a whole boot: setup() -> check the server -> maybe draw -> sleep.
//   loop()  Wi-Fi portal, buttons, App::tick, drawing, the sleep decision
//   net     App's requests, one at a time; a 25 s long poll blocks only this
// Every App call happens under g_mu; the frame buffer's owner is decided by
// the App (see app.h).
#include <Arduino.h>
#include <BoardConfig.h>
#include <InputManager.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <esp_random.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include <mutex>

#include "app.h"
#include "board.h"
#include "config.h"
#include "display.h"
#include "https_transport.h"
#include "power.h"
#include "screens.h"
#include "storage.h"
#include "url.h"
#include "wifi_setup.h"

using namespace tcge;

namespace {

struct EspRng : Rng {
  uint32_t next32() override { return esp_random(); }
};

uint64_t nowMs() { return (uint64_t)(esp_timer_get_time() / 1000); }

RTC_DATA_ATTR Retained g_retained;  // survives deep sleep, not a power cut
// The wrong-model verdict so far. Every reset but a deep-sleep wake clears it, a
// flash included, so an image never inherits another one's.
RTC_DATA_ATTR BoardCheck g_board = BoardCheck::Unsure;

NvsStorage g_storage;
EspRng g_rng;
Display g_display;
WifiSetup g_wifi;
InputManager g_buttons;
ButtonTracker g_press(TCGE_LONG_PRESS_MS);
App* g_app = nullptr;
std::mutex g_mu;

void appLog(const std::string& s) { log_i("%s", s.c_str()); }

std::string randomPassword() {
  const char* alphabet = "abcdefghjkmnpqrstuvwxyz23456789";  // no l/1/o/0/i
  std::string pw;
  for (int i = 0; i < 10; i++) pw.push_back(alphabet[esp_random() % 31]);
  return pw;
}

std::string deviceSuffix() {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char buf[5];
  snprintf(buf, sizeof(buf), "%02X%02X", mac[4], mac[5]);
  return buf;
}

void netTask(void*) {
  HttpsTransport transport;
  std::string configured;
  esp_task_wdt_add(nullptr);
  for (;;) {
    esp_task_wdt_reset();
    HttpRequest req;
    uint32_t timeoutMs = 0;
    bool have;
    std::string server;
    {
      std::lock_guard<std::mutex> l(g_mu);
      have = g_app->nextRequest(nowMs(), req, timeoutMs);
      server = g_app->settings().server;
    }
    if (!have) {
      delay(20);
      continue;
    }
    if (server != configured) {
      const BaseUrl b = normalizeBaseUrl(server);
      transport.configure(b.ok ? b.url : std::string(), b.https);
      configured = server;
    }
    const HttpResponse resp = transport.send(req, timeoutMs);
    std::lock_guard<std::mutex> l(g_mu);
    g_app->onResponse(resp, nowMs());
  }
}

void draw(const DrawJob& job) {
  FrameTarget t;
  bool ok = g_display.acquire(t);
  if (ok && !job.frame) {
    Canvas c(Display::panel(), t);
    renderScreen(job.screen, c);
  }
  if (ok) ok = g_display.refresh(job.frame);
  std::lock_guard<std::mutex> l(g_mu);
  g_app->onDrawn(ok, nowMs());
}

}  // namespace

void setup() {
  powerBegin();
  Serial.begin(115200);
  Serial.setTxTimeoutMs(1);  // never wait for a host that isn't there
  const WakeCause cause = wakeCause();
  log_i("TCGLense card display %s on %s, wake %d", TCGE_FIRMWARE_VERSION, BOARD_MODEL, (int)cause);
  if (crashedLastTime()) {
    log_e("the last run crashed or browned out; pausing");
    delay(3000);  // a chance to read the log and to flash
    deepSleep(SleepPlan{TCGE_CRASH_SLEEP_S});
  }
  // On every wake until it has passed: after a refusal the power button must
  // not be a way around it. An unclear answer gets the benefit of the doubt, but
  // doesn't undo a refusal.
  if (g_board != BoardCheck::Match) {
    const BoardCheck now = checkBoard();
    if (now != BoardCheck::Unsure) g_board = now;
  }
  if (g_board == BoardCheck::Wrong) {
    // The wrong controller sequence on the wrong glass: don't find out.
    for (int i = 0; i < 60; i++) {
      log_e("this is not a %s: flash the build for your model", BOARD_MODEL);
      delay(1000);
    }
    deepSleep(SleepPlan{0});
  }
  g_display.reserve();
  g_buttons.begin();

  StoredSettings s;
  ShownState shown;
  std::string apPassword;
  g_storage.load(s, shown, apPassword);
  BaseUrl b = normalizeBaseUrl(s.server);
  if (!b.ok) b = normalizeBaseUrl(TCGE_DEFAULT_SERVER);
  s.server = b.url;
  if (!b.https) log_w("server %s is plain http:// - only for a trusted LAN", b.url.c_str());
  if (apPassword.size() < 8) {
    apPassword = randomPassword();
    g_storage.saveApPassword(apPassword);
  }

  AppConfig cfg;
  cfg.model = BOARD_MODEL;
  cfg.firmware = TCGE_FIRMWARE_VERSION;
  cfg.panel = Display::panel();
  cfg.chunkBytes = TCGE_CHUNK_BYTES;
  cfg.awakeWindowMs = TCGE_AWAKE_WINDOW_S * 1000UL;
  g_app = new App(cfg, g_storage, g_display, g_rng, appLog);
  g_app->begin(s, shown, g_retained, cause, nowMs());
  g_app->setBattery(batteryPercent());
  const std::string ssid = "TCGLense-Card-" + deviceSuffix();
  g_app->setPortalInfo(ssid, apPassword, "192.168.4.1");
  g_wifi.begin(ssid, apPassword, s.server);

  esp_task_wdt_config_t wdt = {};
  wdt.timeout_ms = WATCHDOG_TIMEOUT_S * 1000;
  wdt.idle_core_mask = 0;  // only tasks that add themselves
  wdt.trigger_panic = true;
  if (esp_task_wdt_reconfigure(&wdt) != ESP_OK) esp_task_wdt_init(&wdt);
  // TLS handshakes need a deep stack.
  xTaskCreate(netTask, "net", 12288, nullptr, 1, nullptr);
  log_i("%s; server %s; heap %u free", g_app->paired() ? "paired" : "unpaired", s.server.c_str(),
        (unsigned)ESP.getFreeHeap());
}

void loop() {
  uint64_t now = nowMs();
  const WifiState wifi = g_wifi.process();
  std::string submitted;
  const bool gotServer = g_wifi.takeSubmittedServer(submitted);
  g_buttons.update();
  bool down = false;
  for (uint8_t i = InputManager::BTN_BACK; i <= InputManager::BTN_POWER; i++) down |= g_buttons.isPressed(i);
  const ButtonTracker::Event ev = g_press.update(down, now);

  DrawJob job;
  SleepPlan plan;
  bool haveJob, sleep, portal;
  {
    std::lock_guard<std::mutex> l(g_mu);
    if (gotServer) {
      const BaseUrl b = normalizeBaseUrl(submitted);
      if (b.ok) {
        g_storage.saveServer(b.url);
        g_app->setServer(b.url);
      } else {
        log_w("server URL rejected: %s", b.error.c_str());
      }
    }
    g_app->setWifi(wifi, now);
    if (ev == ButtonTracker::Event::Press) g_app->onButton(now);
    if (ev == ButtonTracker::Event::LongPress) g_app->onLongPress(now);
    g_app->tick(now);
    portal = g_app->takePortalRequest();
    haveJob = g_app->takeDraw(job);
    sleep = !haveJob && !portal && g_app->shouldSleep(now, plan);
    if (sleep) g_retained = g_app->retained();
  }
  if (portal) g_wifi.openPortal();
  if (haveJob) draw(job);  // seconds; the net task sits idle meanwhile
  if (sleep) {
    g_wifi.off();
    g_display.sleep();
    deepSleep(plan);
  }
  delay(20);
}
