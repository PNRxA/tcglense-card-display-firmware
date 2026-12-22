// Host tests: where a response body ends, and when to stop waiting for it.
#include <unity.h>

#include <cstring>

#include "http_body.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

// A kept-alive connection: hands out `wire` in pieces, then stays silent, unless
// `hangsUp`. Time passes only in idle(), and `dripMs` per read.
struct FakeSource : ByteSource {
  std::string wire;
  bool hangsUp = false;
  size_t piece = 512;
  uint32_t dripMs = 0;
  uint64_t t = 1000;
  int reads = 0;
  explicit FakeSource(std::string w) : wire(std::move(w)) {}
  int read(uint8_t* buf, size_t max) override {
    reads++;
    t += dripMs;
    if (wire.empty()) return hangsUp ? -1 : 0;
    size_t n = wire.size() < max ? wire.size() : max;
    if (n > piece) n = piece;
    memcpy(buf, wire.data(), n);
    wire.erase(0, n);
    return (int)n;
  }
  uint64_t nowMs() override { return t; }
  void idle() override {
    t += 2;
    TEST_ASSERT_TRUE_MESSAGE(t < 1000000, "waits forever");
  }
};

struct Got {
  std::string body;
  bool complete, reusable;
  uint64_t ms;
  int reads;
};
static Got get(int status, long long len, bool chunked, FakeSource s, size_t max = 4096) {
  Got g;
  StringSink sink(g.body, max);
  BodyReader b(status, len, chunked, sink);
  g.reusable = readBody(b, s, 15000);
  g.complete = b.complete();
  g.ms = s.t - 1000;
  g.reads = s.reads;
  return g;
}

// The ack's answer: 204, no Content-Length, and the server keeps the connection.
void test_no_body_is_not_waited_for() {
  for (int status : {204, 304, 100}) {
    for (long long len : {-1, 0, 5}) {
      const Got g = get(status, len, false, FakeSource(""));
      TEST_ASSERT_TRUE(g.complete && g.reusable);
      TEST_ASSERT_EQUAL(0, g.reads);
      TEST_ASSERT_EQUAL(0, (int)g.ms);
    }
  }
  TEST_ASSERT_EQUAL(0, get(204, -1, true, FakeSource("")).reads);
  TEST_ASSERT_TRUE(get(200, 0, false, FakeSource("")).reusable);
}

void test_content_length() {
  Got g = get(200, 5, false, FakeSource("hello"));
  TEST_ASSERT_TRUE(g.complete && g.reusable);
  TEST_ASSERT_EQUAL_STRING("hello", g.body.c_str());
  TEST_ASSERT_EQUAL(0, (int)g.ms);
  // Never a byte past the end.
  FakeSource two("helloHTTP/1.1");
  std::string out;
  StringSink sink(out, 99);
  BodyReader b(200, 5, false, sink);
  TEST_ASSERT_TRUE(readBody(b, two, 1000));
  TEST_ASSERT_EQUAL_STRING("HTTP/1.1", two.wire.c_str());
  // Cut off, by a hang-up and by silence.
  FakeSource cut("hel");
  cut.hangsUp = true;
  g = get(200, 5, false, cut);
  TEST_ASSERT_FALSE(g.complete || g.reusable);
  g = get(200, 5, false, FakeSource("hel"));
  TEST_ASSERT_FALSE(g.complete || g.reusable);
  TEST_ASSERT_EQUAL(15000, (int)g.ms);
}

void test_no_length_is_bounded() {
  FakeSource s("{\"a\":1}");
  s.hangsUp = true;
  Got g = get(500, -1, false, s);
  TEST_ASSERT_TRUE(g.complete);
  TEST_ASSERT_FALSE(g.reusable);
  TEST_ASSERT_EQUAL_STRING("{\"a\":1}", g.body.c_str());
  // The server never hangs up.
  g = get(500, -1, false, FakeSource("{\"a\":1}"));
  TEST_ASSERT_FALSE(g.complete || g.reusable);
  TEST_ASSERT_EQUAL(15000, (int)g.ms);
  // It drips: the limit is for the whole body, not per read.
  FakeSource drip(std::string(4000, 'x'));
  drip.piece = 1;
  drip.dripMs = 1000;
  g = get(200, 4000, false, drip);
  TEST_ASSERT_FALSE(g.complete);
  TEST_ASSERT_EQUAL(15000, (int)g.ms);
}

void test_chunked() {
  const char* wire = "4\r\nWiki\r\nA;x=\"y\"\r\n0123456789\r\n0\r\nX-T: 1\r\n\r\n";
  for (size_t piece : {1, 3, 512}) {
    FakeSource s(wire);
    s.piece = piece;
    const Got g = get(200, 3, true, s);  // chunked beats a Content-Length
    TEST_ASSERT_TRUE(g.complete && g.reusable);
    TEST_ASSERT_EQUAL_STRING("Wiki0123456789", g.body.c_str());
  }
  for (const char* bad : {"\r\n", "zz\r\n", "2\r\nabcd\r\n0\r\n\r\n", "123456789\r\n", "-1\r\n"}) {
    const Got g = get(200, -1, true, FakeSource(bad));
    TEST_ASSERT_FALSE_MESSAGE(g.complete, bad);
    TEST_ASSERT_EQUAL_MESSAGE(0, (int)g.ms, bad);
  }
  TEST_ASSERT_EQUAL(15000, (int)get(200, -1, true, FakeSource("4\r\nWi")).ms);
}

void test_too_much_is_refused() {
  for (int i = 0; i < 3; i++) {
    const std::string big(20, 'x');
    const Got g = get(200, i == 0 ? 20 : -1, i == 2, FakeSource(i == 2 ? "14\r\n" + big + "\r\n0\r\n\r\n" : big), 10);
    TEST_ASSERT_FALSE(g.complete || g.reusable);
    TEST_ASSERT_EQUAL(0, (int)g.ms);
  }
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_no_body_is_not_waited_for);
  RUN_TEST(test_content_length);
  RUN_TEST(test_no_length_is_bounded);
  RUN_TEST(test_chunked);
  RUN_TEST(test_too_much_is_refused);
  return UNITY_END();
}
