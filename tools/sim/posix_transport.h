// tcge::Transport over plain POSIX sockets, for the host simulator. http://
// only (a local or LAN server); one connection per request, but kept alive
// until the response has been read, so a body must be recognised by its framing.
#pragma once
#include <string>

#include "platform.h"

class PosixTransport : public tcge::Transport {
 public:
  // `base` like "http://127.0.0.1:18080" (an optional path prefix is kept).
  bool configure(const std::string& base, std::string& err);
  tcge::HttpResponse send(const tcge::HttpRequest& req, uint32_t timeoutMs) override;

 private:
  std::string host_, port_, prefix_;
};
