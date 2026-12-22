#include "posix_transport.h"

#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>

#include "backoff.h"
#include "http_body.h"
#include "url.h"

namespace {

int64_t msNow() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::string lower(std::string s) {
  for (auto& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

// Waits up to `ms` for data. > 0 = bytes read, 0 = nothing yet, < 0 = closed.
int receive(int fd, void* buf, size_t max, int ms) {
  pollfd p{fd, POLLIN, 0};
  if (poll(&p, 1, ms) <= 0) return 0;
  const ssize_t n = recv(fd, buf, max, 0);
  return n > 0 ? (int)n : -1;
}

// What came along with the headers, then the socket.
struct SocketSource : tcge::ByteSource {
  SocketSource(int f, std::string ahead) : fd(f), early(std::move(ahead)) {}
  int read(uint8_t* buf, size_t max) override {
    if (early.empty()) return receive(fd, buf, max, 0);
    const size_t n = early.size() < max ? early.size() : max;
    memcpy(buf, early.data(), n);
    early.erase(0, n);
    return (int)n;
  }
  uint64_t nowMs() override { return (uint64_t)msNow(); }
  void idle() override { usleep(1000); }
  int fd;
  std::string early;
};

}  // namespace

bool PosixTransport::configure(const std::string& base, std::string& err) {
  tcge::BaseUrl b = tcge::normalizeBaseUrl(base);
  if (!b.ok) {
    err = b.error;
    return false;
  }
  if (b.https) {
    err = "the simulator speaks plain http:// only (point it at a local server)";
    return false;
  }
  std::string rest = b.url.substr(7);
  size_t slash = rest.find('/');
  std::string hostport = slash == std::string::npos ? rest : rest.substr(0, slash);
  prefix_ = slash == std::string::npos ? "" : rest.substr(slash);
  size_t colon = hostport.rfind(':');
  host_ = colon == std::string::npos ? hostport : hostport.substr(0, colon);
  port_ = colon == std::string::npos ? "80" : hostport.substr(colon + 1);
  return true;
}

tcge::HttpResponse PosixTransport::send(const tcge::HttpRequest& req, uint32_t timeoutMs) {
  tcge::HttpResponse r;
  int64_t deadline = msNow() + timeoutMs;
  addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(host_.c_str(), port_.c_str(), &hints, &res) != 0 || res == nullptr) {
    r.status = -1;
    r.error = "DNS failure";
    return r;
  }
  int fd = -1;
  for (addrinfo* a = res; a; a = a->ai_next) {
    fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
    if (fd < 0) continue;
    if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
    close(fd);
    fd = -1;
  }
  freeaddrinfo(res);
  if (fd < 0) {
    r.status = -1;
    r.error = std::string("connection refused: ") + strerror(errno);
    return r;
  }
  std::string path = prefix_ + tcge::kDeviceApiPath + req.path;
  std::string msg = std::string(req.method) + " " + path + " HTTP/1.1\r\nHost: " + host_ + ":" + port_ +
                    "\r\nUser-Agent: tcglense-card-display-sim/" TCGE_FIRMWARE_VERSION
                    "\r\nAccept: application/json\r\n";
  if (!req.bearer.empty()) msg += "Authorization: Bearer " + req.bearer + "\r\n";
  if (std::string(req.method) == "POST") {
    msg += "Content-Type: application/json\r\nContent-Length: " + std::to_string(req.body.size()) + "\r\n";
  }
  msg += "\r\n" + req.body;
  size_t off = 0;
  while (off < msg.size()) {
    ssize_t n = ::send(fd, msg.data() + off, msg.size() - off, MSG_NOSIGNAL);
    if (n <= 0) {
      close(fd);
      r.status = -1;
      r.error = "send failed";
      return r;
    }
    off += (size_t)n;
  }
  std::string in;
  size_t hdrEnd;
  while ((hdrEnd = in.find("\r\n\r\n")) == std::string::npos) {
    char buf[1024];
    const int64_t left = deadline - msNow();
    const int n = left <= 0 || in.size() > 65536 ? 0 : receive(fd, buf, sizeof(buf), (int)left);
    if (n > 0) {
      in.append(buf, (size_t)n);
      continue;
    }
    close(fd);
    r.status = n < 0 ? -1 : -2;
    r.error = n < 0 ? "connection closed" : "read timeout";
    return r;
  }
  if (in.compare(0, 5, "HTTP/") != 0) {
    close(fd);
    r.status = -1;
    r.error = "malformed response";
    return r;
  }
  std::string head = in.substr(0, hdrEnd);
  size_t sp = head.find(' ');
  r.status = atoi(head.c_str() + sp + 1);
  bool chunked = false;
  long long length = -1;
  size_t pos = head.find("\r\n");
  while (pos != std::string::npos && pos < head.size()) {
    size_t next = head.find("\r\n", pos + 2);
    std::string line = head.substr(pos + 2, next == std::string::npos ? std::string::npos : next - pos - 2);
    size_t colon = line.find(':');
    if (colon != std::string::npos) {
      std::string k = lower(line.substr(0, colon));
      std::string v = line.substr(colon + 1);
      while (!v.empty() && v[0] == ' ') v.erase(0, 1);
      if (k == "transfer-encoding" && lower(v).find("chunked") != std::string::npos) chunked = true;
      if (k == "content-length") length = atoll(v.c_str());
      if (k == "retry-after" && (r.status == 429 || r.status == 503)) r.retryAfterSec = tcge::parseRetryAfter(v.c_str(), 5, 600);
    }
    pos = next;
  }
  // The connection was never asked to close, so the body's own end counts, as it
  // does in the firmware's transport.
  tcge::StringSink text(r.body, 64 * 1024);
  tcge::BodyReader body(r.status, length, chunked, req.sink != nullptr && r.status == 200 ? *req.sink : text);
  SocketSource src(fd, in.substr(hdrEnd + 4));
  tcge::readBody(body, src, 15000);
  if (!body.complete()) r.body.clear();
  close(fd);
  return r;
}
