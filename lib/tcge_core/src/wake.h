// When to sleep and for how long. Pure arithmetic; the App decides *whether*
// a wake went well, this decides what that means for the battery.
#pragma once
#include <stdint.h>

namespace tcge {

enum class WakeCause { ColdBoot, Button, Timer };

constexpr uint32_t kDefaultCheckSeconds = 900;
constexpr uint32_t kMinCheckSeconds = 60;
constexpr uint32_t kMaxCheckSeconds = 86400;
constexpr uint32_t kMaxFailureSleepSeconds = 4 * 3600;

// next_check_seconds as received -> what we use.
uint32_t clampCheckSeconds(long long seconds);

// Sleep after `streak` consecutive failed wakes (>= 1): the normal interval,
// doubling per further failure up to 4 h, so a dead router doesn't flatten the
// battery. Never shorter than the normal interval.
uint32_t failureSleepSeconds(uint32_t checkSeconds, uint32_t streak);

struct SleepPlan {
  uint32_t timerSeconds = 0;  // 0 = no timer: only a button wakes the device
};

// Survives deep sleep (RTC memory), not a power cut.
struct Retained {
  uint32_t failStreak = 0;
  uint32_t checkSeconds = kDefaultCheckSeconds;
};

// Turns the level "is any button down" into press and long-press events.
class ButtonTracker {
 public:
  enum class Event { None, Press, LongPress };
  explicit ButtonTracker(uint32_t longMs) : longMs_(longMs) {}
  Event update(bool down, uint64_t nowMs);

 private:
  uint32_t longMs_;
  bool down_ = false, fired_ = false;
  uint64_t since_ = 0;
};

}  // namespace tcge
