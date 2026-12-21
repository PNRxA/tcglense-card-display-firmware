// tcge::Transport over HTTPClient: one kept-alive HTTP(S) connection,
// certificates verified against the embedded Mozilla CA bundle for https://
// servers. A binary body is streamed to the request's sink, never buffered.
#pragma once
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>

#include <string>

#include "platform.h"

namespace tcge {

class HttpsTransport : public Transport {
 public:
  // `base` is a normalised base URL (see normalizeBaseUrl). Drops the connection.
  void configure(const std::string& base, bool https);
  HttpResponse send(const HttpRequest& req, uint32_t timeoutMs) override;
  void disconnect();

 private:
  WiFiClient& client();
  bool stream(BodySink& sink, int size, uint32_t timeoutMs);
  std::string base_;
  bool https_ = true;
  bool bundleSet_ = false;
  WiFiClientSecure secure_;
  WiFiClient plain_;
  HTTPClient http_;
};

}  // namespace tcge
