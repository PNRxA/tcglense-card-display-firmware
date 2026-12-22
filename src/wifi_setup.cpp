#include "wifi_setup.h"

#include <WiFi.h>

#include "url.h"

namespace tcge {

void WifiSetup::begin(const std::string& apSsid, const std::string& apPassword, const std::string& serverUrl) {
  apSsid_ = apSsid;
  apPassword_ = apPassword;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  server_ = new WiFiManagerParameter("server", "TCGLense server URL (https://..., or http:// on your LAN)",
                                     serverUrl.c_str(), (int)kMaxBaseUrlLen);
  wm_.addParameter(server_);
  wm_.setTitle("TCGLense card display");
  wm_.setConfigPortalBlocking(false);
  wm_.setConnectTimeout(20);
  // Only Wi-Fi + info + exit. Never the OTA "update" page or "erase": the
  // portal must not be a way to flash firmware or wipe the device. The menu only
  // hides the links - WiFiManager serves those routes regardless - so
  // blockRoutes() takes them over first.
  std::vector<const char*> menu = {"wifi", "info", "exit"};
  wm_.setMenu(menu);
  wm_.setShowInfoUpdate(false);
  wm_.setShowInfoErase(false);
  wm_.setWebServerCallback([this]() { blockRoutes(); });
  wm_.setSaveParamsCallback([this]() {
    serverSubmitted_ = true;
    submittedMs_ = millis();
  });
  saved_ = wm_.getWiFiIsSaved();
  if (saved_) WiFi.begin();
}

// Called by WiFiManager on its new web server before it adds its own routes. The
// server gives a request, uploads included, to the first handler that matches,
// and these have no upload callback: a posted image is read and dropped.
// UNVERIFIED on hardware: read in the pinned WiFiManager 2.0.17 and
// arduino-esp32 sources; check it again when either is updated.
void WifiSetup::blockRoutes() {
  for (const char* route : {R_update, R_updatedone, R_erase}) {
    wm_.server->on(route, HTTP_ANY, [this]() { wm_.server->send(403, "text/plain", "Not available"); });
  }
}

void WifiSetup::openPortal() {
  if (portal_) return;
  // Asked for by hand while online: drop the old network first, or its being
  // connected would look like the setup having succeeded.
  WiFi.setAutoReconnect(false);
  WiFi.disconnect();
  for (int i = 0; i < 50 && WiFi.status() == WL_CONNECTED; i++) delay(20);
  submittedMs_ = 0;
  wm_.startConfigPortal(apSsid_.c_str(), apPassword_.c_str());
  portal_ = true;
}

void WifiSetup::closePortal() {
  if (wm_.getConfigPortalActive()) wm_.stopConfigPortal();
  portal_ = false;
  saved_ = wm_.getWiFiIsSaved();
  WiFi.setAutoReconnect(true);
}

WifiState WifiSetup::process() {
  const bool up = WiFi.status() == WL_CONNECTED;
  if (portal_) {
    wm_.process();
    if (up) {
      closePortal();
      return WifiState::Up;
    }
    // "Exit" pressed, or only the server URL was changed: back to the saved
    // network if there is one.
    const bool closed = !wm_.getConfigPortalActive();
    const bool onlyServer = submittedMs_ != 0 && millis() - submittedMs_ > 25000;
    if (closed || onlyServer) {
      closePortal();
      if (saved_) {
        WiFi.mode(WIFI_STA);
        WiFi.begin();
      }
    }
    if (portal_) return WifiState::Portal;
  }
  if (up) return WifiState::Up;
  return saved_ ? WifiState::Connecting : WifiState::Unconfigured;
}

bool WifiSetup::takeSubmittedServer(std::string& out) {
  if (!serverSubmitted_ || server_ == nullptr) return false;
  serverSubmitted_ = false;
  out = server_->getValue();
  return true;
}

void WifiSetup::off() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

}  // namespace tcge
