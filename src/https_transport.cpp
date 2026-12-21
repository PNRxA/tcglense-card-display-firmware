#include "https_transport.h"

#include "backoff.h"
#include "board.h"
#include "config.h"
#include "url.h"

// Mozilla CA bundle, embedded by board_build.embed_files (scripts/gen_crt_bundle.py).
extern const uint8_t x509_crt_bundle_start[] asm("_binary_data_cert_x509_crt_bundle_bin_start");
extern const uint8_t x509_crt_bundle_end[] asm("_binary_data_cert_x509_crt_bundle_bin_end");

namespace tcge {

namespace {
// Every JSON answer is a few hundred bytes; anything bigger is not ours.
constexpr size_t kMaxBody = 4 * 1024;
const char* kCollect[] = {"Retry-After"};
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

// True when exactly `size` bytes went to the sink, i.e. the connection is
// clean enough to reuse. Content-Length is part of the contract.
bool HttpsTransport::stream(BodySink& sink, int size, uint32_t timeoutMs) {
  if (size < 0) return false;
  uint8_t buf[512];
  uint32_t last = millis();
  while (size > 0) {
    const int avail = client().available();
    if (avail <= 0) {
      if (!client().connected() || millis() - last > timeoutMs) return false;
      delay(2);
      continue;
    }
    int want = avail < (int)sizeof(buf) ? avail : (int)sizeof(buf);
    if (want > size) want = size;
    const int n = client().read(buf, want);
    if (n <= 0) return false;
    if (!sink.write(buf, (size_t)n)) return false;
    size -= n;
    last = millis();
  }
  return true;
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
  http_.collectHeaders(kCollect, 1);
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
  int size = http_.getSize();
  if (req.sink != nullptr && code == 200) {
    // The receiver counts the bytes, so a short body needs no error here.
    if (!stream(*req.sink, size, timeoutMs)) client().stop();
  } else if (size < 0 || size <= (int)kMaxBody) {
    String s = http_.getString();
    if (s.length() <= kMaxBody) r.body = s.c_str();
  } else {
    client().stop();  // unread oversized body: drop the connection
  }
  http_.end();
  log_d("%s %s -> %d (%u bytes)", req.method, req.path.c_str(), code, (unsigned)r.body.size());
  return r;
}

}  // namespace tcge
