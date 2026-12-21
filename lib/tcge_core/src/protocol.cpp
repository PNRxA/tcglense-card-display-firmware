#include "protocol.h"

#include <ArduinoJson.h>

#include <cctype>

#include "raster.h"
#include "wake.h"

namespace tcge {

namespace {

const char* kCodeAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";

bool parseJson(const char* body, size_t len, JsonDocument& doc, std::string& err) {
  if (body == nullptr || len == 0) {
    err = "empty body";
    return false;
  }
  DeserializationError e = deserializeJson(doc, body, len);
  if (e) {
    err = std::string("bad JSON: ") + e.c_str();
    return false;
  }
  if (!doc.is<JsonObject>()) {
    err = "JSON is not an object";
    return false;
  }
  return true;
}

// Reads a non-negative integer field that fits in uint32; false if absent,
// negative, fractional or too large.
bool readU32(JsonVariantConst v, uint32_t& out) {
  if (v.is<long long>()) {
    long long x = v.as<long long>();
    if (x < 0 || x > 0xFFFFFFFFLL) return false;
    out = (uint32_t)x;
    return true;
  }
  if (v.is<unsigned long long>()) {
    unsigned long long x = v.as<unsigned long long>();
    if (x > 0xFFFFFFFFULL) return false;
    out = (uint32_t)x;
    return true;
  }
  return false;
}

std::string stripControl(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c < 0x20 || c == 0x7F) continue;
    out.push_back((char)c);
  }
  return out;
}

}  // namespace

std::string sanitizeText(const std::string& s0, size_t maxBytes) {
  std::string s = stripControl(s0);
  if (s.size() <= maxBytes) return s;
  size_t cut = maxBytes;
  // Back off to a UTF-8 lead byte so we never emit half a code point.
  while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;
  return s.substr(0, cut);
}

std::string pairRequestBody(const std::string& model, const std::string& firmware) {
  JsonDocument doc;
  doc["model"] = sanitizeText(model, 40);
  doc["firmware"] = sanitizeText(firmware, 40);
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::string formatUserCode(const std::string& raw) {
  std::string c;
  for (char ch : raw) {
    if (ch == '-' || ch == ' ') continue;
    ch = (char)std::toupper((unsigned char)ch);
    bool ok = false;
    for (const char* a = kCodeAlphabet; *a; a++)
      if (*a == ch) ok = true;
    if (!ok) return "";
    c.push_back(ch);
  }
  if (c.size() != 8) return "";
  return c.substr(0, 4) + "-" + c.substr(4);
}

bool parsePairResponse(const char* body, size_t len, PairInfo& out, std::string& err) {
  JsonDocument doc;
  if (!parseJson(body, len, doc, err)) return false;
  JsonVariantConst secret = doc["device_secret"];
  JsonVariantConst code = doc["user_code"];
  JsonVariantConst url = doc["verification_url"];
  if (!secret.is<const char*>() || !code.is<const char*>() || !url.is<const char*>()) {
    err = "pair response missing fields";
    return false;
  }
  PairInfo p;
  p.deviceSecret = secret.as<const char*>();
  if (p.deviceSecret.empty() || p.deviceSecret.size() > 512) {
    err = "bad device_secret";
    return false;
  }
  for (unsigned char c : p.deviceSecret) {
    if (c <= 0x20 || c >= 0x7F || c == '"' || c == '\\') {
      err = "bad device_secret";
      return false;
    }
  }
  p.userCode = formatUserCode(code.as<const char*>());
  if (p.userCode.empty()) {
    err = "bad user_code";
    return false;
  }
  p.verificationUrl = stripControl(url.as<const char*>());
  if (p.verificationUrl.empty() || p.verificationUrl.size() > 400) {
    err = "bad verification_url";
    return false;
  }
  uint32_t v;
  if (readU32(doc["expires_in"], v) && v > 0) p.expiresInSec = v > 3600 ? 3600 : v;
  if (readU32(doc["interval"], v)) p.intervalSec = v < 1 ? 1 : (v > 60 ? 60 : v);
  out = p;
  return true;
}

std::string tokenRequestBody(const std::string& deviceSecret) {
  JsonDocument doc;
  doc["device_secret"] = deviceSecret;
  std::string out;
  serializeJson(doc, out);
  return out;
}

bool isValidDeviceToken(const std::string& token) {
  if (token.size() <= 5 || token.size() > kMaxTokenLen) return false;
  if (token.compare(0, 5, "tcge_") != 0) return false;
  for (unsigned char c : token)
    if (c <= 0x20 || c >= 0x7F) return false;
  return true;
}

bool parseTokenResponse(const char* body, size_t len, TokenInfo& out, std::string& err) {
  JsonDocument doc;
  if (!parseJson(body, len, doc, err)) return false;
  JsonVariantConst status = doc["status"];
  if (!status.is<const char*>()) {
    err = "token response has no status";
    return false;
  }
  std::string s = status.as<const char*>();
  TokenInfo t;
  if (s == "pending") {
    t.status = TokenStatus::Pending;
  } else if (s == "approved") {
    t.status = TokenStatus::Approved;
    JsonVariantConst tok = doc["token"];
    if (!tok.is<const char*>() || !isValidDeviceToken(tok.as<const char*>())) {
      err = "approved without a valid tcge_ token";
      return false;
    }
    t.token = tok.as<const char*>();
    if (doc["device_id"].is<long long>()) t.deviceId = doc["device_id"].as<long long>();
    if (doc["name"].is<const char*>()) t.name = sanitizeText(doc["name"].as<const char*>(), 40);
  } else {
    err = "unknown token status";
    return false;
  }
  out = t;
  return true;
}

bool parseStateResponse(const char* body, size_t len, StateInfo& out, std::string& err) {
  JsonDocument doc;
  if (!parseJson(body, len, doc, err)) return false;
  StateInfo s;
  JsonVariantConst ver = doc["version"];
  if (!ver.is<const char*>()) {
    err = "state has no version";
    return false;
  }
  s.version = ver.as<const char*>();
  if (s.version.empty() || s.version.size() > kMaxVersionLen) {
    err = "bad version";
    return false;
  }
  for (unsigned char c : s.version) {
    if (c <= 0x20 || c >= 0x7F) {
      err = "bad version";
      return false;
    }
  }
  if (doc["next_check_seconds"].is<long long>()) {
    s.checkSeconds = clampCheckSeconds(doc["next_check_seconds"].as<long long>());
  }
  JsonVariantConst f = doc["frame"];
  if (f.isNull()) {
    // An absent key is a contract change, not "nothing to show": don't let it
    // wipe a card off the glass.
    if (!f.isUnbound()) {
      out = s;
      return true;
    }
    err = "state has no frame field";
    return false;
  }
  uint32_t w, h, b, size;
  if (!f.is<JsonObjectConst>() || !readU32(f["width"], w) || !readU32(f["height"], h) || !readU32(f["bits"], b) ||
      !readU32(f["size"], size)) {
    err = "bad frame";
    return false;
  }
  s.hasFrame = true;
  s.frame = FrameInfo{w, h, b, size};
  out = s;
  return true;
}

bool frameMatchesPanel(const FrameInfo& f, const PanelSpec& p) {
  return f.width == (uint32_t)p.width && f.height == (uint32_t)p.height && f.bits == (uint32_t)p.bits &&
         f.size == rasterSize(p);
}

std::string ackBody(bool shown, const std::string& detail) {
  JsonDocument doc;
  doc["status"] = shown ? "shown" : "failed";
  const std::string d = sanitizeText(detail, kMaxAckDetail);
  if (!d.empty()) doc["detail"] = d;
  std::string out;
  serializeJson(doc, out);
  return out;
}

ApiError parseError(const char* body, size_t len) {
  ApiError e;
  if (body == nullptr || len == 0) return e;
  JsonDocument doc;
  if (deserializeJson(doc, body, len)) return e;
  if (doc["code"].is<const char*>()) e.code = sanitizeText(doc["code"].as<const char*>(), 64);
  if (doc["error"].is<const char*>()) e.message = sanitizeText(doc["error"].as<const char*>(), 200);
  return e;
}

}  // namespace tcge
