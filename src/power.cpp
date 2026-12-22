#include "power.h"

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <BoardConfig.h>
#include <PowerManager.h>
#include <XteinkDetect.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>

#include "board.h"

namespace tcge {

namespace {

void driveAndHold(int pin, int level) {
  if (pin < 0) return;
  const auto g = (gpio_num_t)pin;
  // Set the level before letting go of an earlier hold, so a latch that is
  // already HIGH never dips: on the X4 a dip is a power cut.
  gpio_set_level(g, level);
  pinMode(pin, OUTPUT);
  digitalWrite(pin, level);
  gpio_hold_dis(g);
  gpio_hold_en(g);
}

}  // namespace

void powerBegin() {
  // The C3's battery latch first, without the dip the SDK's own
  // holdPowerRails() allows; that call then covers the S3's GPIO1 rail.
  if (kBatteryLatchPin >= 0) {
    driveAndHold(kBatteryLatchPin, HIGH);
  } else {
    BoardConfig::holdPowerRails();
  }
  const auto& b = BoardConfig::ACTIVE;
  // Touch is unused: keep its controller unpowered (X4 Pro: GPIO2, active LOW).
  if (b.touch.powerEnable >= 0) driveAndHold(b.touch.powerEnable, b.touch.powerEnableActiveHigh ? LOW : HIGH);
#if !defined(BOARD_C3)
  // So is the SD card, which has its own bus on the S3 models (X4 Pro GPIO5,
  // X4 Classic GPIO6, active LOW).
  if (b.sd.powerEnable >= 0) driveAndHold(b.sd.powerEnable, b.sd.powerActiveHigh ? LOW : HIGH);
#endif
  // And the front light (X4 Pro: GPIO8 cool, GPIO9 warm, active HIGH). Plain
  // pins, held through sleep; no PWM is ever started.
  const auto& f = b.frontlight;
  if (f.gpio >= 0) driveAndHold(f.gpio, f.activeHigh ? LOW : HIGH);
  if (f.gpioWarm >= 0) driveAndHold(f.gpioWarm, f.activeHigh ? LOW : HIGH);
}

BoardCheck checkBoard() {
#if defined(BOARD_C3)
  // X3 and X4 share the chip but not the panel. The probe looks for the X3's
  // I2C parts. UNVERIFIED on hardware: that it tells them apart.
  const freeink::XteinkVerdict v = freeink::detectXteinkVerdict();
  if (v == freeink::XteinkVerdict::Inconclusive) return BoardCheck::Unsure;
#ifdef BOARD_IS_X3
  const auto mine = freeink::XteinkVerdict::X3Confirmed;
#else
  const auto mine = freeink::XteinkVerdict::X4Confirmed;
#endif
  return v == mine ? BoardCheck::Match : BoardCheck::Wrong;
#else
  // UNVERIFIED on hardware: nothing tells an X4 Pro from an X4 Classic here.
  return BoardCheck::Match;
#endif
}

WakeCause wakeCause() {
  switch (esp_sleep_get_wakeup_cause()) {
    case ESP_SLEEP_WAKEUP_TIMER:
      return WakeCause::Timer;
    case ESP_SLEEP_WAKEUP_GPIO:
    case ESP_SLEEP_WAKEUP_EXT1:
      return WakeCause::Button;
    default:
      return WakeCause::ColdBoot;
  }
}

bool crashedLastTime() {
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
      return true;
    default:
      return false;
  }
}

int batteryPercent() {
  // X4: ADC on GPIO0; X3: BQ27220; X4 Pro/Classic: CW2017 (all SDK profiles).
  // UNVERIFIED on hardware: the accuracy of each curve.
  static const BatteryMonitor monitor;
  uint16_t p = 0;
  if (!monitor.readPercentageChecked(p)) return -1;
  return p > 100 ? 100 : (int)p;
}

void deepSleep(const SleepPlan& plan) {
#if defined(BOARD_C3)
  // Not the SDK's powerDownRailsForSleep(): on the X3 profile that drives
  // GPIO13 LOW (see kBatteryLatchPin). RESET stays HIGH so the panel controller
  // can't leave its own deep sleep.
  driveAndHold(BoardConfig::ACTIVE.display.rst, HIGH);
  driveAndHold(kBatteryLatchPin, HIGH);
#else
  // The master rail (GPIO1) must not float while asleep; then touch and SD off,
  // panel RESET HIGH.
  driveAndHold(BoardConfig::ACTIVE.power.latch0, HIGH);
  freeink::PowerManager::powerDownRailsForSleep();
#endif
  // A button still held would wake the device at once.
  const uint32_t t0 = millis();
  while (digitalRead(3) == LOW && millis() - t0 < 30000) delay(20);
#if !defined(BOARD_C3)
  for (int pin = 0; pin < 22; pin++) {
    if ((kWakePins >> pin) & 1) pinMode(pin, INPUT_PULLUP);
  }
#else
  pinMode(3, INPUT_PULLUP);
#endif
  freeink::PowerManager::armWakeOnPins(kWakePins, /*wakeLow=*/true);
  if (plan.timerSeconds > 0) esp_sleep_enable_timer_wakeup((uint64_t)plan.timerSeconds * 1000000ULL);
  log_i("sleeping for %u s (0 = until a button)", (unsigned)plan.timerSeconds);
  Serial.flush();
  freeink::PowerManager::deepSleep();
}

}  // namespace tcge
