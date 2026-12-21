// Fakes and JSON builders shared by every suite.
#pragma once
#include <string>
#include <vector>

#include "app.h"

struct FakeStorage : tcge::Storage {
  std::string token, server;
  int saves = 0, clears = 0;
  std::vector<tcge::ShownState> shown;
  void saveCredential(const std::string& t, const std::string& s, long long, const std::string&) override {
    token = t;
    server = s;
    saves++;
  }
  void clearCredential() override {
    token.clear();
    clears++;
  }
  void saveShown(const tcge::ShownState& s) override { shown.push_back(s); }
};

struct FakeFrames : tcge::FrameProvider {
  std::vector<uint8_t> hi, lo;
  bool fail = false;
  int acquired = 0;
  explicit FakeFrames(const tcge::PanelSpec& p)
      : hi(tcge::rowBytes(p.width, 1) * p.height, 0xFF), lo(hi.size(), 0xFF) {}
  bool acquire(tcge::FrameTarget& t) override {
    acquired++;
    t.hi = hi.data();
    t.lo = lo.data();
    t.oneIsWhite = true;
    return !fail;
  }
};

struct FakeRng : tcge::Rng {
  uint32_t next32() override { return 0; }
};

inline tcge::HttpResponse resp(int status, const std::string& body = "", uint32_t retryAfter = 0) {
  tcge::HttpResponse r;
  r.status = status;
  r.body = body;
  r.retryAfterSec = retryAfter;
  return r;
}
inline const std::string kToken = "tcge_" + std::string(64, 'b');
inline std::string pairJson(const std::string& code = "ABCD-EFGH") {
  return "{\"device_secret\":\"" + std::string(64, 'a') + "\",\"user_code\":\"" + code +
         "\",\"verification_url\":\"https://t.example/card-displays/pair?code=" + code +
         "\",\"expires_in\":600,\"interval\":5,\"future\":[1]}";
}
inline std::string approvedJson() {
  return "{\"status\":\"approved\",\"token\":\"" + kToken + "\",\"device_id\":12,\"name\":\"Desk display\"}";
}
inline std::string nothingJson(const std::string& v, int next = 900) {
  return "{\"version\":\"" + v + "\",\"frame\":null,\"next_check_seconds\":" + std::to_string(next) + "}";
}
inline std::string frameJson(const std::string& v, int w, int h, int bits, int size, int next = 900) {
  return "{\"version\":\"" + v + "\",\"frame\":{\"width\":" + std::to_string(w) + ",\"height\":" + std::to_string(h) +
         ",\"bits\":" + std::to_string(bits) + ",\"size\":" + std::to_string(size) +
         ",\"x\":1},\"next_check_seconds\":" + std::to_string(next) + ",\"new_field\":{}}";
}
