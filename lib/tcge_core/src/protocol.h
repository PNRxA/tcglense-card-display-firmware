// The TCGLense card-display device protocol: request bodies, response parsing
// and validation. Pure C++ (ArduinoJson only), unit-tested on the host.
//
// Authoritative spec: docs/api-contracts.md in the TCGLense repository,
// section "Card display device protocol". Unknown fields are ignored.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

#include "url.h"

namespace tcge {

constexpr size_t kMaxTokenLen = 256;
constexpr size_t kMaxVersionLen = 64;
constexpr size_t kMaxAckDetail = 200;
constexpr int kPollWaitSeconds = 25;

// ---- POST /pair -----------------------------------------------------------
struct PairInfo {
  std::string deviceSecret;
  std::string userCode;         // display form "XXXX-XXXX"
  std::string verificationUrl;  // goes into the on-screen QR
  uint32_t expiresInSec = 600;
  uint32_t intervalSec = 5;
};
std::string pairRequestBody(const std::string& model, const std::string& firmware);
bool parsePairResponse(const char* body, size_t len, PairInfo& out, std::string& err);

// Canonical display form of a user code: drop '-'/spaces, upper-case, and
// insert a dash after 4 chars. Returns "" if it isn't 8 chars of the
// alphabet ABCDEFGHJKLMNPQRSTUVWXYZ23456789.
std::string formatUserCode(const std::string& raw);

// ---- POST /token ----------------------------------------------------------
std::string tokenRequestBody(const std::string& deviceSecret);

enum class TokenStatus { Pending, Approved };
struct TokenInfo {
  TokenStatus status = TokenStatus::Pending;
  std::string token;  // "tcge_..." when approved
  long long deviceId = 0;
  std::string name;   // what the user called the device
};
// Parses a 200 body. (A 401 is handled by the caller: restart pairing.)
bool parseTokenResponse(const char* body, size_t len, TokenInfo& out, std::string& err);

// A credential we are willing to store and send: "tcge_" + printable ASCII,
// no spaces, bounded length (today it is "tcge_" + 64 hex = 69 characters).
bool isValidDeviceToken(const std::string& token);

// ---- GET /state ---------------------------------------------------------------
struct FrameInfo {
  uint32_t width = 0, height = 0, bits = 0, size = 0;
};
struct StateInfo {
  std::string version;  // opaque: compared for equality only
  bool hasFrame = false;  // false = nothing to show
  FrameInfo frame;
  uint32_t checkSeconds = 900;  // clamped; the default when absent
};
bool parseStateResponse(const char* body, size_t len, StateInfo& out, std::string& err);
// The frame is exactly what this panel asked for, including its byte size.
bool frameMatchesPanel(const FrameInfo& f, const PanelSpec& p);

// ---- POST /frames/{version}/ack -----------------------------------------------
// {"status": "shown"|"failed"[, "detail": "..."]}, detail cut to 200 bytes.
std::string ackBody(bool shown, const std::string& detail);

// ---- errors -------------------------------------------------------------------
// {"error": "...", "code": "..."} - both optional; never branch on `message`.
struct ApiError {
  std::string code;
  std::string message;
};
ApiError parseError(const char* body, size_t len);

// Strip control characters and cut to `maxBytes` on a UTF-8 boundary.
std::string sanitizeText(const std::string& s, size_t maxBytes);

}  // namespace tcge
