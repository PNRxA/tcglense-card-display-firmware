// What differs between the supported models, chosen by the build environment.
// Pins, the panel controller and the battery gauge come from the FreeInk SDK's
// board profiles (third_party/freeink-sdk/libs/hardware/BoardConfig); this file
// only holds what the SDK leaves to its user.
//
// "CP" = CrossPoint Reader, "SDK" = FreeInk SDK: sources read, not devices
// tested. Everything here is UNVERIFIED on hardware by this project.
#pragma once
#include <stdint.h>

#if defined(BOARD_XTEINK_X4_PRO)
#define BOARD_MODEL "xteink-x4-pro"
// GPIO3 power, GPIO7 right (SDK, "confirmed on hardware"). GPIO0 (left) works
// as a button while awake but is a boot strap, so it doesn't wake the device.
constexpr uint64_t kWakePins = (1ULL << 3) | (1ULL << 7);
#elif defined(BOARD_XTEINK_X4_CLASSIC)
#define BOARD_MODEL "xteink-x4-classic"
// Power 3, right side 7, bottom keys 5/2/8/9 (SDK). GPIO0 left out as above.
constexpr uint64_t kWakePins =
    (1ULL << 3) | (1ULL << 7) | (1ULL << 5) | (1ULL << 2) | (1ULL << 8) | (1ULL << 9);
#elif defined(BOARD_XTEINK_X4)
#define BOARD_MODEL "xteink-x4"
#define BOARD_C3 1
// The other keys are ADC resistor ladders: they can't wake an ESP32-C3.
constexpr uint64_t kWakePins = 1ULL << 3;
#elif defined(BOARD_XTEINK_X3)
#define BOARD_MODEL "xteink-x3"
#define BOARD_C3 1
#define BOARD_IS_X3 1
constexpr uint64_t kWakePins = 1ULL << 3;
#else
#error "No board selected: build one of the environments in platformio.ini"
#endif

// The panel in native scan order: landscape, held portrait.
#ifdef BOARD_IS_X3
constexpr int kPanelWidth = 792, kPanelHeight = 528;
#else
constexpr int kPanelWidth = 800, kPanelHeight = 480;
#endif

// Clockwise turn from the upright portrait image to the native scan. CP's
// default "Portrait" maps logical (x, y) to native (y, H-1-x)
// (lib/GfxRenderer/GfxRenderer.cpp, rotateCoordinates), i.e. the top-left
// corner lands bottom-left: 270 degrees clockwise. (Its comment there says "90
// degrees clockwise"; the arithmetic says otherwise.) Upside down? Use 90.
#ifndef TCGE_PANEL_ROTATION
#define TCGE_PANEL_ROTATION 270
#endif

#if defined(BOARD_C3)
// GPIO13 gates the battery MOSFET on the X4 (SDK BoardConfig.h; CP drives it
// LOW to power off - HalPowerManager.cpp, "the battery power-off" - and treats
// the X3 the same). LOW would also kill the wake timer, so this firmware holds
// it HIGH through deep sleep. The SDK also calls it the X3's SD-card rail:
// there the price is a powered SD card while asleep.
constexpr int kBatteryLatchPin = 13;
#else
constexpr int kBatteryLatchPin = -1;
#endif
