#include "canvas.h"

#include <cstring>

#include "font5x8.h"
#include "qrcodegen.h"
#include "raster.h"

namespace tcge {

Canvas::Canvas(const PanelSpec& p, const FrameTarget& t) : p_(p), t_(t) {
  const bool turned = p.rotation == 90 || p.rotation == 270;
  w_ = turned ? p.height : p.width;
  h_ = turned ? p.width : p.height;
  row_ = rowBytes(p.width, 1);
}

void Canvas::clear() {
  const uint8_t white = t_.oneIsWhite ? 0xFF : 0x00;
  memset(t_.hi, white, row_ * p_.height);
  if (t_.lo != nullptr) memset(t_.lo, white, row_ * p_.height);
}

bool Canvas::locate(int x, int y, uint32_t& byte, uint8_t& mask) const {
  if (x < 0 || y < 0 || x >= w_ || y >= h_) return false;
  int nx = x, ny = y;
  switch (p_.rotation) {  // upright -> native, clockwise
    case 90:
      nx = p_.width - 1 - y;
      ny = x;
      break;
    case 180:
      nx = p_.width - 1 - x;
      ny = p_.height - 1 - y;
      break;
    case 270:
      nx = y;
      ny = p_.height - 1 - x;
      break;
    default:
      break;
  }
  byte = (uint32_t)ny * row_ + (uint32_t)nx / 8;
  mask = (uint8_t)(0x80 >> (nx & 7));
  return true;
}

void Canvas::setPixel(int x, int y, bool black) {
  uint32_t b;
  uint8_t m;
  if (!locate(x, y, b, m)) return;
  const bool one = black != t_.oneIsWhite;
  for (uint8_t* plane : {t_.hi, t_.lo}) {
    if (plane == nullptr) continue;
    if (one)
      plane[b] |= m;
    else
      plane[b] &= (uint8_t)~m;
  }
}

bool Canvas::isBlack(int x, int y) const {
  uint32_t b;
  uint8_t m;
  if (!locate(x, y, b, m)) return false;
  return ((t_.hi[b] & m) != 0) != t_.oneIsWhite;
}

void Canvas::fillRect(int x, int y, int w, int h, bool black) {
  for (int yy = y; yy < y + h; yy++)
    for (int xx = x; xx < x + w; xx++) setPixel(xx, yy, black);
}

int Canvas::drawText(int cx, int y, const std::string& s0, int scale, bool black) {
  const std::string s = asciiOnly(s0);
  const int w = textWidth(s.size(), scale);
  int left = cx - w / 2;
  for (char ch : s) {
    if (ch < kFontFirst || ch > kFontLast) ch = '?';
    const uint8_t* rows = kFont5x8[ch - kFontFirst];
    for (int gy = 0; gy < kFontH; gy++)
      for (int gx = 0; gx < kFontW; gx++)
        if ((rows[gy] >> (kFontW - 1 - gx)) & 1) fillRect(left + gx * scale, y + gy * scale, scale, scale, black);
    left += 6 * scale;
  }
  return w;
}

int Canvas::drawWrapped(int cx, int y, const std::string& s0, int scale, int maxWidth) {
  const std::string s = asciiOnly(s0);
  size_t maxChars = (size_t)((maxWidth / scale + 1) / 6);
  if (maxChars < 1) maxChars = 1;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && s[i] == ' ') i++;
    if (i >= s.size()) break;
    size_t n = s.size() - i;
    size_t skip = 0;
    if (n > maxChars) {
      n = maxChars;
      size_t sp = s.rfind(' ', i + maxChars);
      if (sp != std::string::npos && sp > i) {
        n = sp - i;
        skip = 1;
      }
    }
    drawText(cx, y, s.substr(i, n), scale);
    y += 11 * scale;
    i += n + skip;
  }
  return y;
}

void Canvas::drawQr(const std::vector<uint8_t>& qr, int x, int y, int module) {
  const int n = qrSize(qr);
  const int quiet = 4;
  if (n <= 0) return;
  fillRect(x, y, (n + 2 * quiet) * module, (n + 2 * quiet) * module, false);
  for (int qy = 0; qy < n; qy++)
    for (int qx = 0; qx < n; qx++)
      if (qrcodegen_getModule(qr.data(), qx, qy))
        fillRect(x + (qx + quiet) * module, y + (qy + quiet) * module, module, module, true);
}

std::string asciiOnly(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (c < 0x80)
      out.push_back(c >= 0x20 && c < 0x7F ? (char)c : '?');
    else if ((c & 0xC0) != 0x80)
      out.push_back('?');
  }
  return out;
}

bool makeQr(const std::string& text, std::vector<uint8_t>& out) {
  std::vector<uint8_t> tmp(qrcodegen_BUFFER_LEN_FOR_VERSION(10));
  out.assign(qrcodegen_BUFFER_LEN_FOR_VERSION(10), 0);
  const bool ok = qrcodegen_encodeText(text.c_str(), tmp.data(), out.data(), qrcodegen_Ecc_MEDIUM, 1, 10,
                                       qrcodegen_Mask_AUTO, true);
  if (!ok) out.clear();
  return ok;
}

int qrSize(const std::vector<uint8_t>& qr) { return qr.empty() ? 0 : qrcodegen_getSize(qr.data()); }

}  // namespace tcge
