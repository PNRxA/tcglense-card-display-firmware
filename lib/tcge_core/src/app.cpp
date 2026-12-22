#include "app.h"

namespace tcge {

namespace {
// A timed wake gives up for this sleep after so many failures in a row, or
// when it would have to wait longer than this for the next try.
constexpr int kTimedFailures = 3;
constexpr uint32_t kTimedMaxWaitMs = 15000;
// A code that expired longer than this after the last press isn't renewed.
constexpr uint32_t kRenewCodeMs = 120000;
}  // namespace

App::App(const AppConfig& cfg, Storage& storage, FrameProvider& frames, Rng& rng, Logger log)
    : cfg_(cfg), storage_(storage), frames_(frames), rng_(rng), log_(log) {
  if (cfg_.chunkBytes < 1) cfg_.chunkBytes = 1;
  if (cfg_.chunkBytes > 16384) cfg_.chunkBytes = 16384;
}

// ---- inputs ---------------------------------------------------------------------

void App::begin(const StoredSettings& s, const ShownState& shown, const Retained& retained, WakeCause cause,
                uint64_t nowMs) {
  settings_ = s;
  shown_ = shown;
  retained_ = retained;
  retained_.checkSeconds = clampCheckSeconds(retained.checkSeconds);
  interactive_ = cause != WakeCause::Timer;
  bootMs_ = inputMs_ = wifiSinceMs_ = pairingSinceMs_ = nowMs;
  awakeUntil_ = nowMs + cfg_.awakeWindowMs;
  if (!settings_.token.empty() && settings_.tokenServer != settings_.server) {
    storage_.clearCredential();
    settings_.token.clear();
  }
  // Drawn on an earlier wake but the ack never got through: owed again.
  if ((shown_.kind == Shown::Card || shown_.kind == Shown::Nothing) && !shown_.acked) {
    wantAck(shown_.version, true, "");
  }
}

void App::setServer(const std::string& url) {
  if (url == settings_.server) return;
  settings_.server = url;
  storage_.clearCredential();
  settings_.token.clear();
  settings_.tokenServer.clear();
  settings_.deviceName.clear();
  settings_.deviceId = 0;
  pairing_ = Pairing();
  pairingDone_ = false;
  unsupported_ = false;
  ack_ = Ack();
  stateOk_ = false;
  if (outstanding_ == Op::Raster)
    abortFetch_ = true;
  else
    fetch_ = Fetch();
  log("SERVER " + url);
}

void App::setPortalInfo(const std::string& ssid, const std::string& password, const std::string& ip) {
  portalSsid_ = ssid;
  portalPassword_ = password;
  portalIp_ = ip;
}

void App::extend(uint64_t nowMs) { awakeUntil_ = nowMs + cfg_.awakeWindowMs; }

void App::setWifi(WifiState st, uint64_t nowMs) {
  if (st == wifi_) return;
  const WifiState was = wifi_;
  wifi_ = st;
  wifiSinceMs_ = nowMs;
  if (was == WifiState::Portal && st != WifiState::Portal) {
    // Setup finished (or was abandoned): a fresh window, everything retried.
    portalWanted_ = false;
    extend(nowMs);
    inputMs_ = pairingSinceMs_ = nowMs;
    pairingDone_ = false;
  }
  if (st == WifiState::Up) {
    notBefore_ = 0;
    failures_ = 0;
    backoff_.reset();
    log("WIFI up");
  }
}

void App::onButton(uint64_t nowMs) {
  interactive_ = true;
  gaveUp_ = false;
  unsupported_ = false;
  if (pairingDone_ || !pairing_.active) pairingSinceMs_ = nowMs;
  pairingDone_ = false;
  inputMs_ = nowMs;
  extend(nowMs);
  // Pressing means "now": don't sit out a backoff.
  if (failures_ > 0) notBefore_ = nowMs;
}

void App::onLongPress(uint64_t nowMs) {
  onButton(nowMs);
  if (wifi_ == WifiState::Portal || portalWanted_) return;
  portalWanted_ = portalRequest_ = true;
  if (outstanding_ == Op::Raster) abortFetch_ = true;
  log("PORTAL requested");
}

bool App::takePortalRequest() {
  const bool v = portalRequest_;
  portalRequest_ = false;
  return v;
}

void App::tick(uint64_t nowMs) {
  if (asleep_) return;
  if (wifi_ == WifiState::Portal) {
    if (nowMs - inputMs_ < cfg_.portalAwakeMs) ensureScreen(Shown::WifiSetup);
    return;
  }
  if (portalWanted_) return;
  if (wifi_ == WifiState::Unconfigured) {
    if (interactive_) {
      portalWanted_ = portalRequest_ = true;
    }
    return;
  }
  if (!interactive_) return;
  // The setup screen may have replaced a code that is still good: put it back.
  // Not once the session is over and shouldSleep() has taken it down.
  if (pairing_.active) {
    if (nowMs - pairingSinceMs_ < cfg_.pairingAwakeMs) ensureScreen(Shown::Pairing);
    return;
  }
  // Say so when nothing works - but never over a card, and never over a code
  // that may still be approved.
  const bool noWifi = wifi_ == WifiState::Connecting && nowMs - wifiSinceMs_ >= cfg_.offlineAfterMs;
  if ((noWifi || (failures_ >= 3 && serverDown_)) && shown_.kind != Shown::Card && !fetch_.active &&
      nowMs < awakeUntil_) {
    ensureScreen(Shown::Offline);
  }
}

// ---- network --------------------------------------------------------------------

void App::send(Op op, HttpRequest& out) {
  outstanding_ = op;
  outstandingServer_ = settings_.server;
  if (op != Op::Pair && op != Op::Token) out.bearer = settings_.token;
}

bool App::nextRequest(uint64_t nowMs, HttpRequest& out, uint32_t& timeoutMs) {
  if (asleep_ || outstanding_ != Op::None || wifi_ != WifiState::Up || portalWanted_ || drawBusy() ||
      settings_.server.empty() || gaveUp_ || nowMs < notBefore_) {
    return false;
  }
  out = HttpRequest();
  timeoutMs = cfg_.requestTimeoutMs;

  if (!paired()) {
    if (!interactive_ || pairingDone_ || unsupported_) return false;
    out.method = "POST";
    if (!pairing_.active) {
      out.path = pairPath();
      out.body = pairRequestBody(cfg_.model, cfg_.firmware);
      send(Op::Pair, out);
      return true;
    }
    if (nowMs < pairing_.nextPollMs) return false;
    out.path = tokenPath();
    out.body = tokenRequestBody(pairing_.info.deviceSecret);
    send(Op::Token, out);
    return true;
  }

  if (fetch_.active) {
    fetch_.len = fetch_.size - fetch_.offset;
    if (fetch_.len > cfg_.chunkBytes) fetch_.len = cfg_.chunkBytes;
    receiver_.beginChunk(fetch_.offset, fetch_.len);
    out.path = rasterPath(fetch_.version, fetch_.offset, fetch_.len);
    out.sink = &receiver_;
    send(Op::Raster, out);
    return true;
  }

  if (ack_.pending) {
    out.method = "POST";
    out.path = ackPath(ack_.version);
    out.body = ackBody(ack_.shown, ack_.detail);
    send(Op::Ack, out);
    return true;
  }

  int wait = 0;
  if (stateOk_) {
    if (!interactive_ || nowMs >= awakeUntil_) return false;
    const uint64_t left = (awakeUntil_ - nowMs + 999) / 1000;
    wait = left > (uint64_t)kPollWaitSeconds ? kPollWaitSeconds : (int)left;
    timeoutMs = cfg_.pollTimeoutMs;
  } else if (interactive_ && nowMs >= awakeUntil_) {
    return false;
  }
  const bool have = shown_.kind == Shown::Card || shown_.kind == Shown::Nothing;
  out.path = statePath(cfg_.panel, have ? shown_.version : std::string(), wait, battery_);
  send(Op::State, out);
  return true;
}

void App::ok() {
  serverDown_ = false;
  failures_ = 0;
  backoff_.reset();
}

void App::fail(const char* what, const HttpResponse& r, uint64_t nowMs) {
  failures_++;
  stateOk_ = false;
  serverDown_ = r.status <= 0 || r.status >= 500;
  uint32_t delay = backoff_.nextDelayMs(rng_.next32());
  if (r.retryAfterSec > 0) delay = r.retryAfterSec * 1000;
  notBefore_ = nowMs + delay;
  if (!interactive_ && (failures_ >= kTimedFailures || delay > kTimedMaxWaitMs)) gaveUp_ = true;
  log(std::string("FAIL ") + what + " http=" + std::to_string(r.status) + (r.error.empty() ? "" : " " + r.error) +
      " retry_ms=" + std::to_string(delay));
}

void App::wipeCredential(uint64_t nowMs) {
  log("UNPAIRED (401)");
  storage_.clearCredential();
  settings_.token.clear();
  settings_.tokenServer.clear();
  settings_.deviceName.clear();
  settings_.deviceId = 0;
  fetch_ = Fetch();
  ack_ = Ack();
  pairing_ = Pairing();
  pairingDone_ = false;
  pairingSinceMs_ = nowMs;
  stateOk_ = false;
  ok();
}

void App::onResponse(const HttpResponse& r, uint64_t nowMs) {
  const Op op = outstanding_;
  outstanding_ = Op::None;
  if (outstandingServer_ != settings_.server) {
    fetch_ = Fetch();
    abortFetch_ = false;
    return;
  }
  if (op == Op::State || op == Op::Raster || op == Op::Ack) {
    if (r.status == 401) {
      abortFetch_ = false;
      return wipeCredential(nowMs);
    }
  }
  switch (op) {
    case Op::Pair:
      return handlePair(r, nowMs);
    case Op::Token:
      return handleToken(r, nowMs);
    case Op::State:
      return handleState(r, nowMs);
    case Op::Raster:
      return handleRaster(r, nowMs);
    case Op::Ack:
      return handleAck(r, nowMs);
    case Op::None:
      return;
  }
}

void App::handlePair(const HttpResponse& r, uint64_t nowMs) {
  PairInfo p;
  std::string err;
  const HttpOutcome oc = classifyStatus(r.status);
  if (oc == HttpOutcome::NotFound) {
    // The whole feature is off: the routes don't exist.
    ok();
    unsupported_ = true;
    ensureScreen(Shown::Error);
    log("PAIR unsupported by this server");
    return;
  }
  if (oc != HttpOutcome::Ok || !parsePairResponse(r.body.data(), r.body.size(), p, err)) {
    HttpResponse e = r;
    if (!err.empty()) e.error = err;
    return fail("pair", e, nowMs);
  }
  ok();
  pairing_.active = true;
  pairing_.info = p;
  pairing_.nextPollMs = nowMs + (uint64_t)p.intervalSec * 1000;
  pairingSinceMs_ = nowMs;
  // Always a new code, so always a redraw.
  drawWanted_ = true;
  drawFrame_ = false;
  drawScreen_ = Shown::Pairing;
  log("PAIR code=" + p.userCode + " url=" + p.verificationUrl);
}

void App::handleToken(const HttpResponse& r, uint64_t nowMs) {
  if (r.status == 401) {
    // Only the server ends a pairing (approval re-arms its expiry).
    ok();
    pairing_ = Pairing();
    if (nowMs - inputMs_ >= kRenewCodeMs) pairingDone_ = true;
    log("PAIR_EXPIRED");
    return;
  }
  TokenInfo t;
  std::string err;
  if (classifyStatus(r.status) != HttpOutcome::Ok || !parseTokenResponse(r.body.data(), r.body.size(), t, err)) {
    HttpResponse e = r;
    if (!err.empty()) e.error = err;
    return fail("token", e, nowMs);
  }
  ok();
  if (t.status == TokenStatus::Pending) {
    pairing_.nextPollMs = nowMs + (uint64_t)pairing_.info.intervalSec * 1000;
    return;
  }
  // Shown exactly once: persist it before anything else.
  storage_.saveCredential(t.token, settings_.server, t.deviceId, t.name);
  settings_.token = t.token;
  settings_.tokenServer = settings_.server;
  settings_.deviceId = t.deviceId;
  settings_.deviceName = t.name;
  pairing_ = Pairing();
  stateOk_ = false;
  extend(nowMs);
  log("APPROVED device_id=" + std::to_string(t.deviceId));
}

void App::wantAck(const std::string& version, bool shown, const std::string& detail) {
  ack_.pending = true;
  ack_.shown = shown;
  ack_.version = version;
  ack_.detail = detail;
}

void App::rejectFrame(std::string version, std::string why, uint64_t nowMs) {
  fetch_ = Fetch();
  wantAck(version, false, why);
  // Not the network's fault, but the same consequence: keep the image, don't
  // spin on a version that can't be shown.
  HttpResponse e;
  e.error = why;
  fail("frame", e, nowMs);
  // The ack may go now, even on a timed wake; handleAck() then backs off.
  notBefore_ = nowMs;
  gaveUp_ = false;
}

void App::handleState(const HttpResponse& r, uint64_t nowMs) {
  StateInfo s;
  std::string err;
  if (classifyStatus(r.status) != HttpOutcome::Ok || !parseStateResponse(r.body.data(), r.body.size(), s, err)) {
    HttpResponse e = r;
    if (!err.empty()) e.error = err;
    return fail("state", e, nowMs);
  }
  retained_.checkSeconds = s.checkSeconds;
  if (!s.hasFrame) {
    if (shown_.kind != Shown::Nothing && drawFailures_ >= 2) {
      // Told what to show but unable to: a failure, so back off. (With no `have`
      // to hold a poll open, asking again at once would get an answer at once.)
      HttpResponse e = r;
      e.error = "the display does not refresh";
      return fail("draw", e, nowMs);
    }
    ok();
    staleFrames_ = 0;
    stateOk_ = true;
    if (shown_.kind == Shown::Nothing) {
      if (shown_.version != s.version) {
        // The same screen under a new version: nothing to redraw.
        setShown(Shown::Nothing, s.version);
        wantAck(s.version, true, "");
      }
      return;
    }
    ack_ = Ack();
    drawWanted_ = true;
    drawFrame_ = false;
    drawScreen_ = Shown::Nothing;
    drawVersion_ = s.version;
    return;
  }
  if (shown_.kind == Shown::Card && shown_.version == s.version) {
    ok();
    stateOk_ = true;
    return;
  }
  if (!frameMatchesPanel(s.frame, cfg_.panel)) {
    log("FRAME mismatch " + std::to_string(s.frame.width) + "x" + std::to_string(s.frame.height));
    return rejectFrame(s.version, "frame does not match the panel", nowMs);
  }
  FrameTarget t;
  if (portalWanted_) return;  // a long press came in meanwhile
  if (!frames_.acquire(t) || !receiver_.start(cfg_.panel, t)) {
    return rejectFrame(s.version, "no frame buffer", nowMs);
  }
  // Failures are counted across polls until a frame arrives, so not reset here.
  ack_ = Ack();
  fetch_ = Fetch();
  fetch_.active = true;
  fetch_.version = s.version;
  fetch_.size = s.frame.size;
  log("FETCH version=" + s.version + " size=" + std::to_string(s.frame.size));
}

void App::handleRaster(const HttpResponse& r, uint64_t nowMs) {
  if (abortFetch_) {
    abortFetch_ = false;
    fetch_ = Fetch();
    stateOk_ = false;
    return;
  }
  switch (classifyStatus(r.status)) {
    case HttpOutcome::Ok:
      break;
    case HttpOutcome::NotFound: {
      // Another card was sent meanwhile: ask again at once - unless the server
      // keeps saying so.
      fetch_ = Fetch();
      stateOk_ = false;
      if (++staleFrames_ >= 3) return fail("raster", r, nowMs);
      log("FRAME superseded");
      return;
    }
    case HttpOutcome::RangeEnd:
      return rejectFrame(fetch_.version, "raster shorter than announced", nowMs);
    case HttpOutcome::Unprocessable:
    case HttpOutcome::ClientError:
      fetch_ = Fetch();
      return fail("raster", r, nowMs);
    default:
      // 503 (no art just now), 429, 5xx, network: the image stays. While awake
      // the same chunk is retried after a pause; a timed wake soon gives up.
      fail("raster", r, nowMs);
      if (r.status == 503) serverDown_ = false;  // reachable, just no picture
      if (gaveUp_ || failures_ >= 5) {
        fetch_ = Fetch();
      }
      return;
  }
  if (!receiver_.chunkComplete() || r.status != 200) {
    HttpResponse e = r;
    e.error = receiver_.overflowed() ? "chunk too long" : "chunk too short";
    if (++fetch_.badChunks >= 3) return rejectFrame(fetch_.version, e.error, nowMs);
    return fail("raster", e, nowMs);
  }
  ok();
  fetch_.badChunks = 0;
  fetch_.offset += fetch_.len;
  if (fetch_.offset < fetch_.size) return;
  staleFrames_ = 0;
  drawWanted_ = true;
  drawFrame_ = true;
  drawVersion_ = fetch_.version;
  fetch_ = Fetch();
  log("FRAME complete version=" + drawVersion_);
}

void App::handleAck(const HttpResponse& r, uint64_t nowMs) {
  const HttpOutcome oc = classifyStatus(r.status);
  if (oc == HttpOutcome::Transient || oc == HttpOutcome::RateLimited) return fail("ack", r, nowMs);
  // 204, or a refusal that resending can't change.
  const bool wasShown = ack_.shown;
  const std::string v = ack_.version;
  ack_ = Ack();
  log("ACK version=" + v + " http=" + std::to_string(r.status));
  if (wasShown) {
    ok();
    if (shown_.version == v && !shown_.acked) setShown(shown_.kind, v, true);
  } else {
    // The frame itself is still unshowable: back off before asking again.
    notBefore_ = nowMs + backoff_.nextDelayMs(rng_.next32());
    if (!interactive_) gaveUp_ = true;
  }
}

// ---- drawing --------------------------------------------------------------------

void App::setShown(Shown kind, const std::string& version, bool acked) {
  shown_.kind = kind;
  shown_.version = version;
  shown_.acked = acked;
  storage_.saveShown(shown_);
}

bool App::ensureScreen(Shown s) {
  if (drawBusy()) return true;
  if (shown_.kind == s || drawFailures_ >= 2) return false;
  drawWanted_ = true;
  drawFrame_ = false;
  drawScreen_ = s;
  return true;
}

bool App::takeDraw(DrawJob& out) {
  if (!drawWanted_ || drawTaken_ || outstanding_ == Op::Raster) return false;
  // A status screen overwrites a half-received frame: start that one over.
  if (!drawFrame_ && fetch_.active) {
    fetch_ = Fetch();
    stateOk_ = false;
  }
  drawWanted_ = false;
  drawTaken_ = true;
  out = DrawJob();
  out.frame = drawFrame_;
  if (!drawFrame_) {
    out.screen.screen = drawScreen_;
    out.screen.server = settings_.server;
    out.screen.deviceName = settings_.deviceName;
    out.screen.userCode = pairing_.info.userCode;
    out.screen.verificationUrl = pairing_.info.verificationUrl;
    out.screen.apSsid = portalSsid_;
    out.screen.apPassword = portalPassword_;
    out.screen.apIp = portalIp_;
  }
  // If power goes mid-refresh the glass holds neither image.
  setShown(Shown::Unknown);
  return true;
}

void App::onDrawn(bool success, uint64_t nowMs) {
  if (!drawTaken_) return;
  drawTaken_ = false;
  const bool fromServer = drawFrame_ || drawScreen_ == Shown::Nothing;
  if (!success) {
    drawFailures_++;
    log("DRAW failed");
    if (fromServer) rejectFrame(drawVersion_, "display refresh failed", nowMs);
    return;
  }
  drawFailures_ = 0;
  if (!fromServer) {
    setShown(drawScreen_);
    return;
  }
  setShown(drawFrame_ ? Shown::Card : Shown::Nothing, drawVersion_);
  // A setServer() during the refresh leaves nobody to acknowledge to.
  if (paired()) wantAck(drawVersion_, true, "");
  ok();
  notBefore_ = 0;
  stateOk_ = true;
  extend(nowMs);
  log("SHOWN version=" + drawVersion_);
}

// ---- sleep ----------------------------------------------------------------------

bool App::sleepNow(SleepPlan& plan, uint32_t seconds) {
  plan.timerSeconds = seconds;
  asleep_ = true;
  return true;
}

bool App::shouldSleep(uint64_t nowMs, SleepPlan& plan) {
  if (asleep_) return true;
  if (outstanding_ != Op::None || drawBusy()) return false;

  // Setup hotspot open, wanted, or needed.
  if (setupMode()) {
    if (interactive_ && nowMs - inputMs_ < cfg_.portalAwakeMs) return false;
    // Nobody came. Without a saved network only a press can help; the caller
    // reports Unconfigured or Connecting again after the next wake.
    if (!paired() || wifi_ == WifiState::Unconfigured) {
      if (ensureScreen(Shown::SetupNeeded)) return false;
      return sleepNow(plan, 0);
    }
    if (shown_.kind == Shown::WifiSetup && ensureScreen(Shown::Offline)) return false;
    return sleepNow(plan, failureSleepSeconds(retained_.checkSeconds, ++retained_.failStreak));
  }

  if (!paired()) {
    if (interactive_ && !pairingDone_ && !unsupported_) {
      // A code on screen is worth staying up for until the server ends it.
      const bool waiting = pairing_.active ? nowMs - pairingSinceMs_ < cfg_.pairingAwakeMs : nowMs < awakeUntil_;
      if (waiting) return false;
    }
    if (unsupported_ && shown_.kind == Shown::Error) {
      if (nowMs < awakeUntil_) return false;
      return sleepNow(plan, 0);
    }
    // Leave "offline" up if that is why; otherwise a dead code must not stay.
    if (shown_.kind != Shown::Offline && ensureScreen(Shown::Unpaired)) return false;
    // No timer: with nobody at the device a check has nothing to do.
    return sleepNow(plan, 0);
  }

  const bool good = stateOk_ && !fetch_.active;
  if (interactive_) {
    if (nowMs < awakeUntil_) return false;
    if (fetch_.active && nowMs < awakeUntil_ + cfg_.frameGraceMs) return false;
    if (ack_.pending && good && failures_ == 0 && wifi_ == WifiState::Up) return false;
  } else {
    const bool finished = good && !ack_.pending;
    const bool noWifi = wifi_ != WifiState::Up && nowMs - bootMs_ >= cfg_.timedWifiMs;
    if (!finished && !gaveUp_ && !noWifi && nowMs - bootMs_ < cfg_.timedWakeMs) return false;
  }
  if (good) {
    retained_.failStreak = 0;
    return sleepNow(plan, retained_.checkSeconds);
  }
  return sleepNow(plan, failureSleepSeconds(retained_.checkSeconds, ++retained_.failStreak));
}

}  // namespace tcge
