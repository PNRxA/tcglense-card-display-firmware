#include "wake.h"

namespace tcge {

uint32_t clampCheckSeconds(long long s) {
  if (s < (long long)kMinCheckSeconds) return kMinCheckSeconds;
  if (s > (long long)kMaxCheckSeconds) return kMaxCheckSeconds;
  return (uint32_t)s;
}

uint32_t failureSleepSeconds(uint32_t checkSeconds, uint32_t streak) {
  const uint32_t base = clampCheckSeconds(checkSeconds);
  const uint32_t cap = base > kMaxFailureSleepSeconds ? base : kMaxFailureSleepSeconds;
  uint64_t d = base;
  for (uint32_t i = 1; i < streak && d < cap; i++) d *= 2;
  return d > cap ? cap : (uint32_t)d;
}

ButtonTracker::Event ButtonTracker::update(bool down, uint64_t nowMs) {
  if (!down) {
    down_ = false;
    return Event::None;
  }
  if (!down_) {
    down_ = true;
    fired_ = false;
    since_ = nowMs;
    return Event::Press;
  }
  if (!fired_ && nowMs - since_ >= longMs_) {
    fired_ = true;
    return Event::LongPress;
  }
  return Event::None;
}

}  // namespace tcge
