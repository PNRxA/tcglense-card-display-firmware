// Waking, sleeping and the rails that must (or must not) stay on meanwhile.
#pragma once
#include <stdint.h>

#include "wake.h"

namespace tcge {

// First thing in setup(): keep the battery connected, everything unused off.
void powerBegin();
// False: this binary is for the other ESP32-C3 model. Never drive the panel.
bool boardMatchesBuild();
WakeCause wakeCause();
// The last boot ended in a panic, watchdog or brownout.
bool crashedLastTime();
// 0..100, or -1 when unknown.
int batteryPercent();
// Does not return. The panel must already be asleep. timerSeconds 0 = button only.
[[noreturn]] void deepSleep(const SleepPlan& plan);

}  // namespace tcge
