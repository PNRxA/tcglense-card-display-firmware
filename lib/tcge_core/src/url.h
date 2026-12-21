// Server base-URL handling and device-endpoint URL building.
#pragma once
#include <stdint.h>

#include <string>

namespace tcge {

// Path of the card-display device protocol under the server base URL.
constexpr const char* kDeviceApiPath = "/api/card-displays/device";

// Longest base URL we accept (it lives in NVS and in the setup portal).
constexpr size_t kMaxBaseUrlLen = 200;

struct BaseUrl {
  bool ok = false;
  bool https = false;
  std::string url;    // normalised: lower-case scheme + host, no trailing '/'
  std::string host;   // host[:port] as typed (lower-cased)
  std::string error;  // short reason when !ok
};

// Normalise a user-supplied server base URL:
//  * trims surrounding whitespace and trailing '/'
//  * requires an explicit http:// or https:// scheme (case-insensitive)
//  * requires a non-empty host, rejects whitespace/control chars, '?', '#', '@'
//  * keeps an optional path prefix (for a reverse proxy serving TCGLense under /x)
// Plain http:// is accepted (LAN self-hosting / dev) - `https` says which it is.
BaseUrl normalizeBaseUrl(const std::string& input);

// {base}/api/card-displays/device{path}. `path` starts with '/'.
std::string deviceUrl(const std::string& base, const std::string& path);

// RFC 3986 unreserved characters kept, everything else %XX.
std::string percentEncode(const std::string& s);

// Endpoint paths (relative to the device API).
std::string pairPath();                 // "/pair"
std::string tokenPath();                // "/token"
// The panel this device asks frames for, in native scan order (see raster.h).
struct PanelSpec {
  int width = 0;
  int height = 0;
  int bits = 1;      // 1 | 2
  int rotation = 0;  // 0 | 90 | 180 | 270, clockwise from upright to native
};

// "/state?width=W&height=H&bits=B&rotation=R[&have=V]&wait=N[&battery=P]"
// `have` is left out when empty, `battery` when negative; wait is clamped 0..25,
// battery to 100. V is percent-encoded (versions are opaque).
std::string statePath(const PanelSpec& p, const std::string& have, int waitSeconds, int batteryPercent);
// "/frames/{version}/raster?offset=O&limit=L"
std::string rasterPath(const std::string& version, uint32_t offset, uint32_t limit);
// "/frames/{version}/ack"
std::string ackPath(const std::string& version);

}  // namespace tcge
