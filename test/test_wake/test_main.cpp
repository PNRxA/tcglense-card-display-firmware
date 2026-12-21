// Host tests: wake policy, buttons, backoff.
#include <unity.h>

#include "backoff.h"
#include "wake.h"

using namespace tcge;
void setUp() {}
void tearDown() {}

void test_clamp() {
  TEST_ASSERT_EQUAL(60, clampCheckSeconds(-5));
  TEST_ASSERT_EQUAL(60, clampCheckSeconds(59));
  TEST_ASSERT_EQUAL(900, clampCheckSeconds(900));
  TEST_ASSERT_EQUAL(86400, clampCheckSeconds(86401));
}

void test_failure_sleep() {
  TEST_ASSERT_EQUAL(900, failureSleepSeconds(900, 1));
  TEST_ASSERT_EQUAL(1800, failureSleepSeconds(900, 2));
  TEST_ASSERT_EQUAL(7200, failureSleepSeconds(900, 4));
  TEST_ASSERT_EQUAL(14400, failureSleepSeconds(900, 1000000));
  TEST_ASSERT_EQUAL(86400, failureSleepSeconds(86400, 3));  // never sooner than asked
}

void test_buttons() {
  ButtonTracker b(5000);
  using E = ButtonTracker::Event;
  TEST_ASSERT_TRUE(b.update(false, 0) == E::None);
  TEST_ASSERT_TRUE(b.update(true, 10) == E::Press);
  TEST_ASSERT_TRUE(b.update(true, 5009) == E::None);
  TEST_ASSERT_TRUE(b.update(true, 5010) == E::LongPress);
  TEST_ASSERT_TRUE(b.update(true, 20000) == E::None);
  TEST_ASSERT_TRUE(b.update(false, 20001) == E::None);
  TEST_ASSERT_TRUE(b.update(true, 20002) == E::Press);
}

void test_backoff() {
  Backoff b(2000, 60000);
  uint32_t want[] = {2000, 4000, 8000, 16000, 32000, 60000, 60000};
  for (uint32_t w : want) {
    TEST_ASSERT_EQUAL(w, b.ceilingMs());
    uint32_t d = b.nextDelayMs(0xDEADBEEF);
    TEST_ASSERT_TRUE(d >= w / 2 && d <= w);
  }
  b.reset();
  TEST_ASSERT_EQUAL(2000, b.ceilingMs());
  TEST_ASSERT_EQUAL(120, parseRetryAfter("120", 5, 600));
  TEST_ASSERT_EQUAL(5, parseRetryAfter("Wed, 21 Oct", 5, 600));
  TEST_ASSERT_EQUAL(600, parseRetryAfter("99999999999", 5, 600));
  TEST_ASSERT_TRUE(classifyStatus(416) == HttpOutcome::RangeEnd);
  TEST_ASSERT_TRUE(classifyStatus(503) == HttpOutcome::Transient);
  TEST_ASSERT_TRUE(classifyStatus(-1) == HttpOutcome::Transient);
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_clamp);
  RUN_TEST(test_failure_sleep);
  RUN_TEST(test_buttons);
  RUN_TEST(test_backoff);
  return UNITY_END();
}
