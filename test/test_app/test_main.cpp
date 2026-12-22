// Host tests: the App state machine against scripted responses.
#include <unity.h>

#include <cstring>
#include <memory>

#include "app.h"
#include "fixtures.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

// A 96x64 1-bit panel: 768 bytes, 3 chunks of 300.
struct Rig {
  AppConfig cfg;
  FakeStorage st;
  std::unique_ptr<FakeFrames> fr;
  FakeRng rng;
  std::unique_ptr<App> app;
  uint64_t t = 1000;
  HttpRequest q;
  uint32_t to = 0;
  std::string log;

  explicit Rig(bool paired = true, WakeCause c = WakeCause::Button, ShownState shown = {}, Retained ret = {},
               int bits = 1) {
    cfg.model = "xteink-x4-pro";
    cfg.firmware = "0.1.0";
    cfg.panel = {96, 64, bits, 270};
    cfg.chunkBytes = 300;
    fr = std::make_unique<FakeFrames>(cfg.panel);
    app = std::make_unique<App>(cfg, st, *fr, rng, [this](const std::string& s) { log += s + "\n"; });
    StoredSettings s;
    s.server = "https://t.example";
    if (paired) {
      s.token = kToken;
      s.tokenServer = s.server;
    }
    app->begin(s, shown, ret, c, t);
  }
  void up() { app->setWifi(WifiState::Up, t); }
  bool next() { return app->nextRequest(t, q, to); }
  // Expect a request whose path starts with `path` and answer it.
  void answer(const char* path, const HttpResponse& r) {
    TEST_ASSERT_TRUE_MESSAGE(next(), path);
    TEST_ASSERT_EQUAL_STRING_LEN_MESSAGE(path, q.path.c_str(), strlen(path), q.path.c_str());
    app->onResponse(r, t);
  }
  void chunk(int off, int len, int sent = -1, uint8_t v = 0xF0) {
    TEST_ASSERT_TRUE(next());
    const std::string want = "raster?offset=" + std::to_string(off) + "&limit=" + std::to_string(len);
    TEST_ASSERT_TRUE_MESSAGE(q.path.find(want) != std::string::npos, q.path.c_str());
    TEST_ASSERT_NOT_NULL(q.sink);
    std::vector<uint8_t> d(sent < 0 ? len : sent, v);
    q.sink->write(d.data(), d.size());
    app->onResponse(resp(200), t);
  }
  void frame(const std::string& v) {
    answer("/state", resp(200, frameJson(v, 96, 64, 1, 768)));
    chunk(0, 300);
    chunk(300, 300);
    chunk(600, 168);
  }
  DrawJob draw(bool ok = true) {
    DrawJob j;
    TEST_ASSERT_TRUE_MESSAGE(app->takeDraw(j), "expected a draw");
    app->onDrawn(ok, t);
    return j;
  }
  bool sleeps(uint32_t& s) {
    SleepPlan p;
    app->tick(t);
    const bool v = app->shouldSleep(t, p);
    s = p.timerSeconds;
    return v;
  }
  void assertSleeps(uint32_t want) {
    uint32_t s = 0;
    TEST_ASSERT_TRUE_MESSAGE(sleeps(s), "should sleep");
    TEST_ASSERT_EQUAL(want, s);
    TEST_ASSERT_FALSE(next());
  }
  void assertAwake() {
    uint32_t s;
    TEST_ASSERT_FALSE_MESSAGE(sleeps(s), "should stay awake");
  }
};

static ShownState card(const char* v, bool acked = true) { return {Shown::Card, v, acked}; }

void test_unconfigured_opens_the_portal_then_sleeps_without_a_timer() {
  Rig r(false, WakeCause::ColdBoot);
  r.app->setWifi(WifiState::Unconfigured, r.t);
  r.assertAwake();
  TEST_ASSERT_TRUE(r.app->takePortalRequest());
  TEST_ASSERT_FALSE(r.app->takePortalRequest());
  r.app->setPortalInfo("AP", "pw", "192.168.4.1");
  r.app->setWifi(WifiState::Portal, r.t);
  r.app->tick(r.t);
  DrawJob j = r.draw();
  TEST_ASSERT_TRUE(j.screen.screen == Shown::WifiSetup);
  TEST_ASSERT_EQUAL_STRING("AP", j.screen.apSsid.c_str());
  TEST_ASSERT_FALSE(r.next());
  r.t += 599000;
  r.assertAwake();
  r.t += 2000;
  r.assertAwake();  // the "not set up" screen first
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::SetupNeeded);
  r.assertSleeps(0);
}

void test_pairing_happy_path() {
  Rig r(false, WakeCause::ColdBoot);
  r.up();
  r.answer("/pair", resp(200, pairJson()));
  TEST_ASSERT_EQUAL_STRING("POST", r.q.method);
  TEST_ASSERT_EQUAL_STRING("", r.q.bearer.c_str());
  DrawJob j = r.draw();
  TEST_ASSERT_TRUE(j.screen.screen == Shown::Pairing);
  TEST_ASSERT_EQUAL_STRING("ABCD-EFGH", j.screen.userCode.c_str());
  TEST_ASSERT_FALSE(r.next());  // not before `interval`
  r.t += 5000;
  r.answer("/token", resp(200, "{\"status\":\"pending\"}"));
  // A server hiccup keeps the code on the glass.
  r.t += 5000;
  r.answer("/token", resp(502));
  r.t += 300000;
  r.assertAwake();
  r.answer("/token", resp(200, approvedJson()));
  TEST_ASSERT_EQUAL(1, r.st.saves);
  TEST_ASSERT_EQUAL_STRING("https://t.example", r.st.server.c_str());
  r.answer("/state?width=96&height=64&bits=1&rotation=270&wait=0", resp(200, nothingJson("v0")));
  TEST_ASSERT_EQUAL_STRING(kToken.c_str(), r.q.bearer.c_str());
  j = r.draw();
  TEST_ASSERT_TRUE(j.screen.screen == Shown::Nothing);
  TEST_ASSERT_EQUAL_STRING("Desk display", j.screen.deviceName.c_str());
  r.answer("/frames/v0/ack", resp(204));
  TEST_ASSERT_TRUE(r.st.shown.back().acked);
  r.answer("/state?width=96&height=64&bits=1&rotation=270&have=v0&wait=25", resp(200, nothingJson("v0")));
}

void test_pairing_expiry() {
  Rig r(false, WakeCause::Button);
  r.up();
  r.answer("/pair", resp(200, pairJson()));
  r.draw();
  r.t += 5000;
  r.answer("/token", resp(401));  // soon after the press: a new code
  TEST_ASSERT_EQUAL(0, r.st.clears);
  r.answer("/pair", resp(200, pairJson("BCDE-FGHJ")));
  TEST_ASSERT_EQUAL_STRING("BCDE-FGHJ", r.draw().screen.userCode.c_str());
  r.t += 600000;
  r.answer("/token", resp(401));  // long after: give up until the next press
  TEST_ASSERT_FALSE(r.next());
  r.assertAwake();
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Unpaired);
  r.assertSleeps(0);
}

void test_server_without_the_feature() {
  Rig r(false, WakeCause::Button);
  r.up();
  r.answer("/pair", resp(404, "{\"error\":\"not found\"}"));
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Error);
  TEST_ASSERT_FALSE(r.next());
  r.t += 121000;
  r.assertSleeps(0);
}

void test_timed_wake_unchanged() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.app->setBattery(87);
  r.up();
  r.assertAwake();
  r.answer("/state?width=96&height=64&bits=1&rotation=270&have=aa&wait=0&battery=87",
           resp(200, frameJson("aa", 96, 64, 1, 768, 600)));
  TEST_ASSERT_EQUAL(0, r.fr->acquired);  // the panel isn't even woken
  TEST_ASSERT_EQUAL(0, (int)r.st.shown.size());
  r.assertSleeps(600);
}

void test_timed_wake_new_card() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.frame("bb");
  TEST_ASSERT_TRUE(r.app->shown().version == "aa");  // the glass is untouched so far
  TEST_ASSERT_FALSE(r.next());
  r.assertAwake();
  TEST_ASSERT_TRUE(r.draw().frame);
  TEST_ASSERT_TRUE(r.st.shown[0].kind == Shown::Unknown);  // mid-refresh
  TEST_ASSERT_TRUE(r.st.shown[1].kind == Shown::Card && !r.st.shown[1].acked);
  TEST_ASSERT_EQUAL_HEX8(0x0F, r.fr->hi[0]);
  r.assertAwake();
  r.answer("/frames/bb/ack", resp(204));
  TEST_ASSERT_EQUAL_STRING("{\"status\":\"shown\"}", r.q.body.c_str());
  r.assertSleeps(900);
}

void test_button_wake_polls_through_the_window() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state?width=96&height=64&bits=1&rotation=270&have=aa&wait=0", resp(200, frameJson("aa", 96, 64, 1, 768)));
  r.t += 100000;
  r.answer("/state?width=96&height=64&bits=1&rotation=270&have=aa&wait=20", resp(200, frameJson("aa", 96, 64, 1, 768)));
  TEST_ASSERT_EQUAL(40000, r.to);
  r.t += 10000;
  r.frame("bb");  // a new frame restarts the window
  r.draw();
  r.answer("/frames/bb/ack", resp(204));
  r.t += 119000;
  r.assertAwake();
  r.app->onButton(r.t);  // so does a press
  r.t += 119000;
  r.assertAwake();
  r.t += 1000;
  TEST_ASSERT_FALSE(r.next());
  r.assertSleeps(900);
}

void test_button_during_timed_wake_opens_the_window() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("aa", 96, 64, 1, 768)));
  r.app->onButton(r.t);
  r.assertAwake();
  r.answer("/state?width=96&height=64&bits=1&rotation=270&have=aa&wait=25", resp(200, frameJson("aa", 96, 64, 1, 768)));
}

void test_401_everywhere_wipes_and_repairs() {
  for (int where = 0; where < 3; where++) {
    Rig r(true, WakeCause::Button, card("aa"));
    r.up();
    if (where == 0) {
      r.answer("/state", resp(401));
    } else if (where == 1) {
      r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
      r.answer("/frames/bb/raster", resp(401));
    } else {
      r.frame("bb");
      r.draw();
      r.answer("/frames/bb/ack", resp(401));
    }
    TEST_ASSERT_EQUAL(1, r.st.clears);
    TEST_ASSERT_FALSE(r.app->paired());
    r.answer("/pair", resp(200, pairJson()));
    TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Pairing);
  }
}

void test_401_on_a_timed_wake_waits_for_a_press() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.answer("/state", resp(401));
  TEST_ASSERT_FALSE(r.next());
  r.assertAwake();
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Unpaired);
  r.assertSleeps(0);
}

void test_404_on_the_raster_repolls() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.chunk(0, 300);
  r.answer("/frames/bb/raster", resp(404));
  r.frame("cc");  // at once, from offset 0
  r.draw();
  r.answer("/frames/cc/ack", resp(204));
  r.assertSleeps(900);
}

void test_404_forever_backs_off() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  for (int i = 0; i < 3; i++) {
    r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
    r.answer("/frames/bb/raster", resp(404));
  }
  TEST_ASSERT_FALSE(r.next());
}

void test_503_keeps_the_image() {
  Rig r(true, WakeCause::Timer, card("aa"), {1, 900});
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.answer("/frames/bb/raster", resp(503));
  TEST_ASSERT_FALSE(r.next());
  r.t += 2000;
  r.answer("/frames/bb/raster", resp(503));
  r.t += 4000;
  r.answer("/frames/bb/raster", resp(503));
  DrawJob j;
  TEST_ASSERT_FALSE(r.app->takeDraw(j));
  r.assertSleeps(1800);  // second failed wake in a row
  TEST_ASSERT_EQUAL(2, r.app->retained().failStreak);
  TEST_ASSERT_TRUE(r.app->shown().version == "aa");
  TEST_ASSERT_EQUAL(0, (int)r.st.shown.size());
}

void test_503_while_awake_retries_and_recovers() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.answer("/frames/bb/raster", resp(503, "", 7));
  r.t += 6999;
  TEST_ASSERT_FALSE(r.next());
  r.t += 1;
  r.chunk(0, 300);
  r.chunk(300, 300);
  r.chunk(600, 168);
  TEST_ASSERT_TRUE(r.draw().frame);
}

void test_416_is_reported_and_not_spun_on() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.chunk(0, 300);
  r.answer("/frames/bb/raster", resp(416));
  r.answer("/frames/bb/ack", resp(204));
  TEST_ASSERT_EQUAL_STRING("{\"status\":\"failed\",\"detail\":\"raster shorter than announced\"}", r.q.body.c_str());
  r.assertSleeps(900);
  TEST_ASSERT_TRUE(r.app->shown().version == "aa");
}

void test_mismatched_frame_is_refused_before_download() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 2, 1536)));
  r.answer("/frames/bb/ack", resp(204));
  TEST_ASSERT_TRUE(r.q.body.find("failed") != std::string::npos);
  TEST_ASSERT_FALSE(r.next());  // backing off
  TEST_ASSERT_EQUAL(0, r.fr->acquired);
}

void test_short_and_long_chunks_are_retried() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.chunk(0, 300, 299);
  TEST_ASSERT_FALSE(r.next());
  r.t += 2000;
  r.chunk(0, 300, 301);
  r.t += 4000;
  r.chunk(0, 300);  // the same offset again
  r.chunk(300, 300);
  r.chunk(600, 168);
  TEST_ASSERT_TRUE(r.draw().frame);
}

void test_offline() {
  // A timed wake never touches the glass.
  Rig a(true, WakeCause::Timer, card("aa"));
  a.assertAwake();
  a.t += 25000;
  a.assertSleeps(900);
  // Awake by hand: a card stays...
  Rig b(true, WakeCause::Button, card("aa"));
  b.t += 60000;
  DrawJob j;
  b.assertAwake();
  TEST_ASSERT_FALSE(b.app->takeDraw(j));
  b.t += 60000;
  b.assertSleeps(900);
  // ...anything else is replaced by the notice, once.
  Rig c(true, WakeCause::Button, {Shown::Nothing, "v0", true});
  c.up();
  for (int i = 0; i < 3; i++) {
    c.answer("/state", resp(-1));
    c.t += 8000;
  }
  c.app->tick(c.t);
  TEST_ASSERT_TRUE(c.draw().screen.screen == Shown::Offline);
  c.answer("/state?width=96&height=64&bits=1&rotation=270&wait=0", resp(200, nothingJson("v0")));  // no `have`
  TEST_ASSERT_TRUE(c.draw().screen.screen == Shown::Nothing);
}

void test_429_waits() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(429, "", 12));
  r.t += 11999;
  TEST_ASSERT_FALSE(r.next());
  r.t += 1;
  TEST_ASSERT_TRUE(r.next());
}

void test_lost_ack_is_owed_on_the_next_wake() {
  Rig r(true, WakeCause::Timer, card("aa", false));
  r.up();
  r.answer("/frames/aa/ack", resp(204));
  TEST_ASSERT_TRUE(r.st.shown.back().acked);
  r.answer("/state", resp(200, frameJson("aa", 96, 64, 1, 768)));
  r.assertSleeps(900);
}

void test_cleared_card_and_renamed_nothing() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.answer("/state", resp(200, nothingJson("v1")));
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Nothing);
  r.answer("/frames/v1/ack", resp(204));
  r.assertSleeps(900);
  Rig q(true, WakeCause::Timer, {Shown::Nothing, "v1", true});
  q.up();
  q.answer("/state", resp(200, nothingJson("v2")));
  DrawJob j;
  TEST_ASSERT_FALSE(q.app->takeDraw(j));  // same screen: no refresh
  q.answer("/frames/v2/ack", resp(204));
  q.assertSleeps(900);
}

void test_display_failure_is_reported() {
  Rig r(true, WakeCause::Timer, card("aa"));
  r.up();
  r.frame("bb");
  r.draw(false);
  r.answer("/frames/bb/ack", resp(204));
  TEST_ASSERT_TRUE(r.q.body.find("display refresh failed") != std::string::npos);
  r.assertSleeps(900);
  Rig n(true, WakeCause::Timer, card("aa"));
  n.fr->fail = true;
  n.up();
  n.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  n.answer("/frames/bb/ack", resp(204));
  TEST_ASSERT_TRUE(n.q.body.find("no frame buffer") != std::string::npos);
}

void test_long_press_mid_download_opens_setup() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  TEST_ASSERT_TRUE(r.next());  // a chunk is on its way
  r.app->onLongPress(r.t);
  TEST_ASSERT_TRUE(r.app->takePortalRequest());
  r.app->setWifi(WifiState::Portal, r.t);
  r.app->tick(r.t);
  DrawJob j;
  TEST_ASSERT_FALSE(r.app->takeDraw(j));  // the download still owns the buffer
  r.app->onResponse(resp(-1), r.t);
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::WifiSetup);
  // Back online: the card is fetched again although its version is unchanged.
  r.up();
  r.answer("/state?width=96&height=64&bits=1&rotation=270&wait=0", resp(200, frameJson("aa", 96, 64, 1, 768)));
  TEST_ASSERT_TRUE(r.app->fetching());
}

void test_leaving_the_portal_brings_the_pairing_code_back() {
  Rig r(false, WakeCause::Button);
  r.up();
  r.answer("/pair", resp(200, pairJson()));
  r.draw();
  r.app->onLongPress(r.t);
  TEST_ASSERT_TRUE(r.app->takePortalRequest());
  r.app->setWifi(WifiState::Portal, r.t);
  r.app->tick(r.t);
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::WifiSetup);
  r.t += 60000;
  r.app->setWifi(WifiState::Connecting, r.t);  // "Exit"
  r.app->tick(r.t);
  DrawJob j = r.draw();
  TEST_ASSERT_TRUE(j.screen.screen == Shown::Pairing);
  TEST_ASSERT_EQUAL_STRING("ABCD-EFGH", j.screen.userCode.c_str());
  r.up();
  r.assertAwake();
  TEST_ASSERT_FALSE(r.app->takeDraw(j));  // once
  r.answer("/token", resp(200, "{\"status\":\"pending\"}"));
  // Another server: that code is worthless, so it isn't drawn again.
  r.app->onLongPress(r.t);
  r.app->setWifi(WifiState::Portal, r.t);
  r.app->tick(r.t);
  r.draw();
  r.app->setServer("https://other.example");
  r.up();
  r.app->tick(r.t);
  TEST_ASSERT_FALSE(r.app->takeDraw(j));
  r.answer("/pair", resp(200, pairJson("BCDE-FGHJ")));
  TEST_ASSERT_EQUAL_STRING("BCDE-FGHJ", r.draw().screen.userCode.c_str());
}

void test_an_abandoned_pairing_ends_on_the_unpaired_screen() {
  // The server never answers again, so only the cap ends the pairing.
  Rig r(false, WakeCause::Button);
  r.up();
  r.answer("/pair", resp(200, pairJson()));
  r.draw();
  r.t += 899000;
  r.assertAwake();
  DrawJob j;
  TEST_ASSERT_FALSE(r.app->takeDraw(j));
  r.t += 1000;
  r.assertAwake();
  TEST_ASSERT_TRUE(r.draw().screen.screen == Shown::Unpaired);
  r.assertSleeps(0);  // the code does not come back
}

void test_a_dead_display_backs_off() {
  // Nothing to show, and the panel can't even say that.
  Rig r(true, WakeCause::Button);
  r.up();
  int states = 0, acks = 0;
  uint32_t s = 0;
  while (!r.sleeps(s)) {
    DrawJob j;
    if (r.app->takeDraw(j)) r.app->onDrawn(false, r.t);
    if (r.next()) {
      const bool ack = r.q.path.find("/ack") != std::string::npos;
      (ack ? acks : states)++;
      r.app->onResponse(ack ? resp(204) : resp(200, nothingJson("v0")), r.t);
    }
    r.t += 10;
    TEST_ASSERT_TRUE(r.t < 200000);
  }
  TEST_ASSERT_EQUAL(2, acks);  // one per draw tried
  TEST_ASSERT_GREATER_THAN(2, states);
  TEST_ASSERT_LESS_THAN(12, states);  // was thousands
  TEST_ASSERT_EQUAL(900, s);
  TEST_ASSERT_EQUAL(1, r.app->retained().failStreak);  // not a good wake
}

void test_new_server_drops_the_token() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  TEST_ASSERT_TRUE(r.next());
  r.app->setServer("https://other.example");
  r.app->onResponse(resp(401), r.t);  // the old server's answer is ignored
  TEST_ASSERT_EQUAL(1, r.st.clears);
  r.answer("/pair", resp(200, pairJson()));
}

void test_window_closing_mid_download_lets_it_finish() {
  Rig r(true, WakeCause::Button, card("aa"));
  r.up();
  r.answer("/state", resp(200, frameJson("bb", 96, 64, 1, 768)));
  r.t += 121000;
  r.chunk(0, 300);
  r.assertAwake();
  r.t += 60000;
  r.assertSleeps(900);  // but not forever
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_unconfigured_opens_the_portal_then_sleeps_without_a_timer);
  RUN_TEST(test_pairing_happy_path);
  RUN_TEST(test_pairing_expiry);
  RUN_TEST(test_server_without_the_feature);
  RUN_TEST(test_timed_wake_unchanged);
  RUN_TEST(test_timed_wake_new_card);
  RUN_TEST(test_button_wake_polls_through_the_window);
  RUN_TEST(test_button_during_timed_wake_opens_the_window);
  RUN_TEST(test_401_everywhere_wipes_and_repairs);
  RUN_TEST(test_401_on_a_timed_wake_waits_for_a_press);
  RUN_TEST(test_404_on_the_raster_repolls);
  RUN_TEST(test_404_forever_backs_off);
  RUN_TEST(test_503_keeps_the_image);
  RUN_TEST(test_503_while_awake_retries_and_recovers);
  RUN_TEST(test_416_is_reported_and_not_spun_on);
  RUN_TEST(test_mismatched_frame_is_refused_before_download);
  RUN_TEST(test_short_and_long_chunks_are_retried);
  RUN_TEST(test_offline);
  RUN_TEST(test_429_waits);
  RUN_TEST(test_lost_ack_is_owed_on_the_next_wake);
  RUN_TEST(test_cleared_card_and_renamed_nothing);
  RUN_TEST(test_display_failure_is_reported);
  RUN_TEST(test_long_press_mid_download_opens_setup);
  RUN_TEST(test_leaving_the_portal_brings_the_pairing_code_back);
  RUN_TEST(test_an_abandoned_pairing_ends_on_the_unpaired_screen);
  RUN_TEST(test_a_dead_display_backs_off);
  RUN_TEST(test_new_server_drops_the_token);
  RUN_TEST(test_window_closing_mid_download_lets_it_finish);
  return UNITY_END();
}
