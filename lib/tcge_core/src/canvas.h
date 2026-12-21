// Draws the status screens straight into the panel's 1-bit frame buffer.
// Coordinates are upright ("logical"); every pixel is rotated clockwise by the
// panel's `rotation` into native scan order - the same rule the server applies
// to card images, so a status screen and a card always agree on which way is up.
#pragma once
#include <stdint.h>

#include <string>
#include <vector>

#include "platform.h"
#include "url.h"

namespace tcge {

class Canvas {
 public:
  Canvas(const PanelSpec& p, const FrameTarget& t);
  int width() const { return w_; }
  int height() const { return h_; }
  void clear();  // all white, on every plane
  void setPixel(int x, int y, bool black);
  bool isBlack(int x, int y) const;
  void fillRect(int x, int y, int w, int h, bool black);
  // 5x8 text at an integer scale, centred on cx with its top at y. Returns
  // the drawn width.
  int drawText(int cx, int y, const std::string& s, int scale, bool black = true);
  // Word-wrapped, centred lines; returns the y below the last one.
  int drawWrapped(int cx, int y, const std::string& s, int scale, int maxWidth);
  // `module` px per QR module; includes the 4-module quiet zone. Top-left at (x, y).
  void drawQr(const std::vector<uint8_t>& qr, int x, int y, int module);

 private:
  bool locate(int x, int y, uint32_t& byte, uint8_t& mask) const;
  PanelSpec p_;
  FrameTarget t_;
  int w_, h_;
  uint32_t row_;
};

// Encode text as a QR code (ECC medium, version 1..10). False if it doesn't fit.
bool makeQr(const std::string& text, std::vector<uint8_t>& out);
int qrSize(const std::vector<uint8_t>& qr);  // modules per side (0 = invalid)

// Non-ASCII collapses to '?', one per code point (the font is ASCII only).
std::string asciiOnly(const std::string& s);
constexpr int textWidth(size_t chars, int scale) { return chars == 0 ? 0 : ((int)chars * 6 - 1) * scale; }

}  // namespace tcge
