// cardsim: one wake of the card display on a PC, in real time, from the same
// lib/tcge_core the firmware runs. Plain http:// only.
//
//   cardsim --server http://127.0.0.1:18090 --state d.state --wake cold|button|timer
//           [--panel WxHxBITSxROT] [--awake-ms N] [--battery N] [--glass out.png]
//           [--model NAME]
//   cardsim --screens DIR        render every status screen to PNG and exit
//
// The glass, the token and what survives deep sleep live in the state file and
// the PNG. One line per event on stdout; the last is "SLEEP seconds=N".
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <random>
#include <thread>

#include "app.h"
#include "png.h"
#include "posix_transport.h"

using namespace tcge;

namespace {

uint64_t nowMs() {
  return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct FileStorage : Storage {
  std::string path;
  std::map<std::string, std::string> kv;
  void load() {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
      const size_t e = line.find('=');
      if (e != std::string::npos) kv[line.substr(0, e)] = line.substr(e + 1);
    }
  }
  void save() {
    std::ofstream f(path);
    for (auto& e : kv) f << e.first << "=" << e.second << "\n";
  }
  long num(const char* k, long d = 0) { return kv.count(k) ? atol(kv[k].c_str()) : d; }
  void saveCredential(const std::string& t, const std::string& s, long long id, const std::string& n) override {
    kv["token"] = t;
    kv["tokserver"] = s;
    kv["did"] = std::to_string(id);
    kv["dname"] = n;
    save();
  }
  void clearCredential() override {
    for (const char* k : {"token", "tokserver", "did", "dname"}) kv.erase(k);
    save();
  }
  void saveShown(const ShownState& s) override {
    kv["skind"] = std::to_string((int)s.kind);
    kv["sver"] = s.version;
    kv["sack"] = s.acked ? "1" : "0";
    save();
  }
};

struct Frames : FrameProvider {
  std::vector<uint8_t> hi, lo;
  explicit Frames(const PanelSpec& p) : hi(rowBytes(p.width, 1) * p.height, 0xFF), lo(hi.size(), 0xFF) {}
  bool acquire(FrameTarget& t) override {
    t = {hi.data(), lo.data(), true};
    return true;
  }
};

struct StdRng : Rng {
  std::random_device rd;
  uint32_t next32() override { return rd(); }
};

// The glass as someone holding the device sees it: native turned back upright.
bool writeGlass(const std::string& path, const PanelSpec& p, const Frames& f) {
  const bool turned = p.rotation % 180 != 0;
  const int w = turned ? p.height : p.width, h = turned ? p.width : p.height;
  std::vector<uint16_t> px((size_t)w * h);
  const uint32_t row = rowBytes(p.width, 1);
  for (int ny = 0; ny < p.height; ny++) {
    for (int nx = 0; nx < p.width; nx++) {
      const uint32_t b = ny * row + nx / 8;
      const int s = 7 - nx % 8;
      const int hi = !((f.hi[b] >> s) & 1), lo = !((f.lo[b] >> s) & 1);
      const int dark = p.bits == 2 ? hi * 2 + lo : hi * 3;
      static const uint16_t kGrey[4] = {0xFFFF, 0xAD55, 0x52AA, 0x0000};
      int x = nx, y = ny;  // the inverse of the clockwise turn
      if (p.rotation == 90) x = ny, y = p.width - 1 - nx;
      if (p.rotation == 180) x = p.width - 1 - nx, y = p.height - 1 - ny;
      if (p.rotation == 270) x = p.height - 1 - ny, y = nx;
      px[(size_t)y * w + x] = kGrey[dark];
    }
  }
  return writePng(path, px.data(), w, h);
}

int renderAll(const std::string& dir) {
  ScreenModel m;
  m.server = "https://tcglense.com";
  m.deviceName = "Desk display";
  m.userCode = "ABCD-EFGH";
  m.verificationUrl = m.server + "/card-displays/pair?code=ABCD-EFGH";
  m.apSsid = "TCGLense-Card-1A2B";
  m.apPassword = "k7mq2xw9ap";
  m.apIp = "192.168.4.1";
  const char* names[] = {"", "", "nothing", "wifi-setup", "setup-needed", "pairing", "unpaired", "offline", "error"};
  const PanelSpec p{800, 480, 1, 270};
  for (int i = (int)Shown::Nothing; i <= (int)Shown::Error; i++) {
    Frames f(p);
    FrameTarget t;
    f.acquire(t);
    Canvas c(p, t);
    m.screen = (Shown)i;
    renderScreen(m, c);
    if (!writeGlass(dir + "/" + names[i] + ".png", p, f)) return 1;
  }
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  setvbuf(stdout, nullptr, _IOLBF, 0);
  std::string server, wake = "button", glass;
  FileStorage st;
  st.path = ".cardsim.state";
  AppConfig cfg;
  cfg.model = "cardsim";
  cfg.firmware = TCGE_FIRMWARE_VERSION;
  cfg.panel = {800, 480, 1, 270};
  int battery = -1;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--screens") return renderAll(v);
    if (k == "--server") server = v;
    else if (k == "--state") st.path = v;
    else if (k == "--wake") wake = v;
    else if (k == "--model") cfg.model = v;
    else if (k == "--glass") glass = v;
    else if (k == "--battery") battery = atoi(v.c_str());
    else if (k == "--awake-ms") cfg.awakeWindowMs = (uint32_t)atol(v.c_str());
    else if (k == "--panel") sscanf(v.c_str(), "%dx%dx%dx%d", &cfg.panel.width, &cfg.panel.height, &cfg.panel.bits, &cfg.panel.rotation);
    else {
      fprintf(stderr, "unknown option %s\n", k.c_str());
      return 2;
    }
  }
  st.load();
  const BaseUrl b = normalizeBaseUrl(server);
  PosixTransport transport;
  std::string err;
  if (!b.ok || !validPanel(cfg.panel) || !transport.configure(b.url, err)) {
    fprintf(stderr, "bad --server or --panel %s\n", err.c_str());
    return 2;
  }
  Frames frames(cfg.panel);
  StdRng rng;
  App app(cfg, st, frames, rng, [](const std::string& s) { printf("%s\n", s.c_str()); });
  StoredSettings s;
  s.server = b.url;
  s.token = st.kv["token"];
  s.tokenServer = st.kv["tokserver"];
  s.deviceId = st.num("did");
  s.deviceName = st.kv["dname"];
  const ShownState shown{(Shown)st.num("skind"), st.kv["sver"], st.num("sack") != 0};
  const Retained ret{(uint32_t)st.num("fails"), (uint32_t)st.num("check", kDefaultCheckSeconds)};
  app.begin(s, shown, ret, wake == "timer" ? WakeCause::Timer : wake == "cold" ? WakeCause::ColdBoot : WakeCause::Button,
            nowMs());
  app.setBattery(battery);
  app.setWifi(WifiState::Up, nowMs());
  for (;;) {
    app.tick(nowMs());
    HttpRequest req;
    uint32_t timeout;
    if (app.nextRequest(nowMs(), req, timeout)) {
      const HttpResponse r = transport.send(req, timeout);
      printf("HTTP %s %s -> %d\n", req.method, req.path.c_str(), r.status);
      app.onResponse(r, nowMs());
    }
    DrawJob job;
    if (app.takeDraw(job)) {
      if (!job.frame) {
        FrameTarget t;
        frames.acquire(t);
        Canvas c(cfg.panel, t);
        renderScreen(job.screen, c);
      }
      printf("DRAW %s\n", job.frame ? "card" : std::to_string((int)job.screen.screen).c_str());
      app.onDrawn(glass.empty() || writeGlass(glass, cfg.panel, frames), nowMs());
    }
    SleepPlan plan;
    if (app.shouldSleep(nowMs(), plan)) {
      st.kv["fails"] = std::to_string(app.retained().failStreak);
      st.kv["check"] = std::to_string(app.retained().checkSeconds);
      st.save();
      printf("SLEEP seconds=%u\n", (unsigned)plan.timerSeconds);
      return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}
