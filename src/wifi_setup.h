// Wi-Fi provisioning without an app: a WiFiManager captive portal on the
// display's own hotspot, with an extra field for the TCGLense server URL.
#pragma once
#include <WiFiManager.h>

#include <string>

#include "app.h"

namespace tcge {

class WifiSetup {
 public:
  void begin(const std::string& apSsid, const std::string& apPassword, const std::string& serverUrl);
  // Call every loop.
  WifiState process();
  void openPortal();
  // A server URL was submitted in the portal since the last call.
  bool takeSubmittedServer(std::string& out);
  void off();

 private:
  void closePortal();
  void blockRoutes();
  WiFiManager wm_;
  WiFiManagerParameter* server_ = nullptr;
  std::string apSsid_, apPassword_;
  bool saved_ = false;  // a network is stored
  bool portal_ = false;
  bool serverSubmitted_ = false;
  uint32_t submittedMs_ = 0;
};

}  // namespace tcge
