// The card display's whole behaviour as one pure state machine: Wi-Fi setup,
// pairing, the state check, the chunked raster download, when to refresh the
// glass, what to acknowledge, and when to go back to sleep.
//
// It never does I/O itself. The platform layer (src/ on the device, tools/ and
// the tests on the host):
//   * feeds it inputs: setWifi(), setServer(), onButton(), onLongPress(), tick();
//   * runs one network worker: nextRequest() -> Transport::send() -> onResponse();
//   * runs one drawing worker: takeDraw() -> refresh the panel -> onDrawn();
//   * asks shouldSleep() and, on true, deep-sleeps per the plan. The next wake
//     is a fresh boot: a new App from the stored settings.
// Calls must be serialised (one mutex); nothing here blocks.
//
// The frame buffer has one owner at a time. While a raster request is
// outstanding it is the network worker's (takeDraw() answers false); from
// takeDraw() to onDrawn() it is the drawing worker's (nextRequest() answers
// false).
#pragma once
#include <stdint.h>

#include <functional>
#include <string>

#include "backoff.h"
#include "platform.h"
#include "protocol.h"
#include "raster.h"
#include "screens.h"
#include "url.h"
#include "wake.h"

namespace tcge {

enum class WifiState {
  Unconfigured,  // no saved network
  Connecting,
  Portal,  // the setup hotspot is open
  Up,
};

struct AppConfig {
  std::string model = "generic";  // reported at /pair (<= 40 chars)
  std::string firmware = "0.0.0";
  PanelSpec panel;
  uint32_t chunkBytes = 4096;             // per raster request; the server's cap is 16384
  uint32_t awakeWindowMs = 120 * 1000;    // after a button wake / press / new frame
  uint32_t portalAwakeMs = 600 * 1000;    // setup hotspot open without a press
  uint32_t pairingAwakeMs = 900 * 1000;   // hard cap on one pairing session
  uint32_t offlineAfterMs = 30 * 1000;    // no Wi-Fi this long after a press -> say so
  uint32_t timedWifiMs = 25 * 1000;       // a timed wake gives Wi-Fi this long
  uint32_t timedWakeMs = 120 * 1000;      // hard cap on a timed wake
  uint32_t frameGraceMs = 60 * 1000;      // let a download finish past the window
  uint32_t requestTimeoutMs = 15 * 1000;
  uint32_t pollTimeoutMs = 40 * 1000;     // > the 25 s wait
};

struct DrawJob {
  bool frame = false;  // the frame buffer already holds a card: just refresh
  ScreenModel screen;  // otherwise render this first
};

class App {
 public:
  using Logger = std::function<void(const std::string&)>;

  App(const AppConfig& cfg, Storage& storage, FrameProvider& frames, Rng& rng, Logger log = nullptr);

  // ---- inputs ---------------------------------------------------------------
  void begin(const StoredSettings& s, const ShownState& shown, const Retained& retained, WakeCause cause,
             uint64_t nowMs);
  // A new server URL (normalised). A token belongs to the server that issued
  // it: another server means pairing again.
  void setServer(const std::string& url);
  void setPortalInfo(const std::string& ssid, const std::string& password, const std::string& ip);
  void setWifi(WifiState st, uint64_t nowMs);
  void setBattery(int percent) { battery_ = percent; }  // -1 = unknown
  void onButton(uint64_t nowMs);
  void onLongPress(uint64_t nowMs);  // open the setup hotspot
  void tick(uint64_t nowMs);

  // ---- network ----------------------------------------------------------------
  bool nextRequest(uint64_t nowMs, HttpRequest& out, uint32_t& timeoutMs);
  void onResponse(const HttpResponse& r, uint64_t nowMs);

  // ---- drawing ----------------------------------------------------------------
  bool takeDraw(DrawJob& out);
  void onDrawn(bool ok, uint64_t nowMs);

  // ---- platform hooks -----------------------------------------------------------
  bool takePortalRequest();
  // True = nothing left to do; sleep now. After that nextRequest() stays false.
  bool shouldSleep(uint64_t nowMs, SleepPlan& plan);
  const Retained& retained() const { return retained_; }  // keep across the sleep

  // ---- state for tests / logs -----------------------------------------------------
  bool paired() const { return !settings_.token.empty(); }
  bool interactive() const { return interactive_; }
  const ShownState& shown() const { return shown_; }
  const StoredSettings& settings() const { return settings_; }
  bool fetching() const { return fetch_.active; }

 private:
  enum class Op { None, Pair, Token, State, Raster, Ack };
  struct Pairing {
    bool active = false;
    PairInfo info;
    uint64_t nextPollMs = 0;
  };
  struct Fetch {
    bool active = false;
    std::string version;
    uint32_t size = 0, offset = 0, len = 0;
    int badChunks = 0;
  };
  struct Ack {
    bool pending = false;
    bool shown = true;
    std::string version, detail;
  };

  void log(const std::string& s) {
    if (log_) log_(s);
  }
  void send(Op op, HttpRequest& out);
  void handlePair(const HttpResponse& r, uint64_t nowMs);
  void handleToken(const HttpResponse& r, uint64_t nowMs);
  void handleState(const HttpResponse& r, uint64_t nowMs);
  void handleRaster(const HttpResponse& r, uint64_t nowMs);
  void handleAck(const HttpResponse& r, uint64_t nowMs);
  void fail(const char* what, const HttpResponse& r, uint64_t nowMs);
  void ok();
  void wipeCredential(uint64_t nowMs);
  void rejectFrame(std::string version, std::string why, uint64_t nowMs);
  void wantAck(const std::string& version, bool shown, const std::string& detail);
  void setShown(Shown kind, const std::string& version = "", bool acked = false);
  // Queue a status screen unless it is already on the glass. True = still
  // something to draw.
  bool ensureScreen(Shown s);
  bool drawBusy() const { return drawWanted_ || drawTaken_; }
  bool setupMode() const { return portalWanted_ || wifi_ == WifiState::Portal || wifi_ == WifiState::Unconfigured; }
  void extend(uint64_t nowMs);
  bool sleepNow(SleepPlan& plan, uint32_t seconds);

  AppConfig cfg_;
  Storage& storage_;
  FrameProvider& frames_;
  Rng& rng_;
  Logger log_;

  StoredSettings settings_;
  ShownState shown_;
  Retained retained_;
  std::string portalSsid_, portalPassword_, portalIp_;

  bool interactive_ = false;
  bool asleep_ = false;
  uint64_t bootMs_ = 0;
  uint64_t inputMs_ = 0;     // last press (or boot)
  uint64_t awakeUntil_ = 0;  // interactive window
  WifiState wifi_ = WifiState::Connecting;
  uint64_t wifiSinceMs_ = 0;
  bool portalRequest_ = false, portalWanted_ = false;
  int battery_ = -1;

  Op outstanding_ = Op::None;
  std::string outstandingServer_;  // a response from another server is dropped
  bool abortFetch_ = false;
  uint64_t notBefore_ = 0;
  Backoff backoff_{2000, 60000};
  int failures_ = 0;     // consecutive, this wake
  bool serverDown_ = false;  // ...and the last one was the server not answering
  int staleFrames_ = 0;  // consecutive 404s on the raster
  bool gaveUp_ = false;  // timed wake: stop trying
  bool stateOk_ = false; // /state answered and what it asked for was done

  Pairing pairing_;
  bool pairingDone_ = false;  // stop asking for codes until the next press
  uint64_t pairingSinceMs_ = 0;
  bool unsupported_ = false;
  Fetch fetch_;
  Ack ack_;
  RasterReceiver receiver_;

  bool drawWanted_ = false, drawTaken_ = false;
  bool drawFrame_ = false;
  Shown drawScreen_ = Shown::Unknown;
  std::string drawVersion_;
  int drawFailures_ = 0;
};

}  // namespace tcge
