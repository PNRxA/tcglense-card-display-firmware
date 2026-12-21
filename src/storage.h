// Settings kept in NVS (flash) under the "tcge" namespace. Wi-Fi credentials
// are stored separately by the ESP32 Wi-Fi driver (WiFiManager saves them).
#pragma once
#include <string>

#include "platform.h"

namespace tcge {

class NvsStorage : public Storage {
 public:
  void load(StoredSettings& s, ShownState& shown, std::string& apPassword);
  void saveServer(const std::string& server);
  void saveApPassword(const std::string& pw);
  void saveCredential(const std::string& token, const std::string& server, long long deviceId,
                      const std::string& name) override;
  void clearCredential() override;
  void saveShown(const ShownState& s) override;
};

}  // namespace tcge
