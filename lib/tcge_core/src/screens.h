// The status screens (everything that isn't a card).
#pragma once
#include <string>

#include "canvas.h"
#include "platform.h"

namespace tcge {

struct ScreenModel {
  Shown screen = Shown::Unknown;
  std::string server;           // shown without its scheme
  std::string deviceName;       // Nothing
  std::string userCode;         // Pairing
  std::string verificationUrl;  // Pairing (the QR)
  std::string apSsid, apPassword, apIp;  // WifiSetup
};

void renderScreen(const ScreenModel& m, Canvas& c);

}  // namespace tcge
