// Host tests: URLs, request bodies, response parsing.
#include <unity.h>

#include "app.h"
#include "fixtures.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

void test_url_normalises() {
  BaseUrl u = normalizeBaseUrl("  HTTPS://TCGLense.com/  ");
  TEST_ASSERT_TRUE(u.ok && u.https);
  TEST_ASSERT_EQUAL_STRING("https://tcglense.com", u.url.c_str());
  u = normalizeBaseUrl("http://192.168.1.20:8080");
  TEST_ASSERT_TRUE(u.ok && !u.https);
  TEST_ASSERT_EQUAL_STRING("https://example.org/tcg", normalizeBaseUrl("https://example.org//tcg///").url.c_str());
  for (const char* b : {"", "tcglense.com", "ftp://x.com", "https://", "https://a b.com", "https://x.com?q=1",
                        "https://user@x.com", "https://x.com:0", "https://x.com:99999"})
    TEST_ASSERT_FALSE_MESSAGE(normalizeBaseUrl(b).ok, b);
}

void test_paths() {
  const PanelSpec p{800, 480, 1, 270};
  TEST_ASSERT_EQUAL_STRING("https://t.example/api/card-displays/device/pair",
                           deviceUrl("https://t.example", pairPath()).c_str());
  TEST_ASSERT_EQUAL_STRING("/state?width=800&height=480&bits=1&rotation=270&wait=0", statePath(p, "", -4, -1).c_str());
  TEST_ASSERT_EQUAL_STRING(
      "/state?width=800&height=480&bits=1&rotation=270&have=9f2c41d07a3be815&wait=25&battery=87",
      statePath(p, "9f2c41d07a3be815", 30, 87).c_str());
  TEST_ASSERT_EQUAL_STRING("/state?width=792&height=528&bits=2&rotation=0&have=a%2Bb%26c&wait=3&battery=100",
                           statePath({792, 528, 2, 0}, "a+b&c", 3, 250).c_str());
  TEST_ASSERT_EQUAL_STRING("/frames/41ab/raster?offset=4096&limit=4096", rasterPath("41ab", 4096, 4096).c_str());
  TEST_ASSERT_EQUAL_STRING("/frames/a%2Fb/ack", ackPath("a/b").c_str());
}

void test_pair_and_token() {
  std::string err;
  TEST_ASSERT_EQUAL_STRING("{\"model\":\"xteink-x4-pro\",\"firmware\":\"0.1.0\"}",
                           pairRequestBody("xteink-x4-pro", "0.1.0").c_str());
  PairInfo p;
  std::string b = pairJson("abcd-efgh");
  TEST_ASSERT_TRUE(parsePairResponse(b.data(), b.size(), p, err));
  TEST_ASSERT_EQUAL_STRING("ABCD-EFGH", p.userCode.c_str());
  TEST_ASSERT_EQUAL(5, p.intervalSec);
  b = "{\"device_secret\":\"x\",\"user_code\":\"ABCD-EFG1\",\"verification_url\":\"u\"}";
  TEST_ASSERT_FALSE(parsePairResponse(b.data(), b.size(), p, err));
  TokenInfo t;
  b = "{\"status\":\"pending\"}";
  TEST_ASSERT_TRUE(parseTokenResponse(b.data(), b.size(), t, err));
  TEST_ASSERT_TRUE(t.status == TokenStatus::Pending);
  b = approvedJson();
  TEST_ASSERT_TRUE(parseTokenResponse(b.data(), b.size(), t, err));
  TEST_ASSERT_EQUAL_STRING(kToken.c_str(), t.token.c_str());
  TEST_ASSERT_EQUAL(12, (int)t.deviceId);
  b = "{\"status\":\"approved\",\"token\":\"tcgd_abc\",\"device_id\":1}";  // another kind's token
  TEST_ASSERT_FALSE(parseTokenResponse(b.data(), b.size(), t, err));
  TEST_ASSERT_FALSE(isValidDeviceToken("tcge_"));
}

void test_state() {
  StateInfo s;
  std::string err, b = nothingJson("9f2c", 5);
  TEST_ASSERT_TRUE(parseStateResponse(b.data(), b.size(), s, err));
  TEST_ASSERT_FALSE(s.hasFrame);
  TEST_ASSERT_EQUAL(60, s.checkSeconds);
  b = frameJson("41ab", 800, 480, 1, 48000, 999999);
  TEST_ASSERT_TRUE(parseStateResponse(b.data(), b.size(), s, err));
  TEST_ASSERT_TRUE(s.hasFrame);
  TEST_ASSERT_EQUAL(86400, s.checkSeconds);
  TEST_ASSERT_TRUE(frameMatchesPanel(s.frame, {800, 480, 1, 270}));
  TEST_ASSERT_FALSE(frameMatchesPanel(s.frame, {792, 528, 1, 270}));
  TEST_ASSERT_FALSE(frameMatchesPanel(s.frame, {800, 480, 2, 270}));
  s.frame.size = 47999;
  TEST_ASSERT_FALSE(frameMatchesPanel(s.frame, {800, 480, 1, 270}));
  b = "{\"version\":\"9f2c\",\"frame\":null}";
  TEST_ASSERT_TRUE(parseStateResponse(b.data(), b.size(), s, err));
  TEST_ASSERT_EQUAL(900, s.checkSeconds);
  for (const char* bad : {"", "[]", "{\"frame\":null}", "{\"version\":\"\",\"frame\":null}", "{\"version\":\"v\"}",
                          "{\"version\":\"v\",\"frame\":{\"width\":800}}", "{\"version\":\"v\",\"frame\":7}",
                          "{\"version\":\"v\",\"frame\":{\"width\":-1,\"height\":1,\"bits\":1,\"size\":1}}"}) {
    std::string x = bad;
    TEST_ASSERT_FALSE_MESSAGE(parseStateResponse(x.data(), x.size(), s, err), bad);
  }
}

void test_ack_body() {
  TEST_ASSERT_EQUAL_STRING("{\"status\":\"shown\"}", ackBody(true, "").c_str());
  TEST_ASSERT_EQUAL_STRING("{\"status\":\"failed\",\"detail\":\"no\"}", ackBody(false, "no").c_str());
  TEST_ASSERT_TRUE(ackBody(false, std::string(500, 'x')).size() < 240);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_url_normalises);
  RUN_TEST(test_paths);
  RUN_TEST(test_pair_and_token);
  RUN_TEST(test_state);
  RUN_TEST(test_ack_body);
  return UNITY_END();
}
