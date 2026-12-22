// The small interfaces the pure core talks to the outside world through. The
// device implements them over WiFiClientSecure / NVS / the e-paper driver;
// the unit tests and the host simulator with fakes. Time is never read here:
// every call takes `nowMs`, a monotonic 64-bit millisecond clock.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include <string>

namespace tcge {

// Receives a binary response body piece by piece, so a frame never has to fit
// in memory twice.
class BodySink {
 public:
  virtual ~BodySink() = default;
  virtual bool write(const uint8_t* data, size_t n) = 0;  // false = stop, too much data
};

struct HttpRequest {
  const char* method = "GET";  // "GET" or "POST"
  std::string path;            // relative to {server}/api/card-displays/device
  std::string body;            // JSON (POST only)
  std::string bearer;          // "" = no Authorization header
  BodySink* sink = nullptr;    // where a 200 body goes; null = HttpResponse::body
};

struct HttpResponse {
  int status = 0;              // HTTP status, or <= 0 for a transport error/timeout
  std::string body;            // small JSON bodies only; empty if a sink took it or it was cut off
  uint32_t retryAfterSec = 0;  // Retry-After on a 429/503 (0 = absent)
  std::string error;           // transport error text
};

class Transport {
 public:
  virtual ~Transport() = default;
  // Blocking; `timeoutMs` bounds the wait for the response headers. The body has
  // a limit of its own (see readBody).
  virtual HttpResponse send(const HttpRequest& req, uint32_t timeoutMs) = 0;
};

// The panel's frame buffer: 1-bit planes in native scan order.
struct FrameTarget {
  uint8_t* hi = nullptr;   // black/white plane (the high bit of a 2-bit frame)
  uint8_t* lo = nullptr;   // the low bit; only needed for bits=2
  bool oneIsWhite = true;  // polarity of the planes (the e-paper driver's: 1 = white)
};

// What is on the glass right now.
enum class Shown : uint8_t {
  Unknown = 0,  // never drawn, or a refresh was interrupted
  Card,         // a server frame
  Nothing,      // the "nothing to show" screen
  WifiSetup,    // the setup hotspot's name and password
  SetupNeeded,  // asleep, no Wi-Fi configured
  Pairing,      // a pairing code
  Unpaired,     // asleep, not paired
  Offline,      // could not reach Wi-Fi or the server
  Error,        // the server has no card-display support
};

struct ShownState {
  Shown kind = Shown::Unknown;
  std::string version;  // Card / Nothing: the server version drawn
  bool acked = false;   // ...and the server was told
};

struct StoredSettings {
  std::string server;       // normalised base URL
  std::string token;        // tcge_... (empty = unpaired)
  std::string tokenServer;  // the server the token belongs to
  long long deviceId = 0;
  std::string deviceName;
};

class Storage {
 public:
  virtual ~Storage() = default;
  // Must be durable when it returns: the token is shown exactly once.
  virtual void saveCredential(const std::string& token, const std::string& server, long long deviceId,
                              const std::string& name) = 0;
  virtual void clearCredential() = 0;
  virtual void saveShown(const ShownState& s) = 0;
};

class FrameProvider {
 public:
  virtual ~FrameProvider() = default;
  // Make the frame buffer usable (bring the panel driver up if needed) and
  // return its planes. False = no memory / no display.
  virtual bool acquire(FrameTarget& out) = 0;
};

class Rng {
 public:
  virtual ~Rng() = default;
  virtual uint32_t next32() = 0;
};

}  // namespace tcge
