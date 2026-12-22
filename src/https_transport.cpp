#include "https_transport.h"

#include <esp_timer.h>

#include "backoff.h"
#include "board.h"
#include "config.h"
#include "http_body.h"
#include "url.h"

// Mozilla CA bundle, embedded by board_build.embed_files (scripts/gen_crt_bundle.py).
extern const uint8_t x509_crt_bundle_start[] asm("_binary_data_cert_x509_crt_bundle_bin_start");
extern const uint8_t x509_crt_bundle_end[] asm("_binary_data_cert_x509_crt_bundle_bin_end");

namespace tcge {

namespace {
// Every JSON answer is a few hundred bytes; anything bigger is not ours.
constexpr size_t kMaxBody = 4 * 1024;
const char* kCollect[] = {"Retry-After", "Transfer-Encoding"};

struct ClientSource : ByteSource {
  explicit ClientSource(WiFiClient& client) : c(client) {}
  int read(uint8_t* buf, size_t max) override {
    int avail = c.available();
    if (avail <= 0) {
      if (c.connected()) return 0;
      avail = c.available();  // the last bytes may have come with the close
      if (avail <= 0) return -1;
    }
    const int n = c.read(buf, (size_t)avail < max ? (size_t)avail : max);
    return n > 0 ? n : -1;
  }
  uint64_t nowMs() override { return (uint64_t)(esp_timer_get_time() / 1000); }
  void idle() override { delay(2); }
  WiFiClient& c;
};
}  // namespace

void HttpsTransport::configure(const std::string& base, bool https) {
  disconnect();
  base_ = base;
  https_ = https;
  if (https_ && !bundleSet_) {
    // Real verification: the server chain must lead to a CA in the bundle.
    // (There is deliberately no setInsecure() anywhere in this firmware.)
#if ESP_ARDUINO_VERSION_MAJOR >= 3
    secure_.setCACertBundle(x509_crt_bundle_start, (size_t)(x509_crt_bundle_end - x509_crt_bundle_start));
#else
    secure_.setCACertBundle(x509_crt_bundle_start);
#endif
    secure_.setHandshakeTimeout(30);
    bundleSet_ = true;
  }
  http_.setReuse(true);
  http_.setConnectTimeout(HTTP_CONNECT_TIMEOUT_MS);
  http_.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  http_.setUserAgent("tcglense-card-display/" TCGE_FIRMWARE_VERSION " (" BOARD_MODEL ")");
}

WiFiClient& HttpsTransport::client() { return https_ ? (WiFiClient&)secure_ : plain_; }

void HttpsTransport::disconnect() {
  http_.end();
  secure_.stop();
  plain_.stop();
}

HttpResponse HttpsTransport::send(const HttpRequest& req, uint32_t timeoutMs) {
  HttpResponse r;
  if (base_.empty()) {
    r.status = -1;
    r.error = "no server";
    return r;
  }
  std::string url = deviceUrl(base_, req.path);
  http_.setTimeout(timeoutMs);
  if (!http_.begin(client(), String(url.c_str()))) {
    r.status = -1;
    r.error = "bad URL";
    return r;
  }
  http_.collectHeaders(kCollect, 2);
  http_.addHeader("Accept", req.sink ? "application/octet-stream" : "application/json");
  if (!req.bearer.empty()) http_.addHeader("Authorization", String(("Bearer " + req.bearer).c_str()));
  int code;
  if (std::string(req.method) == "POST") {
    http_.addHeader("Content-Type", "application/json");
    code = http_.sendRequest("POST", (uint8_t*)req.body.data(), req.body.size());
  } else {
    code = http_.GET();
  }
  r.status = code;
  if (code <= 0) {
    r.error = HTTPClient::errorToString(code).c_str();
    http_.end();
    client().stop();  // never reuse a connection in an unknown state
    log_w("%s %s: %s", req.method, req.path.c_str(), r.error.c_str());
    return r;
  }
  if (code == 429 || (code == 503 && http_.hasHeader("Retry-After"))) r.retryAfterSec = parseRetryAfter(http_.header("Retry-After").c_str(), 5, 600);
  // Never HTTPClient::getString(): it waits, with no time limit, for the server
  // to close whenever there is no Content-Length - and a 204 has none.
  // UNVERIFIED on hardware: this path against a real socket (the reading rules
  // themselves are unit-tested, and shared with the simulator).
  StringSink text(r.body, kMaxBody);
  const bool toSink = req.sink != nullptr && code == 200;
  BodyReader body(code, http_.getSize(), http_.header("Transfer-Encoding").equalsIgnoreCase("chunked"),
                  toSink ? *req.sink : text);
  ClientSource src(client());
  const bool reusable = readBody(body, src, HTTP_BODY_TIMEOUT_MS);
  // A cut-off JSON body is no body. The receiver of a sink counts for itself.
  if (!body.complete()) {
    log_w("%s %s: %d, body incomplete", req.method, req.path.c_str(), code);
    r.body.clear();
  }
  if (!reusable) client().stop();
  http_.end();
  log_d("%s %s -> %d (%u bytes)", req.method, req.path.c_str(), code, (unsigned)r.body.size());
  return r;
}

}  // namespace tcge
