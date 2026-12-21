// Host tests: the chunked raster receiver.
#include <unity.h>

#include <cstring>
#include <vector>

#include "app.h"
#include "fixtures.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

// Darkness (0..max) of pixel (x, y) as the wire says / as the planes hold it.
static int wirePx(const std::vector<uint8_t>& d, const PanelSpec& p, int x, int y) {
  const uint32_t row = rowBytes(p.width, p.bits);
  return p.bits == 1 ? (d[y * row + x / 8] >> (7 - x % 8)) & 1 : (d[y * row + x / 4] >> (6 - 2 * (x % 4))) & 3;
}
static int planePx(const FakeFrames& f, const PanelSpec& p, int x, int y) {
  const uint32_t i = y * rowBytes(p.width, 1) + x / 8;
  const int hi = !((f.hi[i] >> (7 - x % 8)) & 1), lo = !((f.lo[i] >> (7 - x % 8)) & 1);
  return p.bits == 1 ? hi : hi * 2 + lo;
}

static void roundTrip(const PanelSpec& p, uint32_t chunk, size_t piece) {
  FakeFrames f(p);
  std::fill(f.hi.begin(), f.hi.end(), 0x5A);  // whatever was there before
  std::fill(f.lo.begin(), f.lo.end(), 0xA5);
  FrameTarget t;
  f.acquire(t);
  std::vector<uint8_t> d(rasterSize(p));
  uint32_t s = 1;
  for (auto& b : d) b = (uint8_t)((s = s * 1664525u + 1013904223u) >> 24);  // padding bits set too
  RasterReceiver r;
  TEST_ASSERT_TRUE(r.start(p, t));
  for (uint32_t off = 0; off < d.size(); off += chunk) {
    const uint32_t len = d.size() - off < chunk ? d.size() - off : chunk;
    r.beginChunk(off, len);
    for (uint32_t i = 0; i < len; i += piece)
      TEST_ASSERT_TRUE(r.write(&d[off + i], len - i < piece ? len - i : piece));
    TEST_ASSERT_TRUE(r.chunkComplete());
  }
  for (int y = 0; y < p.height; y++)
    for (int x = 0; x < p.width; x++)
      if (wirePx(d, p, x, y) != planePx(f, p, x, y)) TEST_FAIL_MESSAGE("pixel differs");
  // Padding bits always end up white.
  for (int y = 0; y < p.height; y++)
    for (int x = p.width; x < (int)rowBytes(p.width, 1) * 8; x++)
      if (planePx(f, p, x, y) != 0) TEST_FAIL_MESSAGE("padding not white");
}

void test_sizes() {
  TEST_ASSERT_EQUAL(48000, rasterSize({800, 480, 1, 270}));
  TEST_ASSERT_EQUAL(96000, rasterSize({800, 480, 2, 270}));
  TEST_ASSERT_EQUAL(52272, rasterSize({792, 528, 1, 270}));
  TEST_ASSERT_EQUAL(13 * 70, rasterSize({99, 70, 1, 0}));
  TEST_ASSERT_EQUAL(25 * 70, rasterSize({99, 70, 2, 0}));
}
void test_round_trip_1bit() {
  roundTrip({800, 480, 1, 270}, 4096, 1460);
  for (int w = 64; w <= 73; w++) roundTrip({w, 65, 1, 0}, 100, 7);
}
void test_round_trip_2bit() {
  roundTrip({800, 480, 2, 270}, 4096, 1460);
  for (int w = 64; w <= 73; w++) roundTrip({w, 65, 2, 0}, 101, 3);
}
void test_short_and_long_chunks() {
  const PanelSpec p{64, 64, 1, 0};
  FakeFrames f(p);
  FrameTarget t;
  f.acquire(t);
  RasterReceiver r;
  std::vector<uint8_t> d(512, 0xFF);
  TEST_ASSERT_TRUE(r.start(p, t));
  r.beginChunk(0, 100);
  TEST_ASSERT_TRUE(r.write(d.data(), 99));
  TEST_ASSERT_FALSE(r.chunkComplete());
  r.beginChunk(0, 100);
  TEST_ASSERT_FALSE(r.write(d.data(), 101));
  TEST_ASSERT_TRUE(r.overflowed());
  TEST_ASSERT_FALSE(r.chunkComplete());
  TEST_ASSERT_EQUAL_HEX8(0x00, f.hi[99]);
  TEST_ASSERT_EQUAL_HEX8(0xFF, f.hi[100]);  // nothing written past the chunk
  r.beginChunk(500, 100);                    // clipped to the frame
  TEST_ASSERT_FALSE(r.write(d.data(), 13));
  TEST_ASSERT_EQUAL(12, r.received());
}
void test_bad_panels() {
  FakeFrames f({64, 64, 1, 0});
  FrameTarget t;
  f.acquire(t);
  RasterReceiver r;
  for (PanelSpec p : {PanelSpec{63, 64, 1, 0}, PanelSpec{64, 1601, 1, 0}, PanelSpec{1600, 1600, 1, 0},
                      PanelSpec{64, 64, 4, 0}, PanelSpec{64, 64, 1, 45}})
    TEST_ASSERT_FALSE(r.start(p, t));
  t.lo = nullptr;
  TEST_ASSERT_TRUE(r.start({64, 64, 1, 0}, t));
  TEST_ASSERT_FALSE(r.start({64, 64, 2, 0}, t));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_sizes);
  RUN_TEST(test_round_trip_1bit);
  RUN_TEST(test_round_trip_2bit);
  RUN_TEST(test_short_and_long_chunks);
  RUN_TEST(test_bad_panels);
  return UNITY_END();
}
