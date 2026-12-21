// Host tests: canvas rotation and the status screens.
#include <unity.h>

#include "app.h"
#include "fixtures.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

static bool nativeBlack(const FakeFrames& f, const PanelSpec& p, int x, int y) {
  return !((f.hi[y * rowBytes(p.width, 1) + x / 8] >> (7 - x % 8)) & 1);
}

// The contract: the upright image is rotated CLOCKWISE by `rotation` to give
// the native raster. Turning clockwise by 90 sends the top-left corner to the
// top right, 180 to the bottom right, 270 to the bottom left.
void test_rotation_matches_the_contract() {
  struct { int rot, x, y; } want[] = {{0, 0, 0}, {90, 159, 0}, {180, 159, 95}, {270, 0, 95}};
  for (auto& c : want) {
    PanelSpec p{160, 96, 1, c.rot};
    FakeFrames f(p);
    FrameTarget t;
    f.acquire(t);
    Canvas cv(p, t);
    TEST_ASSERT_EQUAL(c.rot % 180 ? 96 : 160, cv.width());
    cv.clear();
    cv.setPixel(0, 0, true);
    TEST_ASSERT_TRUE(nativeBlack(f, p, c.x, c.y));
    TEST_ASSERT_TRUE(cv.isBlack(0, 0));
    int n = 0;
    for (int y = 0; y < 96; y++)
      for (int x = 0; x < 160; x++) n += nativeBlack(f, p, x, y);
    TEST_ASSERT_EQUAL(1, n);
  }
}

static int ink(const Canvas& c, int x0, int y0, int x1, int y1) {
  int n = 0;
  for (int y = y0; y < y1; y++)
    for (int x = x0; x < x1; x++) n += c.isBlack(x, y);
  return n;
}

void test_every_screen_fits() {
  ScreenModel m;
  m.server = "https://a-rather-long-self-hosted-name.tcglense.example.org/prefix";
  m.deviceName = "The long display on the kitchen shelf (40)";
  m.userCode = "WWWW-WWWW";
  m.verificationUrl = m.server + "/card-displays/pair?code=WWWW-WWWW";
  m.apSsid = "TCGLense-Card-ABCD";
  m.apPassword = "abcdefghjk";
  m.apIp = "192.168.4.1";
  for (PanelSpec p : {PanelSpec{800, 480, 1, 270}, PanelSpec{792, 528, 1, 270}}) {
    FakeFrames f(p);
    FrameTarget t;
    f.acquire(t);
    Canvas c(p, t);
    for (int s = (int)Shown::Nothing; s <= (int)Shown::Error; s++) {
      m.screen = (Shown)s;
      renderScreen(m, c);
      TEST_ASSERT_TRUE(ink(c, 0, 80, c.width(), c.height()) > 1000);
      TEST_ASSERT_EQUAL_MESSAGE(0, ink(c, 0, 80, 8, c.height()), "left margin");
      TEST_ASSERT_EQUAL_MESSAGE(0, ink(c, c.width() - 8, 80, c.width(), c.height()), "right margin");
      TEST_ASSERT_EQUAL_MESSAGE(0, ink(c, 0, c.height() - 8, c.width(), c.height()), "bottom margin");
    }
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_rotation_matches_the_contract);
  RUN_TEST(test_every_screen_fits);
  return UNITY_END();
}
